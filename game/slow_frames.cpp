/* What the game's threads did during a frame that came late. For our own tests; off unless asked for.
 *
 *   NCAA_SLOW_FRAMES=<file>      where to write
 *   NCAA_SLOW_FRAMES_MS=<ms>     how long a frame has to take (42: a cutscene frame of 33 ms that missed its turn)
 *
 * A thread looks at the game's loops, its job workers and the graphics thread about once a millisecond, at the other ppu and
 * spu threads every 16th time, and keeps the last seconds in memory. When a frame was late, the samples between the frame
 * before it and itself are written. Every 31st frame of 33 ms is written too, to compare with. tools/slow_frames.py reads
 * the file.
 *
 *   F <flip> <ms> late|normal
 *   T <number> <thread name>
 *   S <ms into the frame> <thread number> <address> <address> ...      innermost first
 *
 * An address is a guest function (8 digits), g+<offset> in game.dll outside the PPU functions, h+<offset> in ncaa14.exe,
 * or the name of another module. */
#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" unsigned cellGcm_flip_request_count(void);     /* libs/video/cellGcmSys.c */
extern "C" uint32_t ppu_prof_resolve_host(void* ra);      /* ppu_loader.cpp */

enum { THREADS = 48, DEPTH = 24, RING = 1 << 16 };
struct thread_t { DWORD id; HANDLE h; char name[64]; bool ppu, often, skip; DWORD64 stack_end; };
struct sample_t { LONGLONG t; uint16_t thread, depth; uint64_t pc[DEPTH]; };

static thread_t s_th[THREADS]; static volatile LONG s_nth;
static sample_t* s_ring; static uint32_t s_head, s_faults;

/* The end of a thread's stack, from its environment block. */
static DWORD64 stack_end(HANDLE h)
{
    typedef LONG (WINAPI* query_fn)(HANDLE, int, PVOID, ULONG, PULONG);
    static query_fn query = (query_fn)(void*)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread");
    struct { LONG status; PVOID teb; PVOID pid, tid; ULONG_PTR mask; LONG prio, base; } b = {};
    return query && query(h, 0, &b, sizeof b, NULL) >= 0 && b.teb ? (DWORD64)((NT_TIB*)b.teb)->StackBase : 0;
}

static void find_threads(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 e = { sizeof e };
    for (BOOL ok = Thread32First(snap, &e); ok && s_nth < THREADS; ok = Thread32Next(snap, &e)) {
        if (e.th32OwnerProcessID != GetCurrentProcessId() || e.th32ThreadID == GetCurrentThreadId()) continue;
        bool known = false; for (int i = 0; i < s_nth; i++) known |= s_th[i].id == e.th32ThreadID;
        if (known) continue;
        HANDLE h = OpenThread(THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, e.th32ThreadID); if (!h) continue;
        PWSTR w = NULL; char name[64] = ""; GetThreadDescription(h, &w);
        if (w) { WideCharToMultiByte(CP_UTF8, 0, w, -1, name, sizeof name, NULL, NULL); name[sizeof name - 1] = 0; LocalFree(w); }
        if (strncmp(name, "ppu", 3) && strncmp(name, "spu", 3) && strcmp(name, "graphics")) { CloseHandle(h); continue; }
        thread_t& t = s_th[s_nth]; t.id = e.th32ThreadID; t.h = h; t.stack_end = stack_end(h); t.ppu = !strncmp(name, "ppu", 3); memcpy(t.name, name, sizeof name);
        t.often = !strncmp(name, "ppu Loop", 8) || !strcmp(name, "graphics") || strstr(name, "Render-");      /* the rest mostly wait */
        InterlockedIncrement(&s_nth);
    }
    CloseHandle(snap);
}

/* The addresses on a stack. A thread can stand where its registers do not describe its stack yet, or no longer: a function
 * that keeps a frame register is only followed when that register points into the stack. The rest is caught. */
static int walk(CONTEXT* c, DWORD64 end, uint64_t* pc, int want)
{
    int depth = 0;
    __try {
        while (depth < want && c->Rip) {
            pc[depth++] = c->Rip;
            if (c->Rsp + 8 > end || c->Rsp & 7) break;
            DWORD64 base, frame; PVOID data; PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(c->Rip, &base, NULL);
            if (!rf) { c->Rip = *(DWORD64*)c->Rsp; c->Rsp += 8; continue; }
            const int reg = ((const uint8_t*)(base + rf->UnwindData))[3] & 15;         /* UNWIND_INFO.FrameRegister; 0 is none */
            const DWORD64 v = (&c->Rax)[reg];
            if (reg && (v < c->Rsp || v >= end)) break;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c->Rip, rf, c, &data, &frame, NULL);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { s_faults++; }
    return depth;
}

static LONGLONG s_hz;
/* When one look took over 5 ms: the thread that was looked at, and in which of the four steps (stop, registers, stack, go on). */
struct held_t { LONGLONG t; float ms; uint16_t thread, step; };
static held_t s_held[64]; static volatile LONG s_nheld;
/* No heap, no lock and no output while the thread stands still. */
static void look_at(int i, LONGLONG now)
{
    sample_t& s = s_ring[s_head & (RING - 1)]; int depth = 0;
    const int want = s_th[i].ppu ? DEPTH : 6;
    CONTEXT c; c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    LARGE_INTEGER t[5]; QueryPerformanceCounter(&t[0]);
    if (SuspendThread(s_th[i].h) == (DWORD)-1) return;         /* it has ended */
    QueryPerformanceCounter(&t[1]); const BOOL got = GetThreadContext(s_th[i].h, &c); QueryPerformanceCounter(&t[2]);
    if (got) depth = walk(&c, s_th[i].stack_end, s.pc, want);
    QueryPerformanceCounter(&t[3]); ResumeThread(s_th[i].h); QueryPerformanceCounter(&t[4]);
    for (int k = 0; k < 4; k++) if ((t[k + 1].QuadPart - t[k].QuadPart) * 200 > s_hz) {
        s_held[s_nheld & 63] = { t[k].QuadPart, (float)((double)(t[k + 1].QuadPart - t[k].QuadPart) * 1e3 / (double)s_hz), (uint16_t)i, (uint16_t)k }; InterlockedIncrement(&s_nheld);
        if (!s_th[i].often) s_th[i].skip = true;       /* inside a read from the disk it only stands still when that is done: 335 ms */
    }
    s.t = now; s.thread = (uint16_t)i; s.depth = (uint16_t)depth; s_head++;
}

static void write_address(FILE* f, uint64_t pc, bool ppu)
{
    HMODULE m = NULL, game = GetModuleHandleA("game.dll"), host = GetModuleHandleA(NULL);
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)pc, &m);
    if (m && m == game) {
        if (ppu) fprintf(f, " %08X", ppu_prof_resolve_host((void*)pc));
        else fprintf(f, " g+%llX", (unsigned long long)(pc - (uint64_t)m));
    } else if (m && m == host) fprintf(f, " h+%llX", (unsigned long long)(pc - (uint64_t)m));
    else {
        char file[MAX_PATH] = "?"; if (m) GetModuleFileNameA(m, file, sizeof file);
        const char* s = strrchr(file, '\\'); fprintf(f, " %s", s ? s + 1 : file);
    }
}

