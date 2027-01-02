/* A system call's answer beside the SPUs' atomic line writes. Built and run by tools/test_syscall_store.py.
 *
 * Four SPU threads count in one 128-byte line, each in its own word, with GETLLAR and PUTLLC as the game's job workers do. The
 * main thread stores ids into other words of the same line through lv2_store_be32, which every system call uses, and looks
 * whether each one is still there. The stand-ins are those of spu_copy_test.c. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spu_channels.c"
#include "../syscalls/lv2_guest_store.h"

enum { LINE = 0x20000, WORKERS = 4 };
uint8_t* vm_base; uint32_t ppu_vm_size;
uint32_t g_barrier_sync_watch, g_ydkj_real_spurs_ea, g_ydkj_real_taskid, g_ydkj_real_taskset_ea;
unsigned long long ps3_ms_now(void) { return GetTickCount64(); }
static volatile long stop, ready;
static unsigned done[WORKERS];
static spu_context spu[WORKERS];
static void wr(spu_context* c, uint32_t ch, uint32_t v) { u128 q; memset(&q, 0, sizeof q); q._u32[0] = v; spu_wrch(c, ch, q); }
static uint32_t be(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t line_cmd(spu_context* c, uint32_t cmd)
{
    wr(c, 16, 0x3000); wr(c, 17, 0); wr(c, 18, LINE); wr(c, 19, 128); wr(c, 20, 0); wr(c, 21, cmd);
    return spu_rdch(c, 27)._u32[0];
}
static DWORD WINAPI worker(void* arg)
{
    const int k = (int)(intptr_t)arg; spu_context* c = &spu[k]; uint8_t* mine = c->ls + 0x3000 + 4 * k;
    line_cmd(c, 0xD0); InterlockedIncrement(&ready);
    while (!stop) {
        do {
            line_cmd(c, 0xD0);
            const uint32_t v = be(mine) + 1;
            mine[0] = (uint8_t)(v >> 24); mine[1] = (uint8_t)(v >> 16); mine[2] = (uint8_t)(v >> 8); mine[3] = (uint8_t)v;
        } while (line_cmd(c, 0xB4));
        done[k]++;
    }
    return 0;
}

int main(int argc, char** argv)
{
    const DWORD ms = argc > 1 ? (DWORD)atoi(argv[1]) : 3000;
    vm_base = _aligned_malloc(1 << 20, 0x10000); memset(vm_base, 0, 1 << 20);
    HANDLE t[WORKERS];
    for (int k = 0; k < WORKERS; k++) { spu_context_init(&spu[k], k); t[k] = CreateThread(NULL, 0, worker, (void*)(intptr_t)k, 0, NULL); }
    while (ready < WORKERS) Sleep(0);
    unsigned stores = 0, lost = 0;
    for (const ULONGLONG end = GetTickCount64() + ms; GetTickCount64() < end; ) {
        for (int i = 0; i < 200; i++) {
            const uint32_t at = LINE + 64 + 4 * (stores % 16), id = 0x2000 + stores;
            lv2_store_be32(at, id); stores++;
            for (int p = 0; p < 200; p++) _mm_pause();      /* let a commit that was under way land */
            if (be(vm_base + at) != id) lost++;
        }
    }
    stop = 1; WaitForMultipleObjects(WORKERS, t, TRUE, INFINITE);
    unsigned wrong = 0;
    for (int k = 0; k < WORKERS; k++) wrong += be(vm_base + LINE + 4 * k) != done[k];
    printf("%u %u %u %u\n", stores, lost, wrong, done[0] + done[1] + done[2] + done[3]);
    return 0;
}
