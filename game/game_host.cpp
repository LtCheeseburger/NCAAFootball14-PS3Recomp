/* The program's side of game.dll (game/dll/game_dll.h, docs/setup-program.md).
 *
 * Compiled only when the recompiled game is a library of its own: this program
 * then holds nothing but code written for the project, and the library is made
 * on each player's computer from their own copy of the game. */
#define NOMINMAX
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <intrin.h>

#include "dll/game_dll.h"

struct ppu_context;
struct spu_context;
extern "C" {
extern uint8_t* vm_base;
extern uint32_t ppu_vm_size, ppu_hle_inject_base;
extern int vm_inline_ok, vm_inline_st_ok, g_vec_watch;
extern volatile int g_spu_direct;
extern const unsigned char* g_spu_coh_bits;
extern "C" volatile uint64_t* g_resv_ver;   /* ppu_loader.cpp (patch 0094) */
extern __declspec(thread) void (*g_trampoline_fn)(void*);
extern __declspec(thread) void (*g_spu_trampoline_fn)(spu_context*);
extern unsigned long _tls_index;
void spu_direct_init(void);                     /* spu_drain.c */
unsigned* spu_ls_watch_list(int* out_n);        /* spu_channels.c */
int spu_float_native(int on);                   /* spu_channels.c */
void spu_coh_reserve(spu_context*, uint32_t ea);/* spu_coherency.c */

/* The toolkit finds guest functions through these two names. In a single
 * program the generated files define them; here they are filled from the library. */
struct ncaa_func_entry { uint64_t addr; void (*func)(ppu_context*); const char* name; };
enum { NCAA_FUNC_MAX = 160000 };                /* v1.02 has 104,706 */
ncaa_func_entry function_table[NCAA_FUNC_MAX + 1];
uint64_t        function_table_count = 0;
}

typedef const ncaa_func_entry* (*game_start_fn)(const ncaa_game_host*, uint64_t*);

static void fail(const char* text)
{
    fprintf(stderr, "ERROR: %s\n", text);
    fflush(stderr);
    if (!GetEnvironmentVariableA("NCAA_NO_DIALOG", NULL, 0))
        MessageBoxA(NULL, text, "NCAA Football 14", MB_OK | MB_ICONERROR);
}

/* AVX2 and FMA in the processor, and the AVX registers saved by Windows. */
static bool cpu_has_avx2_fma(void)
{
    int r[4];
    __cpuid(r, 0);
    if (r[0] < 7) return false;
    __cpuid(r, 1);
    const int need = 1 << 12 | 1 << 27 | 1 << 28;           /* FMA, OSXSAVE, AVX */
    if ((r[2] & need) != need || !IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)) return false;
    __cpuidex(r, 7, 0);
    return (r[1] & 1 << 5) != 0;
}

/* Windows reads a program file in pieces of a few pages, each when its code first runs. game.dll has more than 400 MB, and
 * a scene that is new runs hundreds of new pieces: from a hard disk the first stadium of a day stood still for 3 to 7 s
 * (docs/loading-pauses.md). So the whole file is asked for in large pieces, from a thread of its own. The graphics
 * thread starts it when the window is up. Started with the library it kept the window away for 10 s instead of 3, and
 * started with the first picture it made the opening stand still for 2 to 5 s.
 * NCAA_DLL_AHEAD=<n> sets the size of a piece in MB (4); 0 leaves it to Windows. */
static HMODULE s_dll;
static size_t s_piece = 4;

static DWORD WINAPI read_ahead(LPVOID dll)
{
    char* base = (char*)dll;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    const size_t size = nt->OptionalHeader.SizeOfImage, piece = s_piece << 20;
    MEMORYSTATUSEX m = { sizeof m };
    if (!GlobalMemoryStatusEx(&m) || m.ullAvailPhys < size + (2ull << 30)) {    /* the game itself needs about 2 GB */
        fprintf(stderr, "[game] game.dll not read ahead: %llu MB of memory free\n", m.ullAvailPhys >> 20);
        return 0;
    }
    const ULONGLONG t = GetTickCount64();
    for (size_t at = 0; at < size; at += piece) {
        WIN32_MEMORY_RANGE_ENTRY r = { base + at, size - at < piece ? size - at : piece };
        if (!PrefetchVirtualMemory(GetCurrentProcess(), 1, &r, 0)) {
            fprintf(stderr, "[game] game.dll not read ahead: Windows error %lu at %zu MB\n", GetLastError(), at >> 20);
            return 0;
        }
    }
    fprintf(stderr, "[game] game.dll read ahead: %zu MB in %.1f s\n", size >> 20, (GetTickCount64() - t) / 1000.0);
    return 0;
}

