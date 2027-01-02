/* Reports for a crash, a freeze and a lost graphics device.
 *
 * Each writes run/reports/<kind>-<date>-<time>.txt and a .dmp beside it (every thread's stack; open it in
 * Visual Studio or WinDbg with ncaa14.pdb). NCAA_REPORT_DIR moves the folder. The files stay on this PC. A dump
 * holds pieces of the game's memory, so do not post one publicly.
 *
 * Freeze: no new frame for NCAA_HANG_SECS seconds (30; 0 turns it off), or none at all in four times that. The game
 * is left running: it is one report per freeze, and a line is added if the frames come back. Closing the window of a
 * game that has stood still for 5 seconds writes the report at once.
 */
#ifdef _WIN32
#include <atomic>
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>
#include <crtdbg.h>
#include <ctype.h>
#include <fcntl.h>
#include <io.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../external/ps3recomp/libs/system/host_ui.h"
#include "mods.h"
#pragma comment(lib, "dbghelp.lib")

extern "C" unsigned cellGcm_flip_request_count(void);   /* libs/video/cellGcmSys.c */
extern "C" const char* g_hle_inflight[];                /* ppu_hle.cpp, 64 entries */
extern "C" void ppu_report_guest_lrs(void);             /* ppu_loader.cpp */
extern "C" void ncaa_dump_sync_objects(void);           /* ncaa_debug.c */
extern "C" void ncaa_dump_watch_words(void);            /* ncaa_debug.c */
extern "C" volatile uint32_t g_spu_unheard_events, g_spu_unheard_thread, g_spu_unheard_port;      /* lv2_register.c */
extern "C" void spu_report_contexts(void);              /* spu_channels.c */
extern "C" void spu_visit_contexts(void (*visit)(void* user, uint32_t spu_id, uint32_t pc, const uint8_t* ls), void* user);      /* spu_channels.c */
extern "C" int ncaa_spu_recent(int queue, int i, uint32_t job[4], long long* ended);      /* spu_idle.c */
extern "C" void ncaa_perf_note(const char* what);        /* perf_log.cpp */
extern "C" void ncaa_describe_run(char* to, size_t size);        /* perf_log.cpp */
extern "C" uint8_t* vm_base;
extern "C" int edat_progress(void);                     /* libs/filesystem/edat.c */
extern "C" void (*g_rsx_device_lost_hook)(const char* where, long reason);   /* rsx_d3d12_backend.c, patch 0063 */

extern "C" { volatile long g_ncaa_test_freeze = 0; }      /* read by frame_clock in main.cpp */

static char      s_dir[MAX_PATH];
static ULONGLONG s_start;
static volatile LONG s_crashed;

