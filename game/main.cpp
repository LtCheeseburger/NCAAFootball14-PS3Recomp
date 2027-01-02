/*
 * ps3recomp game project -- entry point template.
 *
 * This is the runner. It boots a lifted title through the toolkit's PPU
 * scaffold: allocate the flat guest VM, load the PPU ELF named on the command
 * line, register the lifted function table and the HLE NID handlers, start a
 * frame clock, and dispatch the entry OPD.
 *
 * The scaffold does the work; nothing below reimplements it. ppu_load_elf,
 * ppu_recomp_register, ppu_hle_init, ppu_sysprx_register, ppu_fs_register,
 * lv2_init_syscalls and ppu_run all come from the toolkit, compiled into this
 * project from PS3RECOMP_DIR (see CMakeLists.txt). What is left here is the
 * part a port owns: which backend to present through, how the frame clock is
 * paced, and whatever diagnostics the title turns out to need.
 *
 * runtime/ppu/tests/boot_main.cpp in the toolkit is the same boot in its
 * fully-instrumented form -- crash filter, hang watchdog, guest-PC sampling
 * profiler. Read it when a boot goes wrong; copy from it what the title
 * needs. It is deliberately not what a fresh project starts with.
 *
 * The one part that IS duplicated from it is the frame clock below, because a
 * port is expected to change its pacing and a shared one would be the wrong
 * shape for that. It was copied faithfully, comments and all. If a pacing bug
 * is fixed in one of the two, look at the other.
 *
 * This builds on Windows, macOS and Linux. CI builds and runs it against the
 * boot smoke title on the last two, and compile-checks it against clang-cl on
 * the first (tools/check_ppu_scaffold.py).
 */

/* The lifter's generated header, which declares ppu_context and the function
 * table. It comes first: everything below is written against that struct. */
#include "ppu_recomp.h"

/* The Win32 names -- Sleep, GetTickCount64, CreateThread, InterlockedIncrement,
 * VirtualAlloc, the scalar typedefs -- from one place. On Windows this is a
 * passthrough to <windows.h>; off Windows the toolkit's shim supplies the same
 * names over pthreads and mmap, so the call sites below are written once. */
#include "win32_compat.h"
#include "vm_watch.h"
#include "ps3emu/thread_name.h"
#include "mods.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/mman.h>   /* mmap: the guest arena, see alloc_guest_vm */
#endif

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>   /* the main thread's run loop, see run_guest */
#include <pthread.h>
#endif

#ifdef _WIN32
/* timeBeginPeriod: <windows.h> arrives with WIN32_LEAN_AND_MEAN set, which
 * excludes the multimedia timer API, so it is asked for by name -- and after
 * windows.h, since timeapi.h uses UINT. No shim exists off Windows because
 * there is nothing to shim: the 15.6 ms default timer granularity this works
 * around is a Windows problem. */
#include <timeapi.h>
#endif

/* ---------------------------------------------------------------------------
 * What the scaffold gives this file
 * -----------------------------------------------------------------------*/
extern "C" {
uint32_t ppu_load_elf(const char* path);      /* ELF -> guest RAM, returns entry OPD */
void     ppu_recomp_register(void);           /* generated: lifted table -> address map */
void     ppu_hle_init(void);                  /* firmware import NID -> HLE handler */
void     ppu_sysprx_register(void);           /* boot-critical CRT (sys_initialize_tls, ...) */
void     ppu_fs_register(void);               /* cellFs over the real game directory */
void     lv2_init_syscalls(void);             /* the lv2 syscall table */
int      ppu_run(uint32_t entry_opd, uint32_t stack_top);

/* This project's own: load whatever real system PRX modules the title needs
 * into guest RAM and register their exports. stubs.cpp has the empty version
 * a game with no lifted PRX wants. */
void     ps3_load_prx_modules(void);

extern const char* ppu_vfs_root;              /* host dir the PS3 mount points map into */
void     ps3_host_quit(const char* why);      /* cellSysutil.c: REQUEST_EXITGAME, then exit 0 */

/* sys_ppu_thread.c: the main thread's stack, as sys_ppu_thread_get_stack_information
 * reports it. Left at 0 it names VM_STACK_BASE, the first created thread's stack. */
extern uint32_t g_ppu_main_stack_addr;
extern uint32_t g_ppu_main_stack_size;

/* The status the guest handed to sys_process_exit. A title that exits that way
 * never returns through ppu_run, so this is only read on the path where the
 * entry function unwound instead. */
extern int     g_sys_process_exit_called;
extern int32_t g_sys_process_exit_code;

/* Host-provided symbols the runtime and the HLE libraries link against. */
uint8_t* vm_base = nullptr;
extern uint32_t ppu_vm_size;                  /* ppu_loader.cpp: the OOB guard */
int ncaa_game_load(void);                    /* game_host.cpp: only when the lifted code is a library */
void ncaa_game_read_ahead(void);             /* game_host.cpp, the same */
int ncaa_fifo_pending(void);                  /* game/ncaa_debug.c: ctrl->put != get */
int cellGcm_fifo_kick_pending(void);         /* cellGcmSys.c: a park word was rewritten */

/* Guest-callback dispatch. g_ps3_guest_caller is the hook the HLE runtime
 * calls back into recompiled code through -- cellSysutil events and the GCM
 * vblank/flip handlers. ppu_guest_call does the OPD -> dispatch. */
typedef void (*ps3_guest_caller_fn)(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                    uint64_t, uint64_t, uint64_t, uint64_t);
extern ps3_guest_caller_fn g_ps3_guest_caller;
uint64_t ppu_guest_call(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                        uint64_t, uint64_t, uint64_t, uint64_t);

/* The GCM half of the frame clock. */
void     cellGcmTickVBlank(void);
void     cellGcmTickFlip(void);
int      cellGcm_take_flip_pending(void);
void     cellGcm_rsx_process_fifo(void);      /* drain get -> put */
unsigned cellGcm_flip_request_count(void);
}

