/* Vertices converted in a block (rsx_fetch_plan_run) and one by one (rsx_fetch_plan_vertex) against rsx_fetch_attrib.
 *
 * Random draws: every type and width, arrays in local and in main memory with its 1 MB pages in any order, constant
 * attributes, frequency dividers, and inline vertices. Every value has to be the same byte for byte, and slots of attributes
 * that the plan does not have must be left alone. A plan with a divider or an unknown type has to say 0 and write nothing.
 *
 *   cc -std=gnu17 -O2 -msse4.1 -I include -I libs/video libs/video/tests/test_rsx_vertex_run.c libs/video/rsx_vertex_fetch.c
 */
#include "rsx_vertex_fetch.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MB = 1 << 20, LOCAL = 4 * MB, PAGES = 8, MAXV = 100 };
uint8_t* vm_base;
static u32 page_at[PAGES];
u32 cellGcmResolveLocated(int local, u32 off)
{
    return local ? off : page_at[(off >> 20) % PAGES] + (off & (MB - 1));
}
static u64 rng = 0x243F6A8885A308D3ull;
static u32 rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (u32)(rng >> 16); }

int main(void)
{
    static rsx_state st; static float want[MAXV * 16][4], one[MAXV * 16][4], run[MAXV * 16][4]; static u8 inl[(300 + MAXV) * 256];
    vm_base = (uint8_t*)malloc(LOCAL + PAGES * MB + 64);
    if (!vm_base) return 2;
    for (u32 i = 0; i < LOCAL + PAGES * MB + 64; i += 4) { const u32 v = rnd() ^ rnd() << 16; memcpy(vm_base + i, &v, 4); }
    for (u32 i = 0; i < sizeof inl; i++) inl[i] = (u8)rnd();
    for (u32 i = 0; i < PAGES; i++) page_at[i] = LOCAL + ((i * 5 + 3) % PAGES) * MB;
    u64 values = 0; u32 bad = 0, runs = 0, refused = 0, inlined = 0, crossed = 0;
    for (u32 n = 0; n < 20000; n++) {
        memset(&st, 0, sizeof st);
        const int in = rnd() % 4 == 0; int hard = 0; u32 at = 0;
        const u32 mask = rnd() & 0xFFFFu | 1u, count = 1 + rnd() % MAXV, first = rnd() % 300;
        st.inline_active = in; st.inline_buf = inl;
        for (u32 i = 0; i < 16; i++) {
            rsx_vertex_attrib* a = &st.vertex_attribs[i];
            for (u32 k = 0; k < 4; k++) { const u32 v = rnd(); memcpy(&st.vertex_data4f[i][k], &v, 4); }
            a->type = rnd() % 40 == 0 ? 0 : 1 + rnd() % 7; a->size = in && rnd() % 4 == 0 ? 0 : rnd() % 5; a->enabled = rnd() % 4 != 0;
            a->stride = rnd() % 16 == 0 ? 0 : 4 * (1 + rnd() % 12);
            a->frequency = rnd() % 40 == 0 ? 2 + rnd() % 5 : 0;
            if (rnd() % 60 == 0) st.frequency_divider_op |= 1u << i, a->frequency = 1 + rnd() % 3;
            const int main_mem = rnd() % 2;
            a->offset = main_mem ? 0x80000000u | (rnd() % 3 == 0 ? (1 + rnd() % 6) * MB - rnd() % 4096 * 4 : rnd() % (7 * MB - 65536)) : rnd() % (LOCAL - 65536);
            st.inline_attr_off[i] = at; if (in && a->size) at += 16;
            if (!(mask >> i & 1u)) continue;
            const int read = in ? a->size != 0 : a->enabled && a->stride;
            if (read && a->type == 0) hard = 1;
            if (read && !in && ((st.frequency_divider_op >> i & 1u) || a->frequency > 1)) hard = 1;
            if (read && !in && main_mem && (a->offset & 0x7FFFFFFFu) / MB != ((a->offset & 0x7FFFFFFFu) + (first + count) * a->stride) / MB) crossed++;
        }
        st.inline_stride = at ? at : 16;
        memset(want, 0xCD, sizeof want); memset(one, 0xCD, sizeof one); memset(run, 0xCD, sizeof run);
        for (u32 v = 0; v < count; v++) for (u32 i = 0; i < 16; i++) if (mask >> i & 1u) { rsx_fetch_attrib(&st, (int)i, first + v, want[v * 16 + i]); values++; }
        rsx_fetch_plan p; rsx_fetch_plan_prepare(&p, &st, mask);
        for (u32 v = 0; v < count; v++) rsx_fetch_plan_vertex(&p, first + v, &one[v * 16]);
        rsx_fetch_plan q; rsx_fetch_plan_prepare(&q, &st, mask);
        const int did = rsx_fetch_plan_run(&q, first, count, run);
        if (memcmp(want, one, sizeof want) && bad++ < 8) printf("FAIL: draw %u, one by one\n", n);
        if (did == hard && bad++ < 8) printf("FAIL: draw %u, %s\n", n, did ? "a plan it cannot do was done" : "refused without need");
        if (!did) { memset(want, 0xCD, sizeof want); refused++; } else { runs++; inlined += in; }
        if (memcmp(want, run, sizeof want) && bad++ < 8) printf("FAIL: draw %u, in a block (%u vertices from %u, inline %d)\n", n, count, first, in);
    }
    printf("test_rsx_vertex_run: %llu values, %u draws in blocks (%u inline), %u refused, %u arrays across a page, %u failures\n",
           (unsigned long long)values, runs, inlined, refused, crossed, bad);
    return bad || runs < 5000 || inlined < 1000 || refused < 1000 || crossed < 1000;
}