/* WriteFile, not the CRT: a crashed thread may hold a stream's lock. */
static void put(HANDLE f, const char* fmt, ...)
{
    char line[1024];
    va_list ap; va_start(ap, fmt);
    int n = _vsnprintf_s(line, sizeof line, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(line);
    DWORD wrote; WriteFile(f, line, (DWORD)n, &wrote, NULL);
}

static HANDLE open_report(const char* kind, char base[MAX_PATH])
{
    SYSTEMTIME t; GetLocalTime(&t);
    _snprintf_s(base, MAX_PATH, _TRUNCATE, "%s\\%s-%04u%02u%02u-%02u%02u%02u", s_dir, kind,
                t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    char path[MAX_PATH]; _snprintf_s(path, sizeof path, _TRUNCATE, "%s.txt", base);
    HANDLE f = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    char note[96]; _snprintf_s(note, sizeof note, _TRUNCATE, "%s after %.1f minutes", kind, (GetTickCount64() - s_start) / 60000.0);
    ncaa_perf_note(note);     /* also when the report itself cannot be written */
    if (f == INVALID_HANDLE_VALUE) return f;
    put(f, "%s after %.1f minutes, %u frames\r\n", kind, (GetTickCount64() - s_start) / 60000.0, cellGcm_flip_request_count());
    return f;
}

#ifdef NCAA_GAME_DLL_HOST
/* game.dll is made on the player's PC and has no symbol file. The function table knows where each PPU function
 * starts. SPU functions are not in it: the same setup gives the same game.dll, so the offset finds those. */
struct guest_function { uint64_t addr; void (*func)(void*); const char* name; };
extern "C" const guest_function function_table[];
extern "C" const uint64_t function_table_count;

static void put_guest_function(HANDLE f, const char* address)
{
    const guest_function* best = NULL;
    for (uint64_t i = 0; i < function_table_count; i++) {
        const char* p = (const char*)(void*)function_table[i].func;
        if (p <= address && (!best || p > (const char*)(void*)best->func)) best = &function_table[i];
    }
    if (best && address - (const char*)(void*)best->func < 0x40000)
        put(f, "  func_%08X+0x%llX", (unsigned)best->addr, (unsigned long long)(address - (const char*)(void*)best->func));
}
#endif

static void put_address(HANDLE f, const char* label, void* address)
{
    HMODULE m = NULL; char name[MAX_PATH] = "?";
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)address, &m);
    if (m) GetModuleFileNameA(m, name, sizeof name);
    const char* file = strrchr(name, '\\');
    put(f, "%s%p  %s+0x%llX", label, address, file ? file + 1 : name, (unsigned long long)((char*)address - (char*)m));
#ifdef NCAA_GAME_DLL_HOST
    if (file && !_stricmp(file + 1, "game.dll")) { put_guest_function(f, (const char*)address); put(f, "\r\n"); return; }
#endif
    /* Lifted functions are named after their guest address: func_XXXXXXXX. */
    alignas(SYMBOL_INFO) char room[sizeof(SYMBOL_INFO) + 256] = {};
    SYMBOL_INFO* sym = (SYMBOL_INFO*)room; sym->SizeOfStruct = sizeof(SYMBOL_INFO); sym->MaxNameLen = 255;
    DWORD64 off = 0;
    /* Without ncaa14.pdb only this program's exports have names, and the nearest one is the wrong name. */
    if (SymFromAddr(GetCurrentProcess(), (DWORD64)address, &off, sym) && !(m == GetModuleHandleA(NULL) && (sym->Flags & SYMFLAG_EXPORT)))
        put(f, "  %s+0x%llX", sym->Name, (unsigned long long)off);
    put(f, "\r\n");
}

static void put_stack(HANDLE f, CONTEXT ctx)   /* a copy: the walk changes it */
{
    STACKFRAME64 s = {};
    s.AddrPC.Offset = ctx.Rip; s.AddrFrame.Offset = ctx.Rbp; s.AddrStack.Offset = ctx.Rsp;
    s.AddrPC.Mode = s.AddrFrame.Mode = s.AddrStack.Mode = AddrModeFlat;
    for (int i = 0; i < 48; i++) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, GetCurrentProcess(), GetCurrentThread(), &s, &ctx, NULL,
                         SymFunctionTableAccess64, SymGetModuleBase64, NULL) || !s.AddrPC.Offset) break;
        char label[16]; _snprintf_s(label, sizeof label, _TRUNCATE, "  #%-2d ", i);
        put_address(f, label, (void*)s.AddrPC.Offset);
    }
}

static void write_dump(HANDLE f, const char* base, EXCEPTION_POINTERS* ep)
{
    char path[MAX_PATH]; _snprintf_s(path, sizeof path, _TRUNCATE, "%s.dmp", base);
    HANDLE d = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (d == INVALID_HANDLE_VALUE) { put(f, "no dump: error %lu\r\n", GetLastError()); return; }
    MINIDUMP_EXCEPTION_INFORMATION info = { GetCurrentThreadId(), ep, FALSE };
    const MINIDUMP_TYPE type = (MINIDUMP_TYPE)(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
    BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), d, type, ep ? &info : NULL, NULL, NULL);
    DWORD err = GetLastError();
    CloseHandle(d);
    const char* file = strrchr(path, '\\');      /* the folder may hold the user's name, and people send this text */
    put(f, ok ? "dump: %s\r\n" : "dump failed: %s (error 0x%lX)\r\n", file ? file + 1 : path, err);
}