/* ---------------------------------------------------------------------------
 * RSX present backend
 * -----------------------------------------------------------------------*/
/* D3D12 on Windows, Metal on Apple, and the null backend's headless software
 * path anywhere else -- the same selection runtime/host/host_posix.c and the
 * toolkit's boot harness make. All three expose the same three entry points,
 * so the frame clock below is backend-agnostic. */
#if defined(_WIN32)
extern "C" int  rsx_d3d12_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_d3d12_backend_present(void);
extern "C" int  rsx_d3d12_backend_pump_messages(void);
#  define rsx_backend_init    rsx_d3d12_backend_init
#  define rsx_backend_present rsx_d3d12_backend_present
#  define rsx_backend_pump    rsx_d3d12_backend_pump_messages
#  define RSX_BACKEND_NAME    "D3D12"
#elif defined(__APPLE__)
extern "C" int  rsx_metal_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_metal_backend_present(void);
extern "C" int  rsx_metal_backend_pump_messages(void);
#  define rsx_backend_init    rsx_metal_backend_init
#  define rsx_backend_present rsx_metal_backend_present
#  define rsx_backend_pump    rsx_metal_backend_pump_messages
#  define RSX_BACKEND_NAME    "Metal"
#elif defined(PS3RECOMP_RSX_VULKAN)
extern "C" int  rsx_vulkan_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_vulkan_backend_present(void);
extern "C" int  rsx_vulkan_backend_pump_messages(void);
#  define rsx_backend_init    rsx_vulkan_backend_init
#  define rsx_backend_present rsx_vulkan_backend_present
#  define rsx_backend_pump    rsx_vulkan_backend_pump_messages
#  define RSX_BACKEND_NAME    "Vulkan"
#else
extern "C" int  rsx_null_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_null_backend_present(void);
extern "C" int  rsx_null_backend_pump_messages(void);
#  define rsx_backend_init    rsx_null_backend_init
#  define rsx_backend_present rsx_null_backend_present
#  define rsx_backend_pump    rsx_null_backend_pump_messages
#  define RSX_BACKEND_NAME    "null (headless software)"
#endif

/* ---------------------------------------------------------------------------
 * Configuration
 * -----------------------------------------------------------------------*/
/* The flat VM must span every region the PS3 memory map uses, not just the
 * game image: sys_ppu_thread_create puts thread stacks at 0xD0000000, so a
 * smaller arena makes every spawned thread's stack access out of bounds. */
#define VM_SIZE       0x100010000ull   /* the full 32-bit guest space + a 64K guard */
#define STACK_TOP     0x0FF00000u      /* main-thread stack, below the 0x10000000 segment */
#define STACK_SIZE    0x00100000u      /* what the main thread is told it has */
#define WINDOW_WIDTH  1280
#define WINDOW_HEIGHT 720

/* ---------------------------------------------------------------------------
 * Frame clock
 * -----------------------------------------------------------------------*/
/* On real hardware the RSX raises a vblank interrupt about 60 times a second
 * and that is what drives the game's frame loop. With no RSX it is synthesized
 * here: vblank_clock calls cellGcmTickVBlank, and frame_clock completes flips
 * and drains the GCM FIFO; guest threads then run the registered handlers.
 * Without this the title initialises, registers its handlers and then waits
 * forever.
 *
 * The ticks are driven off real elapsed time rather than off how long present()
 * took. A hidden or occluded window makes present block hard, and pacing the
 * ticks behind it paces the whole game behind it. */
static volatile LONG g_frames_presented = 0;

