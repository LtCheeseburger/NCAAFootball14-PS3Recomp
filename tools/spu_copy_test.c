/* Plain SPU transfers through the short path of patch 0096 and through the full one: the same random commands, then a sum over
 * everything they can change. Built and run by tools/test_spu_copy.py, which compares the two sums.
 * The stand-ins below the include are those of the toolkit's test_spu_dma_repeat.c. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spu_channels.c"

enum { MEM = 1 << 20 };
static uint8_t* guest; uint8_t* vm_base; uint32_t ppu_vm_size;
unsigned long long ps3_ms_now(void) { static unsigned long long ms = 1000; return ms; }
static uint32_t seed = 12345;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed % n; }
static uint64_t sum(uint64_t h, const void* p, size_t n) { const uint8_t* b = p; while (n--) h = (h ^ *b++) * 1099511628211ull; return h; }
static void wr(spu_context* c, uint32_t ch, uint32_t v) { u128 q; memset(&q, 0, sizeof q); q._u32[0] = v; spu_wrch(c, ch, q); }
static void lifted(spu_context* c) { (void)c; }
static spu_context spu, peer;
static unsigned long hooked; static uint64_t hook_sum = 1;
static void put_hook(uint32_t ea, uint32_t size) { hooked++; hook_sum = sum(sum(hook_sum, &ea, 4), &size, 4); }
extern void (*g_spu_put_hook)(uint32_t, uint32_t);

int main(int argc, char** argv)
{
    const int n = argc > 1 ? atoi(argv[1]) : 300000;
    guest = _aligned_malloc(MEM + 0x20000, 0x10000); vm_base = guest;
    for (int i = 0; i < MEM; i++) guest[i] = (uint8_t)rnd(256);
    spu_context_init(&spu, 0); spu_context_init(&peer, 1); spu.image_id = 5; peer.image_id = 6;
    for (int i = 0; i < SPU_LS_SIZE; i++) spu.ls[i] = (uint8_t)rnd(256);
    /* three regions of code, so that copies land on resident code */
    for (int i = 0; i < 3; i++) { spu_begin_image(700 + i); spu_register_function(0x8000 + 0x4000 * i, lifted); spu_begin_image(0); spu_overlay_register_region(0x40000 + 0x4000 * i, 0x1800, 700 + i); }
    g_spu_put_hook = put_hook;
    uint64_t h = 14695981039346656037ull;
    static const uint32_t cmds[] = { 0x40, 0x40, 0x40, 0x41, 0x42, 0x20, 0x20, 0x21, 0x22 };
    uint32_t ea = 0x20000, lsa = 0x1000, size = 16;
    for (int i = 0; i < n; i++) {
        const uint32_t cmd = cmds[rnd(9)], kind = rnd(100);
        if (kind >= 3) {                                /* otherwise the last transfer again */
            size = rnd(3) ? 16u << rnd(8) : 16u * (1 + rnd(1024)); if (size > 0x4000) size = 0x4000;
            if (rnd(8) == 0) size = 1u << rnd(4);
            lsa = rnd(SPU_LS_SIZE / 16) * 16; if (lsa + size > SPU_LS_SIZE && kind > 4) lsa = SPU_LS_SIZE - size & ~15u;
            ea = 0x10000 + rnd((MEM - 0x18000) / 16) * 16;
            if (size < 16) { const uint32_t o = rnd(16 / size) * size; ea += o; lsa += o; }
            if (cmd >= 0x40 && kind < 12) { const int k = rnd(3); ea = 0x40000 + 0x4000 * k; lsa = 0x8000 + 0x4000 * k; size = 0x1800; }     /* load code */
            if (kind == 12) ea ^= 4;                    /* not aligned alike */
            if (kind == 13) size = 0;
            if (kind == 14) size = 0x4010;
        }
        if (rnd(16) == 0) {                             /* another SPU reserves a line, often the one that is written next */
            const uint32_t line = (rnd(2) ? ea : 0x10000 + rnd(MEM - 0x18000)) & ~127u;
            wr(&peer, 16, 0x3000); wr(&peer, 18, line); wr(&peer, 17, 0); wr(&peer, 19, 128); wr(&peer, 20, 0); wr(&peer, 21, 0xD0);
        }
        const uint32_t tag = rnd(32);
        wr(&spu, 16, lsa); wr(&spu, 17, 0); wr(&spu, 18, ea); wr(&spu, 19, size); wr(&spu, 20, tag); wr(&spu, 21, cmd);
        wr(&spu, 22, 1u << tag); wr(&spu, 23, 2);
        const u128 done = spu_rdch(&spu, 24);
        h = sum(h, &done, 16);
        if (rnd(16) == 0) {                             /* does the other SPU still hold its line? */
            wr(&peer, 21, 0xB4); const u128 st = spu_rdch(&peer, 27); h = sum(h, &st, 16);
        }
        for (int s = 0; s < 8; s++) h = sum(h, &spu.resident_code[s].image_id, 1);      /* which code counts as loaded */
        if (i % 97 == 0) for (int k = 0; k < 3; k++) { const int found = spu_lifted_lookup(&spu, 0x8000 + 0x4000 * k) == lifted; h = sum(h, &found, 4); }
        if (i % 5000 == 0) { h = sum(h, spu.ls, SPU_LS_SIZE); h = sum(h, guest, MEM); }
    }
    h = sum(h, spu.ls, SPU_LS_SIZE); h = sum(h, guest, MEM);
    for (int s = 0; s < SPU_RESIDENT_CODE_SLOTS; s++) h = sum(h, &spu.resident_code[s], sizeof spu.resident_code[s]);
    printf("%016llx %016llx %lu\n", (unsigned long long)h, (unsigned long long)hook_sum, hooked);
    /* time: 128 bytes in, elsewhere every time */
    LARGE_INTEGER a, b, f; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    for (int i = 0; i < 2000000; i++) { wr(&spu, 16, 0x20000 + (i & 63) * 128); wr(&spu, 18, 0x20000 + (i & 255) * 128); wr(&spu, 19, 128); wr(&spu, 20, 1); wr(&spu, 21, 0x40); }
    QueryPerformanceCounter(&b);
    fprintf(stderr, "@time %.1f ns a copy\n", 1e9 * (double)(b.QuadPart - a.QuadPart) / (double)f.QuadPart / 2e6);
    return 0;
}

void ppu_resv_break_store(uint64_t ea)                 { (void)ea; }
void ps3_ww_report_inline(uint32_t a, uint64_t v, int w)
{
    (void)a; (void)v; (void)w;
}
uint32_t g_ww_lo = 0xFFFFFFFFu, g_ww_hi = 0;
int      g_resv_store_active = 0;
uint32_t g_barrier_sync_watch = 0;

void (*g_spurs_kernel_hook)(uint32_t) = 0;
uint32_t g_ydkj_spurs_ctx_ea = 0;
uint32_t g_ydkj_real_spurs_ea = 0;
uint32_t g_ydkj_real_taskset_ea = 0;
uint32_t g_ydkj_real_taskid = 0;
void spurs_ef_set_from_spu(uint32_t ea, uint16_t bits) { (void)ea; (void)bits; }
void ydkj_wake_all_event_flags(void)                   { }
void spurs_pm_build_context(spu_context* c, uint32_t a, uint32_t b, uint32_t d)
{
    (void)c; (void)a; (void)b; (void)d;
}

/* Loader diagnostics and worker publication are outside this fixture. */
uint32_t g_spu_image_src_ea, g_spu_image_ls_start, g_spu_image_span;
void spu_thread_publish_ctx(uint32_t tid, void* ctx) { (void)tid; (void)ctx; }