/* ---- the jobs of the game's SPU workers (v1.02) ----
 * EA's job manager has 32 records of 16 words in front of its queue: 0 the last run that finished, 2 the last run started,
 * 6 the program, 7 its kind (0: a function of the game's, 1 and 3: a program for a worker), 8 the record it waits for (the
 * queue itself: none), 9 taken, 12.. what it works on. */
static const uint32_t JOB_MANAGER = 0x01C8C85C, JOB_RECORDS = 32, JOB_RECORD = 0x80, JOB_KERNEL_LS = 0x3F000, JOB_CODE_LS = 0x80, JOB_SEND_LS = 0x3FCC0, JOB_SEND_END_LS = 0x3FD08;
static const uint32_t PROGRAMS = 0x01943C80, PROGRAMS_END = 0x01BA0000;      /* where they are, each on 128 bytes */

static const uint8_t* guest(uint32_t a, uint32_t size)      /* NULL when it cannot be read */
{
    MEMORY_BASIC_INFORMATION m;
    if (!vm_base || !a || !VirtualQuery(vm_base + a, &m, sizeof m) || m.State != MEM_COMMIT || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return NULL;
    return vm_base + a + size <= (uint8_t*)m.BaseAddress + m.RegionSize ? vm_base + a : NULL;
}
static uint32_t word(const uint8_t* p, int i) { uint32_t v; memcpy(&v, p + i * 4, 4); return _byteswap_ulong(v); }

/* A program's size is at 0x14. Its file name, "...ShaderPatchSPU.elf", follows it: the folders in build/gen/spu_all took
 * the name in front of a program instead, so theirs are one off. */
static const char* job_name(uint32_t program, uint32_t kind, char room[64])
{
    const uint8_t* p = guest(program, 32);
    if (p && !kind) { _snprintf_s(room, 64, _TRUNCATE, "game function %08X", word(p, 0)); return room; }
    const uint32_t end = program + (p ? word(p, 5) : 0);
    if (const uint8_t* t = p && end - program < 0x40000 ? guest(end, 0x140) : NULL)
        for (int i = 1; i < 0x13B; i++) if (!memcmp(t + i, ".elf", 5)) {
            int a = i; while (a > 0 && i - a < 40 && (isalnum(t[a - 1]) || t[a - 1] == '_' || t[a - 1] == '-')) a--;
            _snprintf_s(room, 64, _TRUNCATE, "%.*s", i - a, (const char*)t + a); return room;
        }
    _snprintf_s(room, 64, _TRUNCATE, "program %08X", program);
    return room;
}

static void put_worker(void* user, uint32_t spu_id, uint32_t pc, const uint8_t* ls)
{
    if (pc >= JOB_SEND_LS && pc < JOB_SEND_END_LS) { put((HANDLE)user, "  worker %X: telling the game that a job is done, at %05X\r\n", spu_id, pc); return; }
    if (pc >= JOB_KERNEL_LS) { put((HANDLE)user, "  worker %X: between jobs, at %05X\r\n", spu_id, pc); return; }
    char room[64]; const char* name = "an unknown program";
    const uint8_t* all = guest(PROGRAMS, PROGRAMS_END - PROGRAMS);
    for (uint32_t a = 0; all && a < PROGRAMS_END - PROGRAMS; a += 0x80)
        if (!memcmp(all + a, ls + JOB_CODE_LS, 16)) { name = job_name(PROGRAMS + a, 1, room); break; }
    put((HANDLE)user, "  worker %X: in %s, at %05X\r\n", spu_id, name, pc);
}

static void put_jobs(HANDLE f)
{
    const uint8_t* m = guest(JOB_MANAGER, 4); m = m ? guest(word(m, 0), 4) : NULL;
    const uint32_t queue = m ? word(m, 0) : 0, first = queue - JOB_RECORDS * JOB_RECORD;
    if (!queue || !guest(first, JOB_RECORDS * JOB_RECORD)) return;
    char a[64], b[64]; unsigned open = 0;
    put(f, "\r\nJobs that have not finished:\r\n");
    for (uint32_t i = 0; i < JOB_RECORDS; i++) {
        const uint8_t* r = guest(first + i * JOB_RECORD, 64);
        if (word(r, 0) == word(r, 2)) continue;
        const uint8_t* on = word(r, 8) != queue ? guest(word(r, 8), 64) : NULL;
        put(f, "  %s, run %u, %s", job_name(word(r, 6), word(r, 7), a), word(r, 2), word(r, 9) ? "taken by a worker" : on ? "waits for" : "waits for a worker");
        if (on && !word(r, 9)) put(f, " %s (%08X)", job_name(word(on, 6), word(on, 7), b), word(r, 8));
        put(f, ". Record %08X, works on %08X %08X %08X %08X\r\n", first + i * JOB_RECORD, word(r, 12), word(r, 13), word(r, 14), word(r, 15));
        open++;
    }
    if (!open) put(f, "  none\r\n");
    LARGE_INTEGER now, freq; QueryPerformanceCounter(&now); QueryPerformanceFrequency(&freq);
    for (int q = 0; q < 16; q++) {
        uint32_t job[4], found[4]; long long t, before = MAXLONGLONG;
        for (int n = 0; n < 8; n++) {      /* the newest first */
            long long best = 0;
            for (int i = 0; i < 32; i++) if (ncaa_spu_recent(q, i, job, &t) && t < before && t > best) { best = t; memcpy(found, job, sizeof found); }
            if (!best) break;
            if (!n) put(f, "\r\nJobs that finished last, %s:\r\n", found[0] >= first && found[0] < queue ? "the game's" : "another queue's");
            put(f, "  %.3f s ago: %s, run %u, record %08X\r\n", (double)(now.QuadPart - best) / (double)freq.QuadPart, job_name(found[1], found[2], a), found[3], found[0]);
            before = best;
        }
    }
    put(f, "\r\nWorkers:\r\n");
    spu_visit_contexts(put_worker, f);
    if (g_spu_unheard_events) put(f, "  %u wake-ups went to no one. The last was from worker %X on port %u, which was never connected\r\n",
                                  g_spu_unheard_events, g_spu_unheard_thread, g_spu_unheard_port);
}

/* The toolkit's state dumps print to stderr. Point stderr at the report while they run. */
static void put_guest_state(HANDLE f)
{
    char run[2048]; ncaa_describe_run(run, sizeof run);
    put(f, "\r\n"); DWORD wrote; WriteFile(f, run, (DWORD)strlen(run), &wrote, NULL);
    put_jobs(f);
    put(f, "\r\nGuest threads inside a system call:\r\n");
    for (unsigned t = 0; t < 64u; t++)
        if (const char* name = g_hle_inflight[t]) put(f, "  thread %-3u %s\r\n", t, name);
    put(f, "\r\n");
    HANDLE copy;
    if (!DuplicateHandle(GetCurrentProcess(), f, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS)) return;
    int fd = _open_osfhandle((intptr_t)copy, _O_APPEND | _O_TEXT);
    if (fd < 0) { CloseHandle(copy); return; }
    fflush(stderr);
    int old = _dup(2);
    if (old >= 0) {
        _dup2(fd, 2);
        ppu_report_guest_lrs();
        ncaa_dump_sync_objects();
        ncaa_dump_watch_words();
        spu_report_contexts();
        fflush(stderr);
        _dup2(old, 2);
        _close(old);
    }
    _close(fd);
}

static LONG WINAPI on_crash(EXCEPTION_POINTERS* ep)
{
    if (InterlockedExchange(&s_crashed, 1)) return EXCEPTION_EXECUTE_HANDLER;
    char base[MAX_PATH];
    HANDLE f = open_report("crash", base);
    if (f == INVALID_HANDLE_VALUE) return EXCEPTION_EXECUTE_HANDLER;
    const EXCEPTION_RECORD* er = ep->ExceptionRecord;
    put(f, "code 0x%08lX, host thread %lu\r\n", er->ExceptionCode, GetCurrentThreadId());
    if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2)
        put(f, "%s address 0x%llX\r\n", er->ExceptionInformation[0] == 1 ? "writing" : er->ExceptionInformation[0] ? "executing" : "reading",
            (unsigned long long)er->ExceptionInformation[1]);
    write_dump(f, base, ep);
    SymInitialize(GetCurrentProcess(), NULL, TRUE);
    put_address(f, "at ", er->ExceptionAddress);
    put_stack(f, *ep->ContextRecord);
    put_guest_state(f);
    CloseHandle(f);
    return EXCEPTION_EXECUTE_HANDLER;
}