/* Frames handed to the backend at a guest FLIP boundary -- one per frame the
 * guest actually finished. The presents made before the guest's first flip, so
 * a fresh window is not left blank through a long boot, carry no guest frame
 * and are deliberately not counted. */
extern "C" unsigned ppu_boot_frames_presented(void)
{
    return (unsigned)g_frames_presented;
}

/* While byte 0x01C851C4 is set, the idle function of LoopRender (func_01461668, its only reader) sleeps 1 ms a frame, a
 * yield for the console's two hardware threads. With it clear the function calls ncaa_loop_rest (game/frame_timer.c),
 * which sleeps only until the next frame is due. func_001665E8 and func_00166608 set the byte again, so it is cleared
 * with every picture. NCAA_KEEP_YIELD=1 keeps the game's sleep. */
static void clear_render_yield(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("NCAA_KEEP_YIELD"); on = !(e && e[0] == '1'); }
    extern uint8_t* vm_base;
    if (on && vm_base && vm_base[0x01C851C4u]) vm_base[0x01C851C4u] = 0;
}

static void present_guest_frame(void)
{
    clear_render_yield();
    rsx_backend_present();
    /* This thread increments and guest threads read, so interlocked rather
     * than a volatile ++, which on arm64 is neither atomic nor a fence. */
    InterlockedIncrement(&g_frames_presented);
}

/* LoopRender virtual-call guard (hotfixed into func_006FE7xx/91C/980 by
 * tools/ppu_hotfix.py). Those walk a list of render objects and call a vtable
 * slot on each; after ~10 min in-game one object's vtable pointed into the GCM
 * command ring (0x1A081030) and the "function descriptor" was a command word,
 * which ended the run. Before each call check that the object's vtable and the
 * descriptor it selects lie inside the loaded image; if not, log the object
 * (first time per object) and skip the call. NCAA_VT_GUARD=0 disables. */
int ncaa_vt_guard(void* vctx, uint32_t site)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("NCAA_VT_GUARD"); on = !(e && e[0] == '0'); }
    if (!on) return 1;
    extern uint8_t* vm_base;
    ppu_context* c = (ppu_context*)vctx;
    const uint32_t img_lo = 0x00010000u, img_hi = 0x02210000u;
    auto rd = [](uint32_t ea) -> uint32_t {
        uint32_t w; memcpy(&w, vm_base + ea, 4);
        return ((w >> 24) & 0xFF) | ((w >> 8) & 0xFF00) | ((w << 8) & 0xFF0000) | (w << 24); };
    const uint32_t obj = (uint32_t)c->gpr[3];
    const uint32_t vt = (obj >= 0x10000u && obj < 0xF0000000u) ? rd(obj) : 0;
    const uint32_t opd = (uint32_t)c->ctr;   /* the code address the call will take */
    const int ok = vt >= img_lo && vt < img_hi && opd >= img_lo && opd < img_hi;
    if (!ok) {
        static uint32_t seen[64]; static int ns = 0; int known = 0;
        for (int i = 0; i < ns; i++) if (seen[i] == obj) known = 1;
        if (!known && ns < 64) {
            seen[ns++] = obj;
            fprintf(stderr, "[VTGUARD] site=0x%08X tid=%llu obj=0x%08X vtable=0x%08X code=0x%08X owner(r30)=0x%08X idx(r28)=%u -- call skipped\n",
                    site, (unsigned long long)c->thread_id, obj, vt, opd, (uint32_t)c->gpr[30], (uint32_t)c->gpr[28]);
            if (obj >= 0x10000u && obj < 0xF0000000u) {
                fprintf(stderr, "[VTGUARD]   obj words:");
                for (int k = 0; k < 16; k++) fprintf(stderr, " %08X", rd(obj + 4u * k));
                fprintf(stderr, "\n");
            }
            fflush(stderr);
        }
    }
    return ok;
}

/* Vblank, 59.94 Hz, on a thread of its own. The game counts vblanks in its
 * handler to hold gameplay at 30 FPS, so ticks must not wait for the drain (a
 * stadium frame keeps that thread busy for 20-50 ms) nor follow the ~15.6 ms
 * steps of GetTickCount64. Deadlines come from the start time, so they do not
 * drift. After a long stall the missed ticks are dropped. */
static volatile LONG g_vblanks = 0;

extern "C" void ncaa_reflections_tick(void);   /* game/reflections.cpp */

