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

/* NCAA_REWRITE_CHEAP: the generated PPU files went through the "cheap" step of tools/ppu_rewrite.py
 * (tools/build_game_dll.py sets it). Their indirect calls look the target up here: the host address of every guest
 * function as an offset in this library, by guest address (game/dll/rewrite/cheap_ops.h). 23 MB of zeros that cost
 * nothing until a slot is written. */
#if defined(NCAA_REWRITE_CHEAP) || defined(NCAA_REWRITE_STEPS)
#include <stdio.h>
#endif
#ifdef NCAA_REWRITE_CHEAP
uint32_t g_icall_off[0x1700000 / 4];
extern const char __ImageBase;
#endif
#ifdef NCAA_REWRITE_STEPS
__declspec(dllexport) const char ncaa_game_rewrite[] = NCAA_REWRITE_STEPS;   /* what tools/ppu_rewrite.py did to this library */
#endif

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
#ifdef NCAA_REWRITE_CHEAP
    /* Lines whose stores always take the long way (cheap_mm.h, vm_mm_slow): the null page and the raw SPU windows
     * from 0xE0000000, which the out-of-line stores treat specially. The rewritten stores ask this bitmap and nothing
     * else, so it must be there: the program makes it before it calls us (game_host.cpp, spu_coh_reserve). It is the
     * program's own bitmap, where a bit is only ever set. */
    { unsigned char* bits = (unsigned char*)h->spu_coh_bits; uint32_t i;
      if (!bits) return 0;
      for (i = 0; i < (0x10000u >> 10); i++) ((volatile unsigned char*)bits)[i] = 0xFF;
      for (i = 0xE0000000u >> 10; i < (1u << 22); i++) ((volatile unsigned char*)bits)[i] = 0xFF; }
#endif
    /* volatile: the linker puts the entries of other files between the two */
    for (const ncaa_ctor* volatile p = &s_ctor_first; p < &s_ctor_last; p++)
        if (*p) (*p)();
#ifdef NCAA_REWRITE_CHEAP
    /* An address registered twice: the last one wins, as in the program's table. */
    for (uint64_t i = 0; i < function_table_count; i++) {
        const uint32_t k = ((uint32_t)function_table[i].addr - 0x10000u) >> 2;
        if (k < 0x1700000u / 4 && !(function_table[i].addr & 3u) && function_table[i].addr < 0x100000000ull)
            g_icall_off[k] = (uint32_t)((const char*)function_table[i].func - &__ImageBase);
    }
#endif
#ifdef NCAA_REWRITE_STEPS
    fprintf(stderr, "[game] game.dll: generated code rewritten (%s)\n", ncaa_game_rewrite);
#endif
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