static void on_abort(int)
{
    CONTEXT ctx; RtlCaptureContext(&ctx);
    EXCEPTION_RECORD er = {}; er.ExceptionCode = 0xE0000001; er.ExceptionAddress = (void*)ctx.Rip;   /* ours: abort() */
    EXCEPTION_POINTERS ep = { &er, &ctx };
    on_crash(&ep);
    _exit(3);
}

static void on_device_lost(const char* where, long reason)
{
    char base[MAX_PATH];
    HANDLE f = open_report("graphics-lost", base);
    if (f == INVALID_HANDLE_VALUE) return;
    put(f, "the graphics device was lost in %s, reason 0x%08lX\r\n", where, reason);
    write_dump(f, base, NULL);
    put_guest_state(f);
    CloseHandle(f);
}

/* The game's own memory has no room (memory.cpp). It cannot go on without, so this ends it, and the player learns why. */
extern "C" void ncaa_report_no_memory(unsigned bytes, unsigned seconds)
{
    if (InterlockedExchange(&s_crashed, 1)) Sleep(INFINITE);
    char base[MAX_PATH], text[1400], after[48] = "";
    if (seconds) _snprintf_s(after, sizeof after, _TRUNCATE, ", not even after %u seconds,", seconds);
    _snprintf_s(text, sizeof text, _TRUNCATE, "The game has no room in its memory for %.1f MB%s and cannot go on.\n\n"
        "Mods with very large files can cause this. Mods that are on: %s.", bytes / 1048576.0, after, ncaa_mods_names());
    fprintf(stderr, "ERROR: %s\n", text); fflush(stderr);
    HANDLE f = open_report("no-memory", base);
    if (f != INVALID_HANDLE_VALUE) { put(f, "%s\r\n", text); write_dump(f, base, NULL); put_guest_state(f); CloseHandle(f); }
    if (!GetEnvironmentVariableA("NCAA_NO_DIALOG", NULL, 0)) MessageBoxA(NULL, text, "NCAA Football 14", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    _exit(3);
}

/* NCAA_HANG_MEM=1: the game's memory beside a freeze report, for our own tests only: it holds game data. */
static void write_guest_memory(const char* base)
{
    char path[MAX_PATH]; _snprintf_s(path, sizeof path, _TRUNCATE, "%s.mem", base);
    FILE* f = fopen(path, "wb"); if (!f) return;
    for (uint64_t a = 0; a < 0x20000000ull; ) {      /* main memory; each part: address, size, bytes */
        MEMORY_BASIC_INFORMATION m;
        if (!VirtualQuery(vm_base + a, &m, sizeof m)) break;
        const uint64_t left = m.RegionSize - (uint64_t)(vm_base + a - (uint8_t*)m.BaseAddress);
        const uint32_t part[2] = { (uint32_t)a, (uint32_t)(left < 0x20000000ull - a ? left : 0x20000000ull - a) };
        if (m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) { fwrite(part, 1, 8, f); fwrite(vm_base + a, 1, part[1], f); }
        a += left;
    }
    fclose(f);
}

extern "C" std::atomic<uint64_t> ps3_fs_reads, ps3_fs_us;      /* ppu_fs.cpp */
extern "C" volatile long long g_gcm_finish_count, g_gcm_finish_us, g_gcm_finish_wake_us;      /* cellGcmSys.c */

extern "C" uint32_t ppu_prof_resolve_host(void* ra);      /* ppu_loader.cpp */

/* For NCAA_STALL_MS: which threads had the processor since the last call, their priority, and where each is now. */
extern "C" void cellGcm_stall_note(void);       /* cellGcmSys.c: where the renderer's walker stands */
static void list_busy_threads()
{
    static struct { DWORD id; ULONGLONG used; } old[512]; static int n_old; static ULONGLONG t_old;
    struct { DWORD id; ULONGLONG used; } now[512]; int n = 0;
    const ULONGLONG t = GetTickCount64(); const double span = (double)(t - t_old) * 1e4;
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); if (h == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 e = { sizeof e };
    for (BOOL ok = Thread32First(h, &e); ok && n < 512; ok = Thread32Next(h, &e)) {
        if (e.th32OwnerProcessID != GetCurrentProcessId() || e.th32ThreadID == GetCurrentThreadId()) continue;
        HANDLE th = OpenThread(THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, e.th32ThreadID); if (!th) continue;
        FILETIME a, b, k, u;
        if (GetThreadTimes(th, &a, &b, &k, &u)) {
            const ULONGLONG used = (((ULONGLONG)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((ULONGLONG)u.dwHighDateTime << 32) | u.dwLowDateTime);
            ULONGLONG was = used; for (int i = 0; i < n_old; i++) if (old[i].id == e.th32ThreadID) was = old[i].used;
            now[n].id = e.th32ThreadID; now[n++].used = used;
            const double share = t_old ? (double)(used - was) / span * 100 : 0;
            PWSTR w = NULL; char name[64] = "?"; GetThreadDescription(th, &w);
            if (w) { if (*w) WideCharToMultiByte(CP_UTF8, 0, w, -1, name, sizeof name, NULL, NULL); LocalFree(w); }
            /* The threads a frame passes through are listed with their stack even when they sleep: a stop in which nothing
             * is busy is a wait, and the question is whose. */
            const bool key = !strcmp(name, "graphics") || !strncmp(name, "RSX", 3) || !strcmp(name, "ppu LoopRender") || !strcmp(name, "ppu main");
            if (share >= 3 || key) {
                CONTEXT c = {}; c.ContextFlags = CONTEXT_FULL; HMODULE m = NULL; char file[MAX_PATH] = "";
                DWORD64 stack[40]; int depth = 0;
                if (SuspendThread(th) != (DWORD)-1) {      /* no heap use while it stands still */
                    if (GetThreadContext(th, &c)) {
                        CONTEXT w2 = c;
                        while (depth < 40 && w2.Rip) {
                            stack[depth++] = w2.Rip;
                            DWORD64 base, frame; PVOID data; PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(w2.Rip, &base, NULL);
                            if (rf) RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, w2.Rip, rf, &w2, &data, &frame, NULL);
                            else { w2.Rip = *(DWORD64*)w2.Rsp; w2.Rsp += 8; }
                        }
                    }
                    ResumeThread(th);
                }
                if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)c.Rip, &m)) GetModuleFileNameA(m, file, sizeof file);
                const char* s = strrchr(file, '\\');
                fprintf(stderr, "[stall]   busy %3.0f%% prio %d \"%s\" at %s+0x%llX\n", share, GetThreadPriority(th), name, s ? s + 1 : "?", (unsigned long long)(c.Rip - (DWORD64)m));
                if ((share >= 60 && !strncmp(name, "ppu", 3)) || key) {
                    fprintf(stderr, "[stall]     in");
                    for (int i = 0; i < depth; i++) {
                        HMODULE sm = NULL; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)stack[i], &sm);
                        if (sm && sm == GetModuleHandleA("game.dll")) fprintf(stderr, " %08X", ppu_prof_resolve_host((void*)stack[i]));
                        else if (sm == GetModuleHandleA(NULL)) fprintf(stderr, " +%llX", (unsigned long long)(stack[i] - (DWORD64)sm));
                        else if (sm && key) { char mf[MAX_PATH] = ""; GetModuleFileNameA(sm, mf, sizeof mf); const char* ms = strrchr(mf, '\\'); fprintf(stderr, " %s+%llX", ms ? ms + 1 : "?", (unsigned long long)(stack[i] - (DWORD64)sm)); }
                        else fprintf(stderr, " ?");
                    }
                    fprintf(stderr, "\n");
                }
            }
        }
        CloseHandle(th);
    }
    CloseHandle(h);
    memcpy(old, now, sizeof old); n_old = n; t_old = t;
}

