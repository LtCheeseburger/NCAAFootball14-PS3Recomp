/*
 * rsx_fetch_plan against rsx_fetch_attrib, which defines the right answer.
 *
 * Random array setups -- every type and size, unknown types, strides and
 * offsets, both memory locations with an IO table that scatters its pages,
 * unmapped IO pages, frequency dividers, inline arrays, disabled arrays --
 * must give the same 16 bytes for every attribute of every vertex, leave
 * unselected slots alone, and never read past the array's last byte.
 *
 * Build, from this directory:
 *   clang -std=gnu17 -O2 -msse4.1 -I../../../include \
 *       test_vertex_fetch_batch.c ../rsx_vertex_fetch.c -o test_vertex_fetch_batch
 * With an argument it also times both.
 */
#include "../rsx_vertex_fetch.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#define MB (1u << 20)
#define VRAM (64u * MB)          /* guest address of local memory */
#define LIMIT (128u * MB)        /* guest memory ends here; the next page faults */
u8* vm_base;
static u32 io[64];               /* IO page -> guest address, 0 = unmapped */
u32 cellGcmResolveOffset(u32 o) { return VRAM + o; }
u32 cellGcmResolveLocated(int local, u32 o)
{
    if (!local && (o >> 20) < 64 && io[o >> 20]) return io[o >> 20] | (o & 0xFFFFFu);
    return VRAM + o;
}

static u32 rs = 12345;
static u32 rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }

static void map_guest(void)
{
#ifdef _WIN32
    vm_base = VirtualAlloc(NULL, (size_t)LIMIT + 65536, MEM_RESERVE, PAGE_NOACCESS);
    if (!vm_base || !VirtualAlloc(vm_base, LIMIT, MEM_COMMIT, PAGE_READWRITE)) exit(2);
#else
    vm_base = mmap(NULL, (size_t)LIMIT + 65536, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (vm_base == MAP_FAILED || mprotect(vm_base, LIMIT, PROT_READ | PROT_WRITE)) exit(2);
#endif
}

static u32 elem_bytes(u32 type, u32 n)
{
    return type == 6 ? 4 : (type == 1 || type == 3 || type == 5) ? n * 2 : (type == 4 || type == 7) ? n : n * 4;
}

int main(int argc, char** argv)
{
    (void)argv;
    static rsx_state st;
    static u8 inl[65536];
    u64 slots = 0, bad = 0, touched = 0, kinds[8][5] = {{0}};
    map_guest();
    for (u32 i = 0; i < LIMIT; i += 4) { u32 v = rnd(); memcpy(vm_base + i, &v, 4); }
    /* Special halves and floats: zeros, denormals, infinities, NaNs. */
    for (u32 i = 0; i < LIMIT; i += 64) { static const u8 s[8][4] = {{0,0,0,0},{0x80,0,0x80,0},{0x7C,0,0xFC,0},
        {0x7C,1,0xFE,0},{0,1,0x83,0xFF},{0x7F,0x80,0,1},{0xFF,0xC0,0,0},{0,0x7F,0xFF,0xFF}};
        memcpy(vm_base + i + (rnd() & 60), s[rnd() & 7], 4); }
    for (u32 i = 0; i < sizeof inl; i++) inl[i] = (u8)rnd();
    for (u32 i = 0; i < 64; i++) io[i] = (i % 7 == 6) ? 0 : (1 + (i * 37) % 63) * MB;

    for (int round = 0; round < 40000; round++) {
        memset(&st, 0, sizeof st);
        const u32 mask = (rnd() & 0xFFFF) | 1u, nv = 64;
        st.frequency_divider_op = rnd() & 0xFFFF;
        st.inline_active = rnd() % 16 == 0;
        st.inline_buf = rnd() % 8 ? inl : NULL;
        st.inline_stride = rnd() & 255;
        for (u32 i = 0; i < 16; i++) {
            rsx_vertex_attrib* a = &st.vertex_attribs[i];
            st.inline_attr_off[i] = rnd() & 255;
            for (int k = 0; k < 4; k++) { u32 v = rnd(); memcpy(&st.vertex_data4f[i][k], &v, 4); }
            a->enabled = rnd() % 5 != 0;
            a->type = rnd() & 7;
            a->size = rnd() % 5;
            a->stride = rnd() % 9 ? rnd() & 127 : 0;
            a->frequency = rnd() % 4 ? 0 : rnd() % 5;
            const u32 eb = elem_bytes(a->type, a->size ? a->size : 4);
            const u32 span = (nv - 1) * a->stride + eb;
            if (rnd() & 1) a->offset = 0x80000000u | (rnd() % (63 * MB - span));
            else a->offset = rnd() % 4 ? rnd() % (64 * MB - span) : 64 * MB - span;  /* up to the guard */
            if (a->enabled) kinds[a->type][a->size]++;
        }
        rsx_fetch_plan plan;
        rsx_fetch_plan_prepare(&plan, &st, mask);
        for (u32 v = 0; v < nv; v++) {
            const u32 vi = (rnd() & 3) ? v : rnd() % nv;
            float got[16][4], want[4];
            memset(got, 0xA5, sizeof got);
            rsx_fetch_plan_vertex(&plan, vi, got);
            for (int i = 0; i < 16; i++) {
                if (!(mask & (1u << i))) { for (int k = 0; k < 16; k++) touched += ((u8*)got[i])[k] != 0xA5; continue; }
                rsx_fetch_attrib(&st, i, vi, want);
                slots++;
                if (memcmp(got[i], want, 16) && bad++ < 8)
                    printf("attr %d type %u size %u stride %u off %X vi %u\n", i, st.vertex_attribs[i].type,
                           st.vertex_attribs[i].size, st.vertex_attribs[i].stride, st.vertex_attribs[i].offset, vi);
            }
        }
    }
    u32 unseen = 0;
    for (int t = 0; t < 8; t++) for (int n = 0; n < 5; n++) unseen += !kinds[t][n];
    printf("%llu attribute fetches, %llu differ, %llu unselected bytes touched, %u formats not covered\n",
           (unsigned long long)slots, (unsigned long long)bad, (unsigned long long)touched, unseen);

    if (argc > 1) {      /* a typical skinned mesh */
        static const u32 ty[8] = {2, 3, 4, 7, 6, 3, 5, 4}, sz[8] = {3, 4, 4, 4, 1, 2, 4, 4};
        memset(&st, 0, sizeof st);
        for (u32 i = 0; i < 8; i++) { rsx_vertex_attrib* a = &st.vertex_attribs[i];
            a->enabled = 1; a->type = ty[i]; a->size = sz[i]; a->stride = 64; a->offset = i * 8; }
        static float out[4096][16][4];
        for (int which = 0; which < 2; which++) {
            const clock_t t0 = clock();
            for (int r = 0; r < 2000; r++) {
                rsx_fetch_plan plan;
                if (which) rsx_fetch_plan_prepare(&plan, &st, 0xFF);
                for (u32 v = 0; v < 4096; v++) {
                    if (which) rsx_fetch_plan_vertex(&plan, v, out[v]);
                    else for (int i = 0; i < 8; i++) rsx_fetch_attrib(&st, i, v, out[v][i]);
                }
            }
            printf("%s: %.1f ns per vertex (8 attributes)\n", which ? "plan" : "attrib",
                   1e9 * (double)(clock() - t0) / CLOCKS_PER_SEC / (2000.0 * 4096));
        }
    }
    const int ok = !bad && !touched && !unseen;
    puts(ok ? "PASS" : "FAIL");
    return !ok;
}
