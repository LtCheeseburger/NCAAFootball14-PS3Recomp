/* Included ahead of every generated file when the recompiled game is built as
 * its own library, game.dll, beside our program ncaa14.exe.
 *
 * The program holds only code written for this project. The library is made on
 * each player's own computer, from their own copy of the game, with clang and
 * lld alone: no Visual Studio, no Windows SDK. See docs/setup-program.md.
 *
 * Three things differ from one program that holds both halves:
 *  - functions of the program are imported (the list below);
 *  - the settings that lifted loads and stores read are copies inside the
 *    library, so each access costs what it did before. game_start fills them;
 *  - Windows cannot import a thread-local by name, so the two per-thread slots
 *    are reached through the program's own thread-local block. */
#ifndef NCAA_GAME_DLL_H
#define NCAA_GAME_DLL_H
#include <stdint.h>
#include <stddef.h>
#ifdef NCAA_GAME_DLL
#include <stdlib.h>   /* two hotfixes read an environment variable */
#endif

#ifdef __cplusplus
extern "C" {
#endif
/* What the program hands to game_start. Both sides check size and version. */
#define NCAA_GAME_ABI 3u          /* 2: the program sets the rounding mode of SPU code (ncaa_game_native); 3: resv_ver, and room in ppu_context */
typedef struct ncaa_game_host {
    uint32_t size, abi;
    uint8_t* vm_base;
    const unsigned char* spu_coh_bits;
    uint32_t vm_size, hle_inject_base;
    int32_t  inline_ok, inline_st_ok, vec_watch, spu_ls_watch_n, spu_direct;
    uint32_t ppu_tramp_off, spu_tramp_off;   /* offsets in the program's thread-local block */
    volatile uint64_t* resv_ver;             /* reservation versions (ppu_loader.cpp, patch 0094) */
} ncaa_game_host;
#ifdef __cplusplus
}
#endif

#ifdef NCAA_GAME_DLL   /* compiling the library, not the program */

#define PPU_FENCE(o) NCAA_FENCE_##o
#define NCAA_FENCE_acquire __atomic_thread_fence(__ATOMIC_ACQUIRE)
#define NCAA_FENCE_release __atomic_thread_fence(__ATOMIC_RELEASE)
#define NCAA_FENCE_acq_rel __atomic_thread_fence(__ATOMIC_ACQ_REL)
#define NCAA_FENCE_seq_cst __atomic_thread_fence(__ATOMIC_SEQ_CST)

/* The program is the first module Windows loads, so its thread-local block is
 * entry 0 of the array at gs:[0x58]. The program checks that before it starts
 * the library. */
#ifdef __cplusplus
extern "C" {
#endif
extern uint32_t ncaa_ppu_tramp_off, ncaa_spu_tramp_off;
#ifdef __cplusplus
}
#endif
static __inline__ __attribute__((always_inline)) char* ncaa_host_tls(void)
{
    return *(char**)*(void* __attribute__((address_space(256)))*)0x58;
}
#define PPU_THREAD_LOCAL
#define SPU_THREAD_LOCAL
struct ppu_context;
struct spu_context;
static __inline__ __attribute__((always_inline)) void (**ncaa_ppu_tramp(void))(void*)
{
    return (void (**)(void*))(ncaa_host_tls() + ncaa_ppu_tramp_off);
}
static __inline__ __attribute__((always_inline)) void (**ncaa_spu_tramp(void))(struct spu_context*)
{
    return (void (**)(struct spu_context*))(ncaa_host_tls() + ncaa_spu_tramp_off);
}

/* Functions of the program, called through the import table. The PPU side's go
 * through the linker's stubs, one more jump each. */
#define SPU_HOST_FN __declspec(dllimport)

#define g_trampoline_fn     (*ncaa_ppu_tramp())
#define g_spu_trampoline_fn (*ncaa_spu_tramp())

#endif /* NCAA_GAME_DLL */
#endif