static std::atomic<ULONGLONG> s_last_frame{0};      /* when the newest frame came; 0 while freezes are not watched */
static std::atomic<bool> s_frozen{false};           /* this freeze has its report */

/* False if this freeze has its report already, or none could be written. */
static bool report_freeze(char base[MAX_PATH], const char* why)
{
    const ULONGLONG ms = GetTickCount64() - s_last_frame;
    if (s_frozen.exchange(true)) return false;
    HANDLE f = open_report("freeze", base);
    if (f == INVALID_HANDLE_VALUE) return false;
    put(f, "no new frame for %llu s%s\r\n", ms / 1000, why);
    write_dump(f, base, NULL);
    put_guest_state(f);
    CloseHandle(f);
    const char* me = getenv("NCAA_HANG_MEM");
    if (me && me[0] == '1') write_guest_memory(base);
    fprintf(stderr, "[report] no new frame for %llu s: %s.txt\n", ms / 1000, base);
    return true;
}

/* main.cpp: the player closed the window. Most do that long before NCAA_HANG_SECS. */
extern "C" bool ncaa_report_closing(void)
{
    char base[MAX_PATH];
    if (!s_last_frame || !cellGcm_flip_request_count() || GetTickCount64() - s_last_frame < 5000) return false;
    report_freeze(base, ", then the window was closed");
    return true;
}

