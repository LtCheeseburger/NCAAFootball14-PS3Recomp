/*
 * ps3recomp - what a system call writes into guest memory
 *
 * A system call answers through pointers: the id of a new thread, a semaphore's
 * value. To the rest of the program such a write is an ordinary PPU store, and
 * on the console it takes away every SPU's reservation on its 128-byte line.
 *
 * An SPU commits a whole line at a time (PUTLLC): it compares the line with
 * what it read and then copies all 128 bytes. A store that lands between the
 * two is overwritten with the old bytes, and nobody hears about it. The guest's
 * own stores (VM_WRITE_COH in runtime/ppu/ppu_memory.h) therefore take the
 * lock-line lock on a line that an SPU has reserved; the system calls wrote
 * straight through and could be lost.
 *
 * NCAA Football 14 keeps the ids of its five SPU threads in the line that the
 * threads themselves count jobs in, and the first ones are running while the
 * later ones are created. Once in some hundred starts an id was lost, the game
 * connected event ports for thread -1, and the real thread's first wake-up had
 * nowhere to go: minutes later the game waited for it for good.
 *
 * LV2_STORE_COH=0 writes straight through as before.
 */

#ifndef LV2_GUEST_STORE_H
#define LV2_GUEST_STORE_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../spu/spu_coh_bitmap.h"

#ifdef __cplusplus
extern "C" {
#endif

extern uint8_t* vm_base;
void spu_lockline_lock(void);
void spu_lockline_unlock(void);
void spu_coh_notify_write(uint32_t addr);

static inline int lv2_store_coherent(void)
{
    static int s_on = -1;
    if (s_on < 0) { const char* e = getenv("LV2_STORE_COH"); s_on = !(e && e[0] == '0'); }
    return s_on;
}

/* `bytes` as they are to lie in memory. Up to one line long, so at most two lines. */
static inline void lv2_store(uint32_t addr, const void* bytes, uint32_t n)
{
    const uint32_t last = addr + n - 1;
    const int a = spu_coh_line_reserved(addr), b = (addr ^ last) >> SPU_COH_LINE_SHIFT && spu_coh_line_reserved(last);
    if (!(a || b) || !lv2_store_coherent()) { memcpy(vm_base + addr, bytes, n); return; }
    spu_lockline_lock();
    memcpy(vm_base + addr, bytes, n);
    if (a) spu_coh_notify_write(addr);
    if (b) spu_coh_notify_write(last);
    spu_lockline_unlock();
}

static inline void lv2_store_be32(uint32_t addr, uint32_t v)
{
    const uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };
    lv2_store(addr, b, 4);
}

static inline void lv2_store_be64(uint32_t addr, uint64_t v)
{
    uint8_t b[8];
    for (int i = 0; i < 8; i++) b[i] = (uint8_t)(v >> (56 - 8 * i));
    lv2_store(addr, b, 8);
}

#ifdef __cplusplus
}
#endif

#endif /* LV2_GUEST_STORE_H */
