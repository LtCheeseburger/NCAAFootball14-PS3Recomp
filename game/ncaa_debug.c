/* NCAA14 port-side debug helpers. Kept in their own TU because the runtime's
 * syscall headers (sys_mutex.h -> ppu_context.h) clash with the lifter's
 * generated ppu_recomp.h, which main.cpp includes. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "sys_mutex.h"
#include "sys_semaphore.h"

extern uint8_t* vm_base;                 /* guest memory base */
extern uint32_t ppu_hle_inject_base;     /* VM_HLE_INJECT_BASE: labels, GCM control */

static uint32_t rd_be32(uint32_t ea)
{
    const uint8_t* p = vm_base + ea;
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* Nonzero while the guest's command ring holds commands the drain has not
 * consumed (ctrl->put != ctrl->get). The frame clock uses it to drain promptly
 * after a kick the runtime cannot otherwise see (a plain store to ctrl->put). */
int ncaa_fifo_pending(void)
{
    if (!vm_base || !ppu_hle_inject_base) return 0;
    const uint32_t ctl = ppu_hle_inject_base + 0x2000u;
    return rd_be32(ctl) != rd_be32(ctl + 4);
}

/* GCM FIFO control (put/get/ref at inject+0x2000) plus any guest words named
 * in NCAA_WATCH_ADDRS=0xAAAA,0xBBBB (hex, comma separated). */
void ncaa_dump_watch_words(void)
{
    if (!vm_base) return;
    const uint32_t ctl = ppu_hle_inject_base + 0x2000u;
    fprintf(stderr, "[WATCHDOG]   gcm ctrl put=0x%08X get=0x%08X ref=0x%08X  label[0x400]=0x%08X\n",
            rd_be32(ctl), rd_be32(ctl + 4), rd_be32(ctl + 8), rd_be32(ppu_hle_inject_base + 0x400u));
    const char* e = getenv("NCAA_WATCH_ADDRS");
    while (e && *e) {
        char* end; uint32_t ea = (uint32_t)strtoul(e, &end, 16);
        if (end == e) break;
        fprintf(stderr, "[WATCHDOG]   word[0x%08X] = 0x%08X\n", ea, rd_be32(ea));
        e = (*end == ',') ? end + 1 : end;
    }
    /* NCAA_DUMP_DEREF=PTR:LEN,... (hex): hexdump LEN bytes at the address stored in
     * the guest word PTR (a global object pointer whose target varies per run,
     * e.g. the mutex LoopCore/LoopRender wait on, [0x01C8C4FC]). */
    { const char* d = getenv("NCAA_DUMP_DEREF");
      while (d && *d) {
          char* end; uint32_t pa = (uint32_t)strtoul(d, &end, 16);
          if (end == d || *end != ':') break;
          const char* l = end + 1; uint32_t len = (uint32_t)strtoul(l, &end, 16);
          uint32_t ea = rd_be32(pa);
          fprintf(stderr, "[WATCHDOG]   *[0x%08X] = 0x%08X\n", pa, ea);
          for (uint32_t o = 0; ea > 0x10000u && ea < 0xF0000000u && o < len; o += 32) {
              uint32_t w[8];
              for (int k = 0; k < 8; k++) w[k] = rd_be32(ea + o + 4u * k);
              fprintf(stderr, "[WATCHDOG]     +%03X: %08X %08X %08X %08X %08X %08X %08X %08X\n",
                      o, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
          }
          d = (*end == ',') ? end + 1 : end;
      } }
    /* NCAA_DUMP_RANGES=EA:LEN,EA:LEN (hex): hexdump guest memory, 32 bytes/line,
     * all-zero lines elided. */
    const char* r = getenv("NCAA_DUMP_RANGES");
    while (r && *r) {
        char* end; uint32_t ea = (uint32_t)strtoul(r, &end, 16);
        if (end == r || *end != ':') break;
        const char* l = end + 1; uint32_t len = (uint32_t)strtoul(l, &end, 16);
        for (uint32_t o = 0; o < len; o += 32) {
            uint32_t w[8]; int nz = 0;
            for (int k = 0; k < 8; k++) { w[k] = rd_be32(ea + o + 4u * k); nz |= w[k] != 0; }
            if (!nz) continue;
            fprintf(stderr, "[WATCHDOG]   %08X: %08X %08X %08X %08X %08X %08X %08X %08X\n",
                    ea + o, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
        }
        r = (*end == ',') ? end + 1 : end;
    }
    /* NCAA_DUMP_FIFO=1: the words around the default context's write head and
     * around the walker's get (IO < 0x300000 is the 3 MB ring at EA 0x1A000000;
     * IO 0x300000+ is MapMainMemory(0x18700000)). */
    if (getenv("NCAA_DUMP_FIFO")) {
        const uint32_t ctl = ppu_hle_inject_base + 0x2000u;
        uint32_t pts[3] = { rd_be32(0x0F800000u + 8), 0, 0 };
        uint32_t io[2] = { rd_be32(ctl + 4), rd_be32(ctl) };
        for (int k = 0; k < 2; k++)
            pts[1 + k] = io[k] < 0x300000u ? 0x1A000000u + io[k] : 0x18700000u + (io[k] - 0x300000u);
        static const char* nm[3] = { "default ctx current", "get", "put" };
        for (int p = 0; p < 3; p++) {
            fprintf(stderr, "[WATCHDOG]   -- %s = EA 0x%08X\n", nm[p], pts[p]);
            for (uint32_t ea = (pts[p] & ~31u) - 64; ea < (pts[p] & ~31u) + 64; ea += 32)
                fprintf(stderr, "[WATCHDOG]   %08X: %08X %08X %08X %08X %08X %08X %08X %08X\n", ea,
                        rd_be32(ea), rd_be32(ea + 4), rd_be32(ea + 8), rd_be32(ea + 12),
                        rd_be32(ea + 16), rd_be32(ea + 20), rd_be32(ea + 24), rd_be32(ea + 28));
        }
    }
    /* NCAA_SCAN_WORD=<word>&<mask>@<lo>-<hi> (hex): count words w in [lo,hi)
     * with (w & mask) == word, and show the first 16 with the word after. */
    { const char* e = getenv("NCAA_SCAN_WORD");
      if (e) { uint32_t word = 0, mask = 0xFFFFFFFFu, lo = 0, hi = 0; char* q;
        word = (uint32_t)strtoul(e, &q, 16);
        if (*q == '&') mask = (uint32_t)strtoul(q + 1, &q, 16);
        if (*q == '@') { lo = (uint32_t)strtoul(q + 1, &q, 16); if (*q == '-') hi = (uint32_t)strtoul(q + 1, &q, 16); }
        unsigned n = 0;
        for (uint32_t ea = lo & ~3u; ea + 4 <= hi; ea += 4) {
            const uint32_t w = rd_be32(ea);
            if ((w & mask) != word) continue;
            if (n++ < 16) fprintf(stderr, "[WATCHDOG]   scanword @%08X %08X next=%08X\n", ea, w, rd_be32(ea + 4));
        }
        fprintf(stderr, "[WATCHDOG]   scanword: %u matches of %08X&%08X in %08X-%08X\n", n, word, mask, lo, hi);
      } }
    /* NCAA_SCAN_CALLS=1: every CALL (io|2) / JUMP (0x20000000|io, or io|1) in the
     * 3 MB main ring whose target lies in the MapMainMemory window (IO 0x300000+),
     * i.e. how the ring hands off to buffers recorded in main memory. */
    if (getenv("NCAA_SCAN_CALLS")) {
        unsigned n = 0, total = 0;
        for (uint32_t ea = 0x1A000000u; ea < 0x1A300000u; ea += 4) {
            uint32_t w = rd_be32(ea), t = 0; const char* k = 0;
            if ((w & 3u) == 2u) { t = w & ~3u; k = "CALL"; }
            else if ((w & 0xE0000003u) == 0x20000000u) { t = w & 0x1FFFFFFCu; k = "JUMP-old"; }
            else if ((w & 3u) == 1u) { t = w & ~3u; k = "JUMP-new"; }
            if (!k || t < 0x300000u || t >= 0x1500000u) continue;
            total++;
            if (n++ < 24)
                fprintf(stderr, "[WATCHDOG]   scan %s @EA %08X (io %06X) -> io %08X  prev=%08X next=%08X\n",
                        k, ea, ea - 0x1A000000u, t, rd_be32(ea - 4), rd_be32(ea + 4));
        }
        fprintf(stderr, "[WATCHDOG]   scan: %u candidate CALL/JUMPs into main-memory IO\n", total);
    }
    fflush(stderr);
}

/* Held lv2 mutexes and semaphores that have threads parked on them.
 * Unlocked snapshot: diagnostic only, a torn read costs a wrong digit. */
void ncaa_dump_sync_objects(void)
{
    for (unsigned m = 0; m < SYS_MUTEX_MAX; m++) {
        const sys_mutex_info* mi = &g_sys_mutexes[m];
        if (mi->active && (mi->lock_count > 0 || mi->waiters > 0))
            fprintf(stderr, "[WATCHDOG]   mutex %-4u owner=guest-tid %llu count=%d waiters=%d name='%.8s'\n",
                    m + 1, (unsigned long long)mi->owner_tid, mi->lock_count, mi->waiters, mi->name);
    }
    for (unsigned s = 0; s < SYS_SEMAPHORE_MAX; s++) {
        const sys_semaphore_info* si = &g_sys_semaphores[s];
        if (si->active && si->waiters > 0)
            fprintf(stderr, "[WATCHDOG]   sem %-4u value=%d max=%d waiters=%d name='%.8s'\n",
                    s + 1, si->value, si->max_value, si->waiters, si->name);
    }
    fflush(stderr);
}
