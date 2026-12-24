/* Reports for a crash, a freeze and a lost graphics device.
 *
 * Each writes run/reports/<kind>-<date>-<time>.txt and a .dmp beside it (every thread's stack; open it in
 * Visual Studio or WinDbg with ncaa14.pdb). NCAA_REPORT_DIR moves the folder. The files stay on this PC. A dump
 * holds pieces of the game's memory, so do not post one publicly.
 *
 * Freeze: no new frame for NCAA_HANG_SECS seconds (30; 0 turns it off) after the first one. The game is left
 * running: it is one report per freeze, and a line is added if the frames come back.
 */
#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#include <crtdbg.h>
#include <fcntl.h>
#include <io.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#pragma comment(lib, "dbghelp.lib")

extern "C" unsigned cellGcm_flip_request_count(void);   /* libs/video/cellGcmSys.c */
extern "C" const char* g_hle_inflight[];                /* ppu_hle.cpp, 64 entries */
extern "C" void ppu_report_guest_lrs(void);             /* ppu_loader.cpp */
extern "C" void ncaa_dump_sync_objects(void);           /* ncaa_debug.c */
extern "C" void ncaa_dump_watch_words(void);            /* ncaa_debug.c */
extern "C" void ncaa_perf_note(const char* what);        /* perf_log.cpp */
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

/* The toolkit's state dumps print to stderr. Point stderr at the report while they run. */
static void put_guest_state(HANDLE f)
{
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

static DWORD WINAPI watch_frames(LPVOID p)
{
    const ULONGLONG limit = (ULONGLONG)(uintptr_t)p * 1000;
    unsigned last = 0; ULONGLONG since = GetTickCount64(); bool reported = false;
    char base[MAX_PATH] = "";
    for (;;) {
        Sleep(1000);
        const unsigned now = cellGcm_flip_request_count();
        const ULONGLONG t = GetTickCount64();
        if (now != last) {
            if (reported) {
                char path[MAX_PATH]; _snprintf_s(path, sizeof path, _TRUNCATE, "%s.txt", base);
                HANDLE f = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
                if (f != INVALID_HANDLE_VALUE) { put(f, "\r\nframes came back after %llu s\r\n", (t - since) / 1000); CloseHandle(f); }
            }
            last = now; since = t; reported = false;
        } else if (last && !reported && t - since >= limit) {
            reported = true;
            HANDLE f = open_report("freeze", base);
            if (f == INVALID_HANDLE_VALUE) continue;
            put(f, "no new frame for %llu s\r\n", (t - since) / 1000);
            write_dump(f, base, NULL);
            put_guest_state(f);
            CloseHandle(f);
            fprintf(stderr, "[report] no new frame for %llu s: %s.txt\n", (t - since) / 1000, base);
        }
    }
}

extern "C" void ncaa_report_start(void)
{
    s_start = GetTickCount64();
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
#endif
