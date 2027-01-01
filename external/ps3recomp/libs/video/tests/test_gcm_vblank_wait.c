/* Vblanks are counted, and a frame limit built on them holds (cellGcmSys.c).
 *
 * A title may hold a frame with a GPU semaphore: ACQUIRE label == 0, then
 * RELEASE label = 2, and a vblank handler that counts the label down (NCAA
 * Football 14, 30 FPS gameplay). Two things broke that:
 *
 *  - ticks that arrived between two pumps reached the handler as one;
 *  - with GCM_SEMA_ACQUIRE_MS the bound of an acquire was measured from the
 *    first time that label and value were ever waited on, so once the title
 *    had run that long every wait gave up at once.
 *
 * The first part ticks several times per pump. The second runs frames for
 * several times the bound, ticking only while the walker is held, and checks
 * that no acquire passed before the handler had counted the label to 0.
 * Last, a label nobody counts down is still given up on after the bound.
 *
 * gcc -std=gnu17 -I include -I libs/video
 *   libs/video/tests/test_gcm_vblank_wait.c -ffunction-sections
 *   -fdata-sections -Wl,--gc-sections -pthread -o /tmp/test_gcm_vblank_wait
 *   (clang on macOS: -Wl,-dead_strip)
 */
#include "../cellGcmSys.c"
#include "fifo_fast_stub.h"
#include "../rsx_tiling.c"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* GCM_REPORT_SPU_HOLD_MS asks the SPU task layer whether a task round is
 * running; there are no SPU tasks here. */
int spu_taskset_round_busy(uint32_t* ts, uint32_t* tid) { (void)ts; (void)tid; return 0; }
uint8_t* vm_base;
uint32_t ppu_vm_size;
int g_resv_store_active;
uint32_t g_ww_lo, g_ww_hi;
void ppu_resv_break_store(uint64_t ea) { (void)ea; }
void ps3_ww_report_inline(uint32_t a, uint64_t v, int w) { (void)a; (void)v; (void)w; }
int spu_coh_is_reserved(uint32_t a) { (void)a; return 0; }
void spu_coh_notify_write(uint32_t a) { (void)a; }
/* cellGcm_rest watches the title's writes; no test here rests. */
void spu_coh_watch_add(spu_coh_watch* w, uint32_t ea, void (*f)(void*), void* u) { (void)w; (void)ea; (void)f; (void)u; }
void spu_coh_watch_remove_unmark(spu_coh_watch* w, int m) { (void)w; (void)m; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}
ps3_guest_caller_fn g_ps3_guest_caller;
/* The walker's other consumers: no graphics backend, no lifted program. */
PPU_THREAD_LOCAL ppu_context* g_active_ctx;
u32 g_rsx_last_reference;
void (*g_spu_put_hook)(uint32_t ea, uint32_t size);
void ppu_dump_bctrl_ring(uint32_t n, const char* why) { (void)n; (void)why; }
void ppu_dump_guest_stack(ppu_context* c, const char* why) { (void)c; (void)why; }
void rsx_state_init(rsx_state* state) { (void)state; }
int  rsx_process_method(rsx_state* state, u32 method, u32 data) { (void)state; (void)method; (void)data; return 0; }
/* No microcode or constant runs here: the walker hands every word to
 * rsx_process_method instead. */