static DWORD WINAPI watch_frames(LPVOID p)
{
    const ULONGLONG limit = (ULONGLONG)(uintptr_t)p * 1000;
    unsigned last = 0; ULONGLONG since = GetTickCount64(); bool reported = false;
    char base[MAX_PATH] = "";
    s_last_frame = since;
    /* NCAA_STALL_MS=<n>: while no frame has come for n ms, print where the game's threads are, every 250 ms. */
    const char* se = getenv("NCAA_STALL_MS");
    const ULONGLONG stall = se && *se ? strtoul(se, NULL, 10) : 0; ULONGLONG shown = 0; uint64_t reads = 0, read_us = 0; long long fin[3] = {};
    for (;;) {
        Sleep(stall ? 100 : 1000);
        const unsigned now = cellGcm_flip_request_count();
        const ULONGLONG t = GetTickCount64();
        if (stall && last && now == last && t - since >= stall && t - since < 15000 && t - shown >= 250) {
            shown = t;
            LARGE_INTEGER c, q; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&q);
            fprintf(stderr, "[stall] flip %u, %llu ms without a frame, t=%.3f, in it %llu file reads took %.0f ms, %lld waits for the graphics chip %.0f ms (%.0f until it woke)\n", now, t - since, (double)c.QuadPart / (double)q.QuadPart,
                    (unsigned long long)(ps3_fs_reads - reads), (double)(ps3_fs_us - read_us) / 1000,
                    g_gcm_finish_count - fin[0], (g_gcm_finish_us - fin[1]) / 1000.0, (g_gcm_finish_wake_us - fin[2]) / 1000.0);
            for (unsigned g = 0; g < 64u; g++) if (const char* name = g_hle_inflight[g]) fprintf(stderr, "[stall]   thread %u in %s\n", g, name);
            list_busy_threads();
            ppu_report_guest_lrs();
            ncaa_dump_sync_objects();
            ncaa_dump_watch_words();
            cellGcm_stall_note();
            spu_report_contexts();
        }
        if (!last && edat_progress() >= 0) since = t;     /* the first start of a folder: a large file is being decrypted */
        if (ps3_ui_open) since = t;                       /* a question is on screen, and the game waits for the player (dialogs.cpp) */
        if (now != last) {
            if (reported) {
                char path[MAX_PATH]; _snprintf_s(path, sizeof path, _TRUNCATE, "%s.txt", base);
                HANDLE f = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
                if (f != INVALID_HANDLE_VALUE) { put(f, "\r\nframes came back after %llu s\r\n", (t - since) / 1000); CloseHandle(f); }
            }
            last = now; since = t; s_last_frame = t; s_frozen = reported = false; reads = ps3_fs_reads; read_us = ps3_fs_us;
            fin[0] = g_gcm_finish_count; fin[1] = g_gcm_finish_us; fin[2] = g_gcm_finish_wake_us;
        } else if (limit && !s_frozen && t - since >= (last ? limit : limit * 4)) reported = report_freeze(base, last ? "" : ", the first one never came");
    }
}