static DWORD WINAPI vblank_clock(LPVOID)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    LARGE_INTEGER f, t0, now;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    auto deadline = [&](long long n) { return t0.QuadPart + (LONGLONG)((double)n * 1001.0 / 60000.0 * (double)f.QuadPart); };
#ifdef _WIN32
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#endif
    for (long long n = 1;; n++) {
        for (;;) {
            QueryPerformanceCounter(&now);
            const double left = (double)(deadline(n) - now.QuadPart) / (double)f.QuadPart;   /* s */
            if (left <= 0) break;
#ifdef _WIN32
            LARGE_INTEGER due; due.QuadPart = -(LONGLONG)(left * 1e7) - 1;
            if (timer && SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE)) { WaitForSingleObject(timer, 100); continue; }
#endif
            Sleep(1);
        }
        if (now.QuadPart - deadline(n) > f.QuadPart / 4) { t0 = now; n = 0; }   /* far behind: start over */
        ncaa_reflections_tick();
        cellGcmTickVBlank();
        InterlockedIncrement(&g_vblanks);
    }
    return 0;
}

extern "C" int cellGcm_rest(unsigned spin_us, unsigned max_ms);     /* cellGcmSys.c */
/* Logical processors this program may use. */
static unsigned ncaa_processors(void)
{
    DWORD_PTR own = 0, all = 0; unsigned n = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &own, &all)) for (; own; own &= own - 1) n++;
    if (!n) { SYSTEM_INFO si; GetSystemInfo(&si); n = si.dwNumberOfProcessors; }
    return n;
}
extern "C" bool ncaa_report_closing(void);      /* game/crash_report.cpp: closing a frozen game writes its report. True: it was frozen */
extern "C" volatile long g_ncaa_test_freeze;   /* game/crash_report.cpp: NCAA_REPORT_TEST=freeze */

static DWORD WINAPI frame_clock(LPVOID)
{
    ps3_thread_name("graphics");
    const char* title = getenv("PS3_TITLE");
    if (!title || !*title) title = "ps3recomp";

    /* This thread drains the RSX FIFO, compiles shaders and presents. In-game,
     * ~8 cores of guest threads spin (SPU job kernels polling, PPU wait loops),
     * and at normal priority the drain got so little CPU that a 7-13 ms
     * D3DCompile took 0.5-1.8 s: frames took a minute. The RSX is the
     * pacing resource, so give its thread priority over the spinners.
     * NCAA_DRAIN_PRIO=0 keeps the default. */
    { const char* pe = getenv("NCAA_DRAIN_PRIO");
      if (!pe || atoi(pe) != 0)
          SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); }

    int rsx_ok = (rsx_backend_init(WINDOW_WIDTH, WINDOW_HEIGHT, title) == 0);
    fprintf(stderr, "[rsx] %s backend init %s\n", RSX_BACKEND_NAME,
            rsx_ok ? "OK -- window open" : "FAILED");
#ifdef NCAA_GAME_DLL_HOST
    ncaa_game_read_ahead();
