/* gcc -std=gnu17 -I ../../../include -I ../../../runtime -ffunction-sections test_host_end.c ../cellSysutil.c -Wl,--gc-sections -o test_host_end
 *
 * ps3_host_end (cellSysutil.c) on Windows: the handlers run, the files are flushed, and the process ends with its code. That also
 * holds when a handler never comes back, or when a DLL's clean-up would not. Both kept the program in memory with exit(). */
#include "../cellSysutil.h"
#include "ps3emu/guest_call.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
uint8_t* vm_base;
uint32_t ppu_vm_size;
void np_psnr_pump(void) {}
void cellMsgDialog_tick(void) {}
void ps3_np_eula_tick(void) {}
int ps3_savedata_busy(void) { return 0; }
void ps3_search_tick(void) {}
void vm_write8(uint64_t a, uint8_t v) { (void)a; (void)v; }
void vm_write32(uint64_t a, uint32_t v) { (void)a; (void)v; }
const char* cellGame_get_title_id(void) { return ""; }

static void said(void) { printf("handler"); }
static void stuck(void) { Sleep(INFINITE); }
/* What a thread of a driver does when ExitProcess stops it: it holds something that the clean-up after it wants. */
static int s_hang;                     /* not in the test itself, only in what it starts */
static void NTAPI cleanup(PVOID a, DWORD why, PVOID b) { (void)a; (void)b; if (s_hang && why == DLL_PROCESS_DETACH) Sleep(INFINITE); }
__attribute__((section(".CRT$XLY"), used)) static PIMAGE_TLS_CALLBACK s_cleanup = cleanup;

/* Starts this program again with a word. Milliseconds until it ended, or -1 after `most`. */
static long run(const char* word, DWORD most, DWORD* code, char* text, DWORD size)
{
    char self[MAX_PATH], line[MAX_PATH + 32], out[MAX_PATH];
    GetModuleFileNameA(NULL, self, sizeof self);
    snprintf(line, sizeof line, "\"%s\" %s", self, word); snprintf(out, sizeof out, "%s.%s.txt", self, word);
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE f = CreateFileA(out, GENERIC_READ | GENERIC_WRITE, 0, &sa, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    STARTUPINFOA si = { sizeof si }; PROCESS_INFORMATION pi;
    si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = f; si.hStdError = f;
    const ULONGLONG from = GetTickCount64();
    if (!CreateProcessA(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) return -2;
    const int ended = WaitForSingleObject(pi.hProcess, most) == WAIT_OBJECT_0;
    const long ms = (long)(GetTickCount64() - from);
    if (!ended) { TerminateProcess(pi.hProcess, 99); WaitForSingleObject(pi.hProcess, 5000); }
    GetExitCodeProcess(pi.hProcess, code);
    DWORD n = 0; SetFilePointer(f, 0, NULL, FILE_BEGIN); ReadFile(f, text, size - 1, &n, NULL); text[n] = 0;
    CloseHandle(f); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return ended ? ms : -1;
}

int main(int argc, char** argv)
{
    if (argc > 1) {
        s_hang = 1;
        atexit(said);
        if (!strcmp(argv[1], "handler")) atexit(stuck);
        ps3_host_end(75);
    }
    int bad = 0; DWORD code; char text[64]; long ms;
#define CHECK(name, x) do { const int ok = (x); printf("[%s] %s: %ld ms, code %lu, \"%s\"\n", ok ? "PASS" : "FAIL", name, ms, code, text); bad += !ok; } while (0)
    ms = run("clean", 6000, &code, text, sizeof text);
    CHECK("the clean-up of a DLL hangs", ms >= 0 && ms < 1500 && code == 75 && !strcmp(text, "handler"));
    ms = run("handler", 6000, &code, text, sizeof text);
    CHECK("a handler hangs", ms >= 1900 && ms < 4000 && code == 75);
    SetEnvironmentVariableA("PS3_QUIT_PLAIN", "1");
    ms = run("clean", 3000, &code, text, sizeof text);
    CHECK("the plain exit() stays for ever (so this test shows something)", ms == -1);
    return bad;
}