extern "C" void ncaa_game_read_ahead(void)
{
    const char* e = getenv("NCAA_DLL_AHEAD");
    if (e && *e) s_piece = strtoul(e, NULL, 10);
    if (s_dll && s_piece)
        if (HANDLE th = CreateThread(NULL, 0, read_ahead, s_dll, 0, NULL)) CloseHandle(th);
}

extern "C" int ncaa_game_load(void)
{
    /* The library reaches the two per-thread slots through entry 0 of the
     * thread-local array, which is this program's. */
    if (_tls_index != 0) {
        fail("The program's thread-local block is not the first one. Please report this.");
        return 0;
    }
    wchar_t path[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH * 2 - 16);
    wchar_t* slash = n ? wcsrchr(path, L'\\') : NULL;
    if (!slash) { fail("Cannot find the program's own folder."); return 0; }
    wcscpy_s(slash + 1, 16, L"game.dll");
    HMODULE dll = LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
    if (!dll) {
        char msg[256];
        snprintf(msg, sizeof msg, "game.dll is missing or was made for another version (Windows error %lu).\n\n"
                 "Run the setup program: it makes game.dll from your own copy of the game.", GetLastError());
        fail(msg);
        return 0;
    }
    s_dll = dll;
    game_start_fn start = (game_start_fn)(void*)GetProcAddress(dll, "game_start");

    /* tools/build_game_dll.py compiles for the processor it runs on. */
    const int* native = (const int*)(void*)GetProcAddress(dll, "ncaa_game_native");
    if (native && *native) {
        if (!cpu_has_avx2_fma()) {
            fail("game.dll was made on a computer with a newer processor.\n\nRun the setup program again on this one.");
            return 0;
        }
        if (!spu_float_native(1)) { fail("This program cannot run a game.dll made for AVX2."); return 0; }
    }

    spu_direct_init();
    int watch = 0; spu_ls_watch_list(&watch);
    spu_coh_reserve(NULL, 0);   /* creates the bitmap's pointer now; line 0 is the null page */

    char* tls = ((char**)__readgsqword(0x58))[0];
    ncaa_game_host h;
    memset(&h, 0, sizeof h);
    h.size = sizeof h; h.abi = NCAA_GAME_ABI;
    h.vm_base         = vm_base;
    h.spu_coh_bits    = g_spu_coh_bits;
    h.vm_size         = ppu_vm_size;
    h.hle_inject_base = ppu_hle_inject_base;
    h.inline_ok       = vm_inline_ok;
    h.inline_st_ok    = vm_inline_st_ok;
    h.vec_watch       = g_vec_watch;
    h.spu_ls_watch_n  = watch;
    h.spu_direct      = g_spu_direct;
    h.ppu_tramp_off   = (uint32_t)((char*)&g_trampoline_fn - tls);
    h.spu_tramp_off   = (uint32_t)((char*)&g_spu_trampoline_fn - tls);
    h.resv_ver        = g_resv_ver;

    uint64_t count = 0;
    const ncaa_func_entry* table = start ? start(&h, &count) : NULL;
    if (!table || !count || count > NCAA_FUNC_MAX) {
        fail("game.dll was made for another version of this program.\n\nRun the setup program again.");
        return 0;
    }
    memcpy(function_table, table, (size_t)count * sizeof *table);
    function_table_count = count;
    fprintf(stderr, "[game] game.dll: %llu PPU functions, compiled for %s\n", (unsigned long long)count,
            native && *native ? "AVX2 and FMA" : "SSE4.1");
    return 1;
}