#endif

    unsigned  last_flip = 0;
    LONG      last_vblank = 0;
    CreateThread(NULL, 256u * 1024, vblank_clock, NULL, 0, NULL);

    /* NCAA_CLOCK_DBG=1: every 2 s, the loop's iteration count, average and worst
     * iteration time, and the time spent in drains / presents / pumps. */
    const int clk_dbg = getenv("NCAA_CLOCK_DBG") != NULL;
    LARGE_INTEGER clk_f, clk_t0, clk_it; QueryPerformanceFrequency(&clk_f); QueryPerformanceCounter(&clk_t0);
    double clk_max = 0, clk_drain = 0, clk_pres = 0, clk_pump = 0; unsigned long clk_n = 0;
    const int drain_spin = !(getenv("NCAA_DRAIN_SPIN") && atoi(getenv("NCAA_DRAIN_SPIN")) == 0);
    /* The thread looks for new commands for this long, then sleeps until they come (cellGcm_rest). NCAA_DRAIN_REST=0 polls
     * as before December 28: a whole core at a high priority, mostly for nothing. */
    const char* const rest = getenv("NCAA_DRAIN_REST");
    const unsigned drain_look_us = rest && *rest ? (unsigned)atoi(rest) : ncaa_processors() <= 8 ? 10 : 50;
    const int drain_rest = drain_look_us != 0;
    auto clk_ms = [&](LARGE_INTEGER a) { LARGE_INTEGER b; QueryPerformanceCounter(&b); return (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)clk_f.QuadPart; };
    for (;;) {
        while (g_ncaa_test_freeze) Sleep(100);
        if (clk_dbg) {
            if (clk_n) { double it = clk_ms(clk_it); if (it > clk_max) clk_max = it; }
            QueryPerformanceCounter(&clk_it); clk_n++;
            double el = clk_ms(clk_t0);
            if (el >= 2000.0) {
                fprintf(stderr, "[clock] %lu iters/2s avg=%.3f ms max=%.3f ms drain=%.0f pres=%.0f pump=%.0f ms\n",
                        clk_n, el / clk_n, clk_max, clk_drain, clk_pres, clk_pump);
                clk_n = 0; clk_max = clk_drain = clk_pres = clk_pump = 0; QueryPerformanceCounter(&clk_t0);
            }
        }
        /* NCAA14: the title kicks the FIFO with a plain store to ctrl->put (no
         * import the runtime sees), then polls a back-end label every 250 us.
         * Sleeping a fixed 4 ms here made every GPU fence cost 4-16 ms, and EA's
         * renderer fences many times per frame: the game crawled at ~1 fps.
         * Drain again almost at once while the ring holds unconsumed commands;
         * idle at 1 ms otherwise (timeBeginPeriod(1) is set in main). */
        if (rsx_ok && !drain_rest && (ncaa_fifo_pending() || cellGcm_fifo_kick_pending())) SwitchToThread();
        else if (rsx_ok && drain_rest) cellGcm_rest(drain_look_us, 2);
        else if (rsx_ok && drain_spin) {
            /* Watch ctrl->put for up to ~2 ms instead of sleeping. EA's renderer
             * waits for ring space after each kick (LoopRender spent ~60% of
             * gameplay in that wait), and Sleep(1) -- 1-2 ms on Windows --
             * delayed every kick that landed while the drain was idle.
             * NCAA_DRAIN_SPIN=0 sleeps as before. */
            LARGE_INTEGER s0, s1; QueryPerformanceCounter(&s0);
            const LONGLONG lim = clk_f.QuadPart / 500;   /* 2 ms */
            for (unsigned k = 0;; k++) {
                if (ncaa_fifo_pending() || cellGcm_fifo_kick_pending()) break;
                _mm_pause();
                if ((k & 255) == 255) {
                    QueryPerformanceCounter(&s1);
                    if (s1.QuadPart - s0.QuadPart >= lim) break;
                }
            }
        }
        else Sleep(1);
        if (const LONG vblank = g_vblanks; vblank != last_vblank) {
            last_vblank = vblank;
            cellGcmTickFlip();
            /* Present a pending flip BEFORE draining any further. The flip
             * fires at a get==put frame boundary on the guest thread, so the
             * batch held right now is exactly the completed frame; presenting
             * after the drain races the guest's next-frame writes and shows a
             * mixed one. */
            if (rsx_ok && cellGcm_take_flip_pending()) {
                present_guest_frame();
                last_flip = cellGcm_flip_request_count();
            }
            /* Drain the FIFO every tick. This is what writes the RSX sync-fence
             * labels the game's per-frame logic blocks on, so it has to keep
             * advancing at 60 Hz even while present() throttles. */
            if (rsx_ok) cellGcm_rsx_process_fifo();
        }

        /* Drain at the outer cadence too, not only on the 16 ms tick: titles
         * fence every render pass on a label the drain writes, and one wave of
         * those at 16 ms apiece paces the guest into single-figure frame rates.
         * The real RSX writes them in microseconds. */
        if (rsx_ok) {
            LARGE_INTEGER t_a; QueryPerformanceCounter(&t_a);
            if (cellGcm_take_flip_pending()) {
                present_guest_frame();
                last_flip = cellGcm_flip_request_count();
            }
            if (clk_dbg) { clk_pres += clk_ms(t_a); QueryPerformanceCounter(&t_a); }
            cellGcm_rsx_process_fifo();
            if (clk_dbg) { clk_drain += clk_ms(t_a); QueryPerformanceCounter(&t_a); }

            int pump_rc = rsx_backend_pump();
            if (clk_dbg) clk_pump += clk_ms(t_a);
            if (pump_rc != 0) {
                rsx_ok = 0;              /* window closed */
                /* ...so quit, as the console's Quit Game does, instead of
                 * leaving the game running with no window. */
                ncaa_mods_closed(ncaa_report_closing());
                ps3_host_quit("window closed");
                continue;
            }
            /* Present on a guest flip. A present on a fixed clock can catch the
             * drain mid-frame and flash a partial one. Before the first flip
             * present freely, so the window is not blank during boot. */
            unsigned fc = cellGcm_flip_request_count();
            if (fc != last_flip) {
                present_guest_frame();
                last_flip = fc;
            } else if (fc == 0) {
                rsx_backend_present();
            }
        }
    }
    return 0;
}

/* On the PS3 the game copies 64 common files from the slow disc to the hard disk (USRDIR/hdcache) and reads them from there. Here both
 * are the same disk, and a mod would have to change the copies too. The game has a switch of its own: one routine (0x00406AC8) does nothing
 * when this byte of the cache's object is set. The object is there seconds before that call, while the first videos play.
 * NCAA_HDCACHE=1: the cache as on the PS3. */