extern "C" void ncaa_report_start(void)
{
    s_start = GetTickCount64();
    char run[2048]; ncaa_describe_run(run, sizeof run);
    const char* dir = getenv("NCAA_REPORT_DIR");
    GetFullPathNameA(dir && *dir ? dir : "run\\reports", sizeof s_dir, s_dir, NULL);
    for (char* p = s_dir + 3; *p; p++)          /* make each parent; past the drive */
        if (*p == '\\' || *p == '/') { char c = *p; *p = 0; CreateDirectoryA(s_dir, NULL); *p = c; }
    CreateDirectoryA(s_dir, NULL);
    /* The toolkit's stdio setup runs later, flushes the streams on a crash and then calls these. */
    SetUnhandledExceptionFilter(on_crash);
    signal(SIGABRT, on_abort);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    g_rsx_device_lost_hook = on_device_lost;
    const char* e = getenv("NCAA_HANG_SECS");
    const unsigned secs = e && *e ? (unsigned)strtoul(e, NULL, 10) : 30;
    if (secs) CloseHandle(CreateThread(NULL, 0, watch_frames, (LPVOID)(uintptr_t)secs, 0, NULL));

    /* NCAA_REPORT_TEST=crash|abort|freeze|graphics-lost: try the reports out, 5 s after the first frame. */
    if (const char* test = getenv("NCAA_REPORT_TEST"))
        CloseHandle(CreateThread(NULL, 0, [](LPVOID a) -> DWORD {
            while (!cellGcm_flip_request_count()) Sleep(100);
            Sleep(5000);
            const char* k = (const char*)a;
            if (!strcmp(k, "crash")) *(volatile int*)8 = 1;
#ifdef NCAA_GAME_DLL_HOST
            if (!strcmp(k, "game-crash")) function_table[1000].func(NULL);   /* inside game.dll, without a context */
#endif
            if (!strcmp(k, "abort")) abort();
            if (!strcmp(k, "graphics-lost")) on_device_lost("a test", 0);
            if (!strcmp(k, "freeze")) g_ncaa_test_freeze = 1;   /* frame_clock stops, so the game waits for it */
            return 0;
        }, (LPVOID)test, 0, NULL));
}
#else
extern "C" { volatile long g_ncaa_test_freeze = 0; }
extern "C" void ncaa_report_start(void) {}
extern "C" bool ncaa_report_closing(void) { return false; }
extern "C" void ncaa_report_no_memory(unsigned, unsigned) { abort(); }
#endif
