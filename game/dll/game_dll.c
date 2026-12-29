/* game.dll: what the library needs beside the generated files. See game_dll.h.
 *
 * It is linked without a C runtime. The C functions come from ucrtbase.dll,
 * which is part of Windows 10 and 11, and the program does all the starting. */
#include "game_dll.h"

int _fltused = 0x9875;   /* the linker asks for it in any image that uses floating point */

/* The copies that lifted code reads. Set once, before any guest code runs. */
uint8_t* vm_base;
const unsigned char* g_spu_coh_bits;
uint32_t ppu_vm_size, ppu_hle_inject_base;
int vm_inline_ok, vm_inline_st_ok, g_vec_watch;
int g_spu_ls_watch_n;
volatile int g_spu_direct;
uint32_t ncaa_ppu_tramp_off, ncaa_spu_tramp_off;
volatile uint64_t* g_resv_ver;   /* lifted lwarx/ldarx read the reservation versions here (patch 0094) */

/* These belong to diagnostics that change them while the game runs
 * (PS3_NULL_SWEEP, SPU_ATOM_EA) or to entry points this game never registers.
 * The library's copies stay zero: use the one-program build for those. */
uint32_t g_barrier_sync_watch, g_null_sweep_hi;
uint8_t  g_spu_stack_reset_hint[1024];

/* The generated SPU files register themselves in constructors. Without a C
 * runtime nothing runs those, and running them here instead of while Windows
 * loads the library also keeps them out of the loader lock. */
typedef void (*ncaa_ctor)(void);
__attribute__((section(".CRT$XCA"), used)) static const ncaa_ctor s_ctor_first = 0;
__attribute__((section(".CRT$XCZ"), used)) static const ncaa_ctor s_ctor_last = 0;

typedef struct { uint64_t addr; void (*func)(void*); const char* name; } ncaa_func_entry;
extern const ncaa_func_entry function_table[];
extern const uint64_t function_table_count;

/* 1: the SPU files were compiled for a processor with AVX2 and FMA, and run with
 * the processor rounding toward zero (SPU_FLOAT_NATIVE). The program looks at it
 * before it calls game_start. */
#ifndef NCAA_NATIVE
#define NCAA_NATIVE 0
#endif
__declspec(dllexport) const int ncaa_game_native = NCAA_NATIVE;

/* Returns the PPU function table, or NULL when program and library do not match. */
__declspec(dllexport) const ncaa_func_entry* game_start(const ncaa_game_host* h, uint64_t* count)
{
    if (!h || h->size != sizeof *h || h->abi != NCAA_GAME_ABI) return 0;
    vm_base             = h->vm_base;
    g_spu_coh_bits      = h->spu_coh_bits;
    ppu_vm_size         = h->vm_size;
    ppu_hle_inject_base = h->hle_inject_base;
    vm_inline_ok        = h->inline_ok;
    vm_inline_st_ok     = h->inline_st_ok;
    g_vec_watch         = h->vec_watch;
    g_spu_ls_watch_n    = h->spu_ls_watch_n;
    g_spu_direct        = h->spu_direct;
    ncaa_ppu_tramp_off  = h->ppu_tramp_off;
    ncaa_spu_tramp_off  = h->spu_tramp_off;
    g_resv_ver          = h->resv_ver;
    /* volatile: the linker puts the entries of other files between the two */
    for (const ncaa_ctor* volatile p = &s_ctor_first; p < &s_ctor_last; p++)
        if (*p) (*p)();
    *count = function_table_count;
    return function_table;
}

int game_dll_entry(void* module, unsigned long reason, void* reserved)
{
    (void)module; (void)reason; (void)reserved;
    return 1;
}

/* Functions with a large frame touch each page of it on the way down, so that
 * Windows can grow the stack. The compiler expects this name, the size in rax
 * and every register kept. */
__asm__(
    ".globl __chkstk\n"
    "__chkstk:\n"
    "    push %rcx\n"
    "    push %rax\n"
    "    cmp  $0x1000, %rax\n"
    "    lea  24(%rsp), %rcx\n"
    "    jb   2f\n"
    "1:  sub  $0x1000, %rcx\n"
    "    test %rcx, (%rcx)\n"
    "    sub  $0x1000, %rax\n"
    "    cmp  $0x1000, %rax\n"
    "    ja   1b\n"
    "2:  sub  %rax, %rcx\n"
    "    test %rcx, (%rcx)\n"
    "    pop  %rax\n"
    "    pop  %rcx\n"
    "    ret\n");