static DWORD WINAPI no_disk_cache(void*)
{
    for (;; Sleep(1)) {
        uint32_t at;
        memcpy(&at, vm_base + 0x01C851F4, 4);
        if (!(at = _byteswap_ulong(at))) continue;
        vm_base[at + 0x13E] = 1;
        fprintf(stderr, "[boot] the game reads its common files from the archives, without a copy in hdcache\n");
        return 0;
    }
}

/* ---------------------------------------------------------------------------
 * VFS root
 * -----------------------------------------------------------------------*/
/* Derive the directory holding PS3_GAME from the EBOOT path
 * <root>/PS3_GAME/USRDIR/EBOOT.elf -> <root>. $PS3_VFS_ROOT overrides. */
static char s_vfs_root[1024];

static void derive_vfs_root(const char* eboot)
{
    const char* env = getenv("PS3_VFS_ROOT");
    if (env && *env) { ppu_vfs_root = env; return; }

    strncpy(s_vfs_root, eboot, sizeof s_vfs_root - 1);
    for (char* p = s_vfs_root; *p; p++) if (*p == '\\') *p = '/';
    /* strip EBOOT.elf, USRDIR and PS3_GAME */
    for (int i = 0; i < 3; i++) { char* s = strrchr(s_vfs_root, '/'); if (s) *s = 0; }
    if (!s_vfs_root[0]) strcpy(s_vfs_root, ".");
    ppu_vfs_root = s_vfs_root;
}

/* ---------------------------------------------------------------------------
 * Guest VM
 * -----------------------------------------------------------------------*/
#ifdef _WIN32
/* Demand-paging for the flat VM: reserve the whole 4 GB guest space, which
 * costs no commit, and commit each 64 KB page on first access. Every 32-bit
 * guest offset is then valid, so a garbage guest pointer reads zero instead of
 * killing the process. Faults outside the arena fall through untouched. */