/* The frames to write. The watcher only adds; everything slow is done here, so that it never misses a frame: finding new
 * threads (a snapshot of the whole system), naming addresses and writing. The ring holds several seconds. */
struct frame_t { unsigned flip; double ms; bool late; LONGLONG from; uint32_t end; };
static frame_t s_frames[256]; static volatile LONG s_nframes; static HANDLE s_wake;

static DWORD WINAPI writer(LPVOID p)
{
    FILE* f = fopen((const char*)p, "w"); if (!f) { fprintf(stderr, "[slow] cannot write %s\n", (const char*)p); return 0; }
    LONG done = 0, told = 0, told_held = 0; ULONGLONG listed = 0;
    for (;;) {
        WaitForSingleObject(s_wake, 1000);
        if (GetTickCount64() - listed > 5000) { listed = GetTickCount64(); find_threads(); }
        for (; done < s_nframes; done++) {
            const frame_t& r = s_frames[done & 255];
            for (; told < s_nth; told++) fprintf(f, "T %ld %s\n", told, s_th[told].name);
            fprintf(f, "F %u %.1f %s\n", r.flip, r.ms, r.late ? "late" : "normal");
            uint32_t i = r.end > RING - 4096 ? r.end - (RING - 4096) : 0;
            while (i < r.end && s_ring[i & (RING - 1)].t <= r.from) i++;
            for (; i < r.end; i++) {
                const sample_t& s = s_ring[i & (RING - 1)];
                fprintf(f, "S %.1f %u", (double)(s.t - r.from) * 1e3 / (double)s_hz, s.thread);
                for (int k = 0; k < s.depth; k++) write_address(f, s.pc[k], s_th[s.thread].ppu);
                fputc('\n', f);
            }
            for (; told_held < s_nheld; told_held++) { const held_t& h = s_held[told_held & 63]; static const char* const step[] = { "stop", "registers", "stack", "go on" };
                fprintf(f, "H %.1f %.1f %s: %s\n", (double)(h.t - r.from) * 1e3 / (double)s_hz, h.ms, step[h.step], s_th[h.thread].name); }
            fflush(f);
        }
    }
}

static DWORD WINAPI watch(LPVOID p)
{
    const char* e = getenv("NCAA_SLOW_FRAMES_MS"); const double limit = e && *e ? atof(e) : 42;
    s_ring = (sample_t*)VirtualAlloc(NULL, sizeof(sample_t) * RING, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); if (!s_ring) return 0;
    LARGE_INTEGER q, n; QueryPerformanceFrequency(&q); QueryPerformanceCounter(&n); s_hz = q.QuadPart;
    s_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (HANDLE h = CreateThread(NULL, 0, writer, p, 0, NULL)) CloseHandle(h);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    /* Sleep(1) can take 15 ms for a program whose window is covered. */
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    LONGLONG shown = n.QuadPart; unsigned last = 0;
    for (unsigned round = 0;; round++) {
        LARGE_INTEGER due; due.QuadPart = -5000;        /* 0.5 ms */
        if (timer && SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE)) WaitForSingleObject(timer, 100); else Sleep(1);
        QueryPerformanceCounter(&n);
        const unsigned flip = cellGcm_flip_request_count();
        if (flip != last) {
            const double ms = (double)(n.QuadPart - shown) * 1e3 / (double)q.QuadPart;
            const bool late = ms >= limit && ms < 1000, normal = !late && ms > 28 && ms < 38 && flip % 31 == 0;
            if (last && (late || normal)) {
                s_frames[s_nframes & 255] = { flip, ms, late, shown, s_head };
                InterlockedIncrement(&s_nframes); SetEvent(s_wake);
            }
            last = flip; shown = n.QuadPart;
        }
        for (int i = 0; i < s_nth; i++) if (!s_th[i].skip && (s_th[i].often || (round + i) % 16 == 0)) look_at(i, n.QuadPart);
    }
}

extern "C" void ncaa_slow_frames_start(void)
{
    const char* file = getenv("NCAA_SLOW_FRAMES");
    if (file && *file) if (HANDLE h = CreateThread(NULL, 0, watch, (LPVOID)file, 0, NULL)) CloseHandle(h);
}
#else
extern "C" void ncaa_slow_frames_start(void) {}
#endif