int  rsx_process_vp_run(rsx_state* state, u32 method, const u8* src, u32 count)
{ (void)state; (void)method; (void)src; (void)count; return 0; }
int  rsx_draw_engine_enabled(void) { return 0; }
rsx_backend* rsx_get_backend(void) { return NULL; }
void rsx_draw_engine_method(u32 method, u32 arg) { (void)method; (void)arg; }
void rsx_draw_engine_note_flip(u32 buffer_id) { (void)buffer_id; }
void rsx_draw_engine_guest_read(u32 l, u32 o, u32 p, u32 w, u32 h) { (void)l; (void)o; (void)p; (void)w; (void)h; }
void rsx_draw_engine_guest_wrote(u32 l, u32 o, u32 p, u32 w, u32 h) { (void)l; (void)o; (void)p; (void)w; (void)h; }
int  rsx_live_draw_enabled(void) { return 0; }
void rsx_live_draw_method(u32 method, u32 arg) { (void)method; (void)arg; }
int  rsx_live_draw_blit(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 w, u32 h)
{ (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)w; (void)h; return 0; }
void rsx_live_draw_note_resolve(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; }
int  rsx_live_draw_resolve_blit(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h,
                                u32 i, u32 j, u32 k, u32 l)
{ (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; return 0; }

/* The D3D12 blits, the RPCS3 capture writer and the local-store watch. */
int  rsx_rrc_enabled(void) { return 0; }
void rsx_rrc_word(u32 reg, u32 value, int ni, u32 i, u32 count, const rsx_state* st)
{ (void)reg; (void)value; (void)ni; (void)i; (void)count; (void)st; }
void rsx_draw_engine_set_display_buffer(u32 id, u32 l, u32 o, u32 p, u32 w, u32 h)
{ (void)id; (void)l; (void)o; (void)p; (void)w; (void)h; }
void rsx_live_draw_set_display_buffer(u32 id, u32 l, u32 o, u32 p, u32 w, u32 h)
{ (void)id; (void)l; (void)o; (void)p; (void)w; (void)h; }
int g_spu_ls_watch_n;
void spu_ls_watch_slow(uint32_t a, int w, const uint8_t* p, uint32_t pc, uint32_t lr)
{ (void)a; (void)w; (void)p; (void)pc; (void)lr; }
#ifdef _WIN32
void rsx_d3d12_guest_read(u32 a, u32 p, u32 w, u32 h) { (void)a; (void)p; (void)w; (void)h; }
void rsx_d3d12_blit_rt(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; }
#endif

#define SEMA_OFF  0x50u
#define LABEL_EA  (GCM_LABEL_GUEST_BASE + SEMA_OFF)
#define BOUND_MS  "60"

/* The probe between ACQUIRE and RELEASE: the label the acquire passed on. */
static u32 frames, early;
void rsx_raise_user_cmd(uint32_t arg) { (void)arg; frames++; early += vm_read32(LABEL_EA) != 0; }

static u32 vbl_calls, vbl_last, vbl_gaps;
static void on_vblank(uint32_t opd, uint64_t count, uint64_t b, uint64_t c, uint64_t d,
                      uint64_t e, uint64_t f, uint64_t g, uint64_t h)
{
    (void)opd; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h;
    if (vbl_calls && (u32)count != vbl_last + 1) vbl_gaps++;
    vbl_calls++; vbl_last = (u32)count;
    const u32 v = vm_read32(LABEL_EA);
    if (v) vm_write32(LABEL_EA, v - 1);
}
#ifdef _WIN32
static void ms_sleep(unsigned ms) { Sleep(ms); }
#else
static void ms_sleep(unsigned ms) { usleep(ms * 1000); }
#endif

#define IO_ADDR   0x00100000u
#define IO_SIZE   0x00100000u
#define CMD_SIZE  0x00010000u

static uint32_t g_heap = 0x00400000u;
static u32 host_alloc(u32 size, u32 align)
{
    if (!align) align = 4;
    g_heap = (g_heap + align - 1u) & ~(align - 1u);
    u32 r = g_heap;
    g_heap += size;
    return r;
}
static void gw32(uint32_t ea, uint32_t v)
{
    uint8_t* p = vm_base + ea;
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static void host_w32(u32 ea, u32 v) { gw32(ea, v); }

static int fails;
static void check(int ok, const char* what)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
    fails += !ok;
}

/* An incrementing method header: count words, subchannel subch. */
static u32 put_cmd(u32 io, u32 subch, u32 method, u32 count, const u32* args)
{
    gw32(IO_ADDR + io, (count << 18) | (subch << 13) | method);
    for (u32 i = 0; i < count; i++) gw32(IO_ADDR + io + 4 + i * 4, args[i]);
    return io + 4 + count * 4;
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
#ifdef _WIN32
    _putenv_s("GCM_SEMA_ACQUIRE", "1"); _putenv_s("GCM_SEMA_ACQUIRE_MS", BOUND_MS);
#else
    setenv("GCM_SEMA_ACQUIRE", "1", 1); setenv("GCM_SEMA_ACQUIRE_MS", BOUND_MS, 1);
#endif
    const uint32_t vm_size = ppu_hle_inject_base + 0x10000u;
    vm_base = (uint8_t*)calloc(1, vm_size);
    if (!vm_base) { puts("FAIL: guest VM alloc"); return 1; }
    ppu_vm_size = vm_size;
    u32 ctx_out = host_alloc(4, 4);
    (void)cellGcmSetupContext(ctx_out, CMD_SIZE, IO_SIZE, IO_ADDR, host_alloc, host_w32);
    const uint32_t ctrl = (uint32_t)(uintptr_t)cellGcmGetControlRegister();

    /* Every tick reaches the handler, with its own count. */
    g_ps3_guest_caller = on_vblank;
    s_vblank_handler_opd = 0x100;
    for (int i = 0; i < 3; i++) cellGcmTickVBlank();
    ppu_gcm_pump();
    check(vbl_calls == 3 && !vbl_gaps, "three ticks before a pump make three calls, in order");
    ppu_gcm_pump();
    check(vbl_calls == 3, "nothing is delivered twice");
    for (int i = 0; i < 100; i++) cellGcmTickVBlank();
    ppu_gcm_pump();
    check(vbl_calls > 3 && vbl_calls <= 3 + 16 && vbl_last == s_vblank_count, "a long stall is capped and ends on the newest");

    /* Frames that each hold for two vblanks. */
    const u32 off = SEMA_OFF, zero = 0, two = 2, N = 40;
    u32 io = 0;
    for (u32 f = 0; f < N; f++) {
        io = put_cmd(io, 0, 0x64u, 1, &off);
        io = put_cmd(io, 0, 0x68u, 1, &zero);
        io = put_cmd(io, 7, 0x0B00u, 1, &zero);
        io = put_cmd(io, 0, 0x6Cu, 1, &two);
    }
    gw32(ctrl + 0, io);
    u32 ticks = 0;
    for (int i = 0; i < 2000 && frames < N; i++) {
        cellGcm_rsx_process_fifo();
        ms_sleep(2);
        cellGcmTickVBlank(); ppu_gcm_pump(); ticks++;
    }
    printf("       %u frames in %u vblanks, %u acquires passed early\n", frames, ticks, early);
    check(frames == N && early == 0, "no wait is cut short, however long the title has run");
    check(ticks >= 2 * (N - 1) && ticks <= 2 * N + 2, "each frame takes two vblanks");

    /* Nobody counts the label down any more: the bound ends the wait. */
    s_vblank_handler_opd = 0;
    vm_write32(LABEL_EA, 5);
    io = put_cmd(io, 0, 0x68u, 1, &zero);
    io = put_cmd(io, 7, 0x0B00u, 1, &zero);
    gw32(ctrl + 0, io);
    int t = 0;
    for (; t < 1000 && frames == N; t += 5) { cellGcm_rsx_process_fifo(); ms_sleep(5); }
    check(frames == N + 1 && t >= 20, "a label nobody writes is given up on after the bound");

    puts(fails ? "FAILED" : "PASS");
    return fails != 0;
}