static LONG WINAPI vm_commit_veh(EXCEPTION_POINTERS* ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        ULONG_PTR fault = ep->ExceptionRecord->ExceptionInformation[1];
        uintptr_t base  = (uintptr_t)vm_base;
        if (vm_base && fault >= base && fault < base + VM_SIZE) {
            void* page = (void*)(fault & ~(uintptr_t)0xFFFF);
            if (VirtualAlloc(page, 0x10000, MEM_COMMIT, PAGE_READWRITE))
                return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

static bool alloc_guest_vm(void)
{
#ifdef _WIN32
    AddVectoredExceptionHandler(1, vm_commit_veh);
    vm_base = (uint8_t*)VirtualAlloc(NULL, VM_SIZE, MEM_RESERVE, PAGE_READWRITE);
    ppu_vm_size = 0;              /* the whole space is backed; no OOB guard needed */
#else
    /* No vectored exception handlers off Windows, so the arena is mapped up
     * front and lazily backed by the OS: only pages the title touches cost
     * anything. It spans the whole 32-bit space plus the guard, as on Windows.
     * It used to stop below 0xE0000000, but the raw SPU windows (local store
     * and problem-state registers, runtime/spu/spu_raw.c) live from there up.
     * Every load and store a title made into one was reported as an
     * out-of-bounds access and dropped, so a raw SPU was never loaded or
     * started, and sys_raw_spu_create, which clears the registers through
     * vm_base directly, wrote past the end of the mapping. With the whole
     * space backed, ppu_vm_size 0 also gives the loader's bounds check the
     * one-compare fast path Windows already has.
     *
     * mmap, not calloc: vm_commit() hands vm_base + addr to mprotect, which
     * takes page-aligned addresses only. glibc serves an allocation this big
     * from its own mmap chunk and returns a pointer 16 bytes past the page
     * start, so every commit failed with EINVAL and sys_memory_allocate
     * answered ENOMEM to every call. mmap's base is page-aligned and zeroed. */
    void* p = mmap(NULL, VM_SIZE, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    vm_base = (p == MAP_FAILED) ? nullptr : (uint8_t*)p;
    ppu_vm_size = 0;              /* the whole space is backed; no OOB guard needed */
#endif
    return vm_base != nullptr;
}

/* ---------------------------------------------------------------------------
 * Main
 * -----------------------------------------------------------------------*/
static void harness_guest_caller(uint32_t opd, uint64_t a0, uint64_t a1,
                                 uint64_t a2, uint64_t a3, uint64_t a4,
                                 uint64_t a5, uint64_t a6, uint64_t a7)
{
    ppu_guest_call(opd, a0, a1, a2, a3, a4, a5, a6, a7);
}

/* ---------------------------------------------------------------------------
 * Running the guest
 * -----------------------------------------------------------------------*/
#if defined(__APPLE__)
/* AppKit only runs on the process's main thread. The Metal backend creates
 * its window and pumps its events with dispatch_sync onto the main queue
 * when it is called from any other thread, as it is from the frame clock.
 * With the guest on the main thread nothing ever serviced that queue: the
 * frame clock blocked in its first rsx_backend_init, no vblank or flip was
 * ever delivered and the FIFO never drained. A title that waits for a flip
 * hangs there. So the guest runs on a thread of its own, with the same
 * 256 MB host stack every guest thread gets (sys_ppu_thread.c), and the
 * main thread turns the run loop until ppu_run returns. Headless runs never
 * touch the main queue, which is why CI does not see the difference. */
struct guest_run { uint32_t entry, stack_top; int rc; volatile int done; };

static void* guest_thread(void* arg)
{
    guest_run* g = (guest_run*)arg;
    g->rc = ppu_run(g->entry, g->stack_top);
    __atomic_store_n(&g->done, 1, __ATOMIC_RELEASE);
    CFRunLoopStop(CFRunLoopGetMain());
    return nullptr;
}

static int run_guest(uint32_t entry, uint32_t stack_top)
{
    static guest_run g;
    g.entry = entry; g.stack_top = stack_top; g.rc = 0; g.done = 0;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256u * 1024u * 1024u);
    pthread_t th;
    int err = pthread_create(&th, &attr, guest_thread, &g);
    pthread_attr_destroy(&attr);
    if (err != 0) {
        fprintf(stderr, "[boot] could not start the guest thread (%d)\n", err);
        return -1;
    }
    /* Short slices: CFRunLoopStop only ends a run that is already going. */
    while (!__atomic_load_n(&g.done, __ATOMIC_ACQUIRE))
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
    pthread_join(th, nullptr);
    return g.rc;
}
#else
static int run_guest(uint32_t entry, uint32_t stack_top) { return ppu_run(entry, stack_top); }
#endif

/* NCAA14 watchdog hooks (see NCAA_WATCHDOG in main). */
extern "C" void ncaa_sdl_input_start(void);  /* game/sdl_input.cpp */
extern "C" void ncaa_report_start(void);     /* game/crash_report.cpp */
extern "C" void ncaa_dialogs_start(void);    /* game/dialogs.cpp */
extern "C" void ncaa_slow_frames_start(void);     /* game/slow_frames.cpp */
extern "C" void ncaa_perf_start(void);       /* game/perf_log.cpp */
extern "C" void ncaa_shaders_start(void);    /* game/shader_programs.cpp */
extern "C" void ncaa_dump_sync_objects(void); /* game/ncaa_debug.c */
extern "C" void ncaa_dump_watch_words(void);  /* game/ncaa_debug.c */
extern "C" const char* g_hle_inflight[];      /* ppu_hle.cpp, 64 entries */
extern "C" void ppu_report_guest_lrs(void);  /* ppu_loader.cpp */

int main(int argc, char** argv)
{
    if (argc < 2) {
        printf("usage: %s <PPU ELF>\n", argv[0]);
        return 2;
    }

#ifdef _WIN32
#pragma comment(lib, "winmm.lib")
    /* 1 ms timer resolution. The default granularity is about 15.6 ms, which
     * inflates every shorter wait the title makes and throttles the whole
     * thing. POSIX timers are already fine-grained. */
    timeBeginPeriod(1);
    setvbuf(stdout, NULL, _IONBF, 0);   /* unbuffered: do not lose prints on a kill */
    /* NCAA_PRIORITY=high: ahead of the other programs on the PC, for one with few cores and a browser open (docs/older-pcs.md).
     * Above normal, not "high": Windows' own input and sound threads stay ahead of the game. */
    { const char* p = getenv("NCAA_PRIORITY"); if (p && !strcmp(p, "high")) SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS); }
#endif

    printf("=== ps3recomp game runner ===\n");

    ncaa_report_start();      /* crash, freeze and lost graphics device reports */
    { const char *disc = getenv("PS3_VFS_ROOT"), *hdd = getenv("PS3_HDD0_ROOT");       /* before the first game file is opened */
      char update[1024] = ""; if (hdd && *hdd) snprintf(update, sizeof update, "%s/game/BLUS31159", hdd);
      ncaa_menus_start();     /* our entries in the game's menus, which the mod loader puts in place */
      ncaa_mods_start(disc, update, argv[1]); }
    ncaa_slow_frames_start();
    ncaa_perf_start();        /* the performance log (NCAA_PERF_LOG=0: off) */
    ncaa_shaders_start();     /* pipelines built ahead of time, during the intro and the menus */
    ncaa_sdl_input_start();   /* SDL3 gamepads -> cellPad (game/sdl_input.cpp) */
    ncaa_dialogs_start();     /* the system's questions and save lists (NCAA_DIALOGS=0: answered without asking) */

    if (!alloc_guest_vm()) {
        fprintf(stderr, "ERROR: could not allocate the guest address space\n");
        return 1;
    }
    /* The pages of unchanged meshes and textures are made read-only (the renderer's MESH_WATCH and TEX_WATCH). Before any guest
     * code runs, so that no file read is under way that was not announced. */
    { const char *mesh = getenv("MESH_WATCH"), *tex = getenv("TEX_WATCH");
      if (!(mesh && *mesh == '0' && tex && *tex == '0')) vm_watch_start(); }

    uint32_t entry = ppu_load_elf(argv[1]);
    if (!entry) {
        fprintf(stderr, "ERROR: could not load %s\n", argv[1]);
        return 1;
    }

    ncaa_mods_words(vm_base, 0x10000000);      /* before the game reads them */
    { const char* e = getenv("NCAA_HDCACHE");
      if (!(e && *e == '1')) if (HANDLE h = CreateThread(NULL, 0, no_disk_cache, NULL, 0, NULL)) CloseHandle(h); }
    derive_vfs_root(argv[1]);
    printf("[boot] VFS root: %s\n", ppu_vfs_root);

#ifdef NCAA_GAME_DLL_HOST
    if (!ncaa_game_load()) return 1;   /* the lifted code is in game.dll: game/game_host.cpp */
#endif
    ppu_recomp_register();   /* lifted function table -> address map */
    ncaa_menus_link();       /* the call through which the menus reach this program (menus.cpp) */
    ncaa_memory_link();      /* the game's requests for memory (memory.cpp) */
    ps3_load_prx_modules();  /* this game's lifted system PRX, if it has any */
    ppu_hle_init();          /* firmware import NID -> HLE handlers */
    ppu_sysprx_register();   /* boot-critical CRT */
    ppu_fs_register();       /* cellFs over the game directory */
    lv2_init_syscalls();     /* the lv2 syscall table */

    /* Install the guest-callback hook, then start the frame clock. It no-ops
     * until the title registers its vblank and flip handlers during init. */
    g_ps3_guest_caller = harness_guest_caller;
    CreateThread(NULL, 4u * 1024 * 1024, frame_clock, NULL, 0, NULL);

    /* NCAA14: the template never starts the guest-PC sampler, so PS3_SAMPLE=<ms>
     * did nothing. It no-ops unless PS3_SAMPLE is set. */
    { extern void ps3_sampler_start(void); ps3_sampler_start(); }

    /* NCAA14: NCAA_WATCHDOG=<seconds> -- every N seconds, print which HLE call
     * each guest thread is inside and every thread's last direct-call lr / r3.
     * The template has no equivalent of boot_main's watchdog, and a thread parked
     * in an lv2 wait is otherwise invisible (the syscall trace only logs calls
     * after they return; the sampler only sees ntdll). Read-only: nothing is
     * suspended, so it cannot deadlock on a CRT lock a guest thread holds. */
    if (const char* wd = getenv("NCAA_WATCHDOG")) {
        unsigned sec = (unsigned)atoi(wd); if (!sec) sec = 10;
        CreateThread(NULL, 0, [](LPVOID p) -> DWORD {
            const unsigned s = (unsigned)(uintptr_t)p;
            for (unsigned tick = 1;; tick++) {
                Sleep(s * 1000u);
                fprintf(stderr, "[WATCHDOG] ---- t=%us ----\n", tick * s);
                for (unsigned t = 0; t < 64u; t++)
                    if (g_hle_inflight[t])
                        fprintf(stderr, "[WATCHDOG]   guest-tid %-3u inside HLE %s\n", t, g_hle_inflight[t]);
                ppu_report_guest_lrs();
                ncaa_dump_sync_objects();   /* game/ncaa_debug.c */
                ncaa_dump_watch_words();
            }
        }, (LPVOID)(uintptr_t)sec, 0, NULL);
    }

    printf("\n[boot] dispatching entry OPD 0x%08X (stack top 0x%08X)\n\n",
           entry, STACK_TOP);

    /* A title that reads its own stack bounds (to find data its parent left
     * below the top, say) gets the stack it really runs on. */
    g_ppu_main_stack_addr = STACK_TOP - STACK_SIZE;
    g_ppu_main_stack_size = STACK_SIZE;

    int rc = run_guest(entry, STACK_TOP);
    printf("\n[boot] ppu_run returned %d (entry function unwound)\n", rc);

    /* A title that called sys_process_exit never reaches this line: that path
     * ends in the host exit(). Getting here means the entry function returned
     * instead, so hand back the status the guest published if it published
     * one. Returning a hardcoded 0 would report success for a run that never
     * got anywhere. */
    return g_sys_process_exit_called ? (int)g_sys_process_exit_code : 0;
}
