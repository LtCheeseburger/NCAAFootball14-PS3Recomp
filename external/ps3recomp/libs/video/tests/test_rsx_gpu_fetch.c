/* Vertices decoded by the vertex shader (rsx_gpu_fetch.h) against the converter on the CPU (rsx_fetch_plan_vertex).
 *
 * Random draws as in test_rsx_vertex_run.c: every type and width, arrays in local and in main memory with its 1 MB pages
 * in any order, interleaved and apart, constant attributes, frequency dividers and remainders, inline vertices, draws that
 * begin at any vertex. For each one the attribute lines are made, the bytes of its vertices are copied into a buffer the
 * way the renderer does, and the model of the shader (rsx_gvf_emul) decodes every attribute of every vertex. Each value
 * has to be the converter's bit for bit. The one exception is the known one: a half float below the smallest normal
 * value, which the GPU keeps and the converter makes 0.
 * Also: the same bytes kept elsewhere (a mesh that stays in video memory) decode the same; a draw added to the record
 * before it reads its own vertices through that record's lines; and the text of a real vertex program is rewritten.
 * With a file name, the rewritten shader is written there, for fxc /T vs_5_0.
 *
 *   cc -std=gnu17 -O2 -msse4.1 -I include -I libs/video libs/video/tests/test_rsx_gpu_fetch.c libs/video/rsx_vertex_fetch.c libs/video/rsx_vp_decompiler.c
 */
#include "rsx_gpu_fetch.h"
#include "rsx_vp_decompiler.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MB = 1 << 20, LOCAL = 4 * MB, PAGES = 8, MAXV = 100, RING = 2 * MB };
uint8_t* vm_base;
static u32 page_at[PAGES];
u32 cellGcmResolveLocated(int local, u32 off)
{
    return local ? off : page_at[(off >> 20) % PAGES] + (off & (MB - 1));
}
static u64 rng = 0x243F6A8885A308D3ull;
static u32 rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (u32)(rng >> 16); }

static u8 inl[(400 + MAXV) * 256];
/* A group's bytes for vertices lo..hi to `at` of buf, as gvf_record copies them. */
static void copy_group(u8* buf, rsx_gvf_group* g, u32 lo, u32 hi, u32 at)
{
    u32 more; const u32 ef = rsx_gvf_span(g, lo, hi, &more), bytes = more * g->stride + (g->maxe - g->minb), src0 = g->minb + ef * g->stride;
    if (g->space == 2u) memcpy(buf + at, inl + src0, bytes);
    else if (g->space == 0u) memcpy(buf + at, vm_base + src0, bytes);
    else for (u32 i = 0, off = src0; i < bytes; ) {         /* main memory, a megabyte at a time */
        u32 run = MB - (off & (MB - 1)); if (run > bytes - i) run = bytes - i;
        memcpy(buf + at + i, vm_base + cellGcmResolveLocated(0, off & 0xFFF00000u) + (off & (MB - 1)), run);
        i += run; off += run;
    }
    g->at = at; g->ef = ef; g->bytes = bytes;
}
/* An element that lies across the end of a megabyte of main memory. The renderer copies each page from where it is mapped;
 * the converter reads on in host memory, which is the next page only where the title mapped them in a row. Not compared. */
static int across(const rsx_fetch_plan_attr* p, const rsx_vertex_attrib* a, u32 v)
{
    if (!p->main || p->inl) return 0;
    const u32 n = (a->size == 0 || a->size > 4) ? 4u : a->size, eb = a->type == 2 ? 4u * n : (a->type == 4 || a->type == 7) ? n : a->type == 6 ? 4u : 2u * n;
    const u32 e = p->divide ? v / p->divide : p->modulo ? v % p->modulo : v;
    return ((p->base + e * p->stride) & (MB - 1)) + eb > MB;
}
/* A half float below the smallest normal value: the shader keeps it, the converter gives 0. */
static int small_half(const rsx_vertex_attrib* a, float gpu, float cpu)
{
    return a->type == 3 && cpu == 0.0f && gpu != 0.0f && gpu > -6.2e-5f && gpu < 6.2e-5f;
}

static int rewrite_check(const char* out_path)
{
    static const u32 prog[][4] = {      /* from NCAA Football 14's four-bone skinning program, as in test_vp_decompiler.c */
        { 0x00001c6c, 0x0340000d, 0x8486c083, 0x6041fffc },  /* ARL a0.xyzw, r2 */
        { 0x00009c6c, 0x03400000, 0x0486c083, 0x60411ffc },  /* ARL a1.x, r2.x */
        { 0x411f9c6c, 0x005cb000, 0x0186c083, 0x60403fb2 },  /* MOV o12.w, c[459+a1.x].x */
        { 0x00021c6c, 0x0100117f, 0x8106c0c3, 0x6221ffff },  /* MAD r4, v1.w, c[1+a0.x], r4; end */
    };
    static char text[256 * 1024], small[64 * 1024]; u32 mask = 0xFFFFFFFFu; int bad = 0;
    if (rsx_vp_decompile((const u8*)prog, sizeof prog, text, sizeof text) != 4) { printf("FAIL: the program was not translated\n"); return 1; }
    if (!strstr(text, "input.a1") || !strstr(text, "ATTR15")) { printf("FAIL: the translated text has another shape than the rewrite expects\n"); bad++; }
    if (!rsx_gvf_rewrite(text, sizeof text, &mask)) { printf("FAIL: the rewrite refused the text\n"); return bad + 1; }
    if (strstr(text, "input.a") || strstr(text, "ATTR") || !strstr(text, "SV_VertexID") || !strstr(text, "v[15] = rsx_fetch(15u, input.vid);") ||
        !strstr(text, "register(b2)") || !strstr(text, "register(t20)") || !strstr(text, "cbuffer VPConst")) { printf("FAIL: the rewritten text\n%s\n", text); bad++; }
    if (mask != 2u) { printf("FAIL: the program reads attribute 1 only, the rewrite says %04X\n", mask); bad++; }
    /* a text that is cut off, one without the inputs, a buffer that is too small: refused */
    if (rsx_vp_decompile((const u8*)prog, sizeof prog, small, sizeof small) != 4 || rsx_gvf_rewrite(small, strlen(small) + 1024, NULL)) { printf("FAIL: rewritten in too small a buffer\n"); bad++; }
    { char none[] = "float4 main() : SV_Position { return 0; }\n"; if (rsx_gvf_rewrite(none, sizeof none + 8192, NULL)) { printf("FAIL: a text without inputs was rewritten\n"); bad++; } }
    if (out_path) {
        FILE* f = fopen(out_path, "w"); if (f) { fputs(text, f); fclose(f); } else { printf("FAIL: cannot write %s\n", out_path); bad++; }
        /* and one whose result depends on every attribute, so that no compiler drops the fetch: <name>.all.hlsl */
        char all[600]; snprintf(all, sizeof all, "%s.all.hlsl", out_path);
        if ((f = fopen(all, "w")) != NULL) {
            fputs(rsx_gvf_hlsl, f); fputs("float4 main(VSInput input) : SV_Position {\n  float4 s = 0;\n", f);
            for (int k = 0; k < 16; k++) fprintf(f, "  s += rsx_fetch(%uu, input.vid);\n", k);
            fputs("  return s; }\n", f); fclose(f);
        }
    }
    return bad;
}

int main(int argc, char** argv)
{
    static rsx_state st; static u8 ring[RING], kept[RING];
    vm_base = (uint8_t*)malloc(LOCAL + PAGES * MB + 64);
    if (!vm_base) return 2;
    for (u32 i = 0; i < LOCAL + PAGES * MB + 64; i += 4) { const u32 v = rnd() ^ rnd() << 16; memcpy(vm_base + i, &v, 4); }
    for (u32 i = 0; i < sizeof inl; i++) inl[i] = (u8)rnd();
    for (u32 i = 0; i < PAGES; i++) page_at[i] = LOCAL + ((i * 5 + 3) % PAGES) * MB;
    u64 values = 0; u32 bad = 0, done = 0, refused = 0, inlined = 0, freq = 0, halves = 0, shared = 0, joined = 0, crossed = 0, off = 0;
    for (u32 n = 0; n < 20000; n++) {
        memset(&st, 0, sizeof st);
        const int in = rnd() % 4 == 0; int hard = 0; u32 at = 0;
        const u32 mask = rnd() & 0xFFFFu | 1u, count = 1 + rnd() % MAXV, first = rnd() % 300, lo = first, hi = first + count - 1u;
        st.inline_active = in; st.inline_buf = inl;
        /* some draws have their attributes interleaved in one array, as models do */
        const int packed = !in && rnd() % 3 == 0; const u32 pstride = 4 * (4 + rnd() % 12), pbase = rnd() % (LOCAL - 65536) & ~3u; u32 pat = 0;
        for (u32 i = 0; i < 16; i++) {
            rsx_vertex_attrib* a = &st.vertex_attribs[i];
            for (u32 k = 0; k < 4; k++) { const u32 v = rnd(); memcpy(&st.vertex_data4f[i][k], &v, 4); }
            a->type = rnd() % 40 == 0 ? 0 : 1 + rnd() % 7; a->size = in && rnd() % 4 == 0 ? 0 : rnd() % 5; a->enabled = rnd() % 4 != 0;
            a->stride = rnd() % 16 == 0 ? 0 : 4 * (1 + rnd() % 12);
            a->frequency = rnd() % 20 == 0 ? 2 + rnd() % 5 : 0;
            if (rnd() % 30 == 0) st.frequency_divider_op |= 1u << i, a->frequency = 2 + rnd() % 40;
            const int main_mem = rnd() % 2;
            a->offset = main_mem ? 0x80000000u | (rnd() % 3 == 0 ? (1 + rnd() % 6) * MB - rnd() % 4096 * 4 : rnd() % (7 * MB - 65536)) : rnd() % (LOCAL - 65536);
            if (packed && pat + 16 <= pstride && rnd() % 3) { a->offset = pbase + pat; a->stride = pstride; a->frequency = 0; st.frequency_divider_op &= ~(1u << i); pat += 4 * (1 + rnd() % 4); }
            /* an array in main memory at the number one in video memory has, with its stride: they are not one group */
            else if (i && rnd() % 8 == 0 && !(a[-1].offset & 0x80000000u) && a[-1].stride >= 20 && a[-1].enabled && !a[-1].frequency) {
                a->offset = 0x80000000u | (a[-1].offset + 4u); a->stride = a[-1].stride; a->frequency = 0; a->enabled = 1; st.frequency_divider_op &= ~(1u << i);
            }
            st.inline_attr_off[i] = at; if (in && a->size) at += 16;
            if (!(mask >> i & 1u)) continue;
            const int read = in ? a->size != 0 : a->enabled && a->stride;
            if (read && a->type == 0) hard = 1;
        }
        st.inline_stride = at ? at : 16;
        rsx_fetch_plan p; rsx_fetch_plan_prepare(&p, &st, mask);
        rsx_gvf_lines L;
        const int did = rsx_gvf_plan(&L, &p, &st);
        if (did == hard) { if (bad++ < 8) printf("FAIL: draw %u, %s\n", n, did ? "lines for a type the shader cannot read" : "refused without need"); continue; }
        if (!did) { refused++; continue; }
        if (off > RING - 512 * 1024) off = 0;
        for (int q = 0; q < L.ng; q++) {
            u32 more; const u32 ef = rsx_gvf_span(&L.g[q], lo, hi, &more), src0 = L.g[q].minb + ef * L.g[q].stride;
            const u32 to = ((off + 3u) & ~3u) + (src0 & 3u);
            copy_group(ring, &L.g[q], lo, hi, to);
            off = to + L.g[q].bytes;
            if (L.g[q].div || L.g[q].mod) freq++;
        }
        if (L.ng < __builtin_popcount(L.used)) shared++;
        rsx_gvf_place(&L, NULL, L.fa);
        /* the same bytes kept elsewhere, each group a whole number of words on */
        u32 gdst[16], goff = 768u + (rnd() % 1000u) * 256u, rfa[16][4]; memcpy(rfa, L.fa, sizeof rfa);
        for (int q = 0; q < L.ng; q++) { gdst[q] = goff + (L.g[q].at & 3u); memcpy(kept + gdst[q], ring + L.g[q].at, L.g[q].bytes); goff += (L.g[q].bytes + 31u) & ~3u; }
        rsx_gvf_place(&L, gdst, rfa);
        for (u32 v = lo; v <= hi; v++) {
            float want[16][4], got[4], again[4]; memset(want, 0xCD, sizeof want);
            rsx_fetch_plan_vertex(&p, v, want);
            for (u32 j = 0; j < p.count; j++) {
                const u32 k = p.a[j].index;
                if (p.a[j].kind > RSX_FETCH_KIND_CONST && across(&p.a[j], &st.vertex_attribs[k], v)) { crossed++; continue; }
                rsx_gvf_emul(ring, RING, L.fa[k], L.fd[k], v, got);
                rsx_gvf_emul(kept, RING, rfa[k], L.fd[k], v, again);
                for (int c = 0; c < 4; c++) {
                    values++;
                    if (memcmp(&got[c], &want[k][c], 4)) {
                        if (small_half(&st.vertex_attribs[k], got[c], want[k][c])) halves++;
                        else if (bad++ < 8) printf("FAIL: draw %u vertex %u attribute %u part %d: %g, the converter has %g (type %u size %u, line %08X %u %06X %u)\n", n, v, k, c,
                                                   (double)got[c], (double)want[k][c], st.vertex_attribs[k].type, st.vertex_attribs[k].size, L.fa[k][0], L.fa[k][1], L.fa[k][2], L.fa[k][3]);
                    }
                    if (memcmp(&got[c], &again[c], 4) && bad++ < 8) printf("FAIL: draw %u vertex %u attribute %u: the kept copy decodes differently\n", n, v, k);
                }
            }
        }
        done++; inlined += in;
        /* A second draw of the same array, added to this one's record: its vertices through this record's lines. */
        if (L.ng == 1 && !L.g[0].div && !L.g[0].mod) {
            const u32 lo2 = rnd() % 300, hi2 = lo2 + rnd() % MAXV; rsx_gvf_lines M = L; long long shift;
            u32 more; const u32 ef = rsx_gvf_span(&M.g[0], lo2, hi2, &more);
            const long long base = (long long)L.g[0].at - (long long)L.g[0].ef * L.g[0].stride;
            const u32 to = rsx_gvf_continue(base, off, M.g[0].stride, ef, &shift);
            copy_group(ring, &M.g[0], lo2, hi2, to); off = to + M.g[0].bytes;
            if ((long long)lo2 + shift < 0) { if (bad++ < 8) printf("FAIL: draw %u: a later draw lies before its record's array\n", n); continue; }
            for (u32 v = lo2; v <= hi2; v++) {
                float want[16][4], got[4]; memset(want, 0xCD, sizeof want);
                rsx_fetch_plan_vertex(&p, v, want);
                for (u32 j = 0; j < p.count; j++) {
                    const u32 k = p.a[j].index;
                    if (p.a[j].kind > RSX_FETCH_KIND_CONST && across(&p.a[j], &st.vertex_attribs[k], v)) continue;
                    rsx_gvf_emul(ring, RING, L.fa[k], L.fd[k], (u32)((long long)v + shift), got);
                    for (int c = 0; c < 4; c++)
                        if (memcmp(&got[c], &want[k][c], 4) && !small_half(&st.vertex_attribs[k], got[c], want[k][c]) && bad++ < 8)
                            printf("FAIL: draw %u, joined draw, vertex %u attribute %u part %d: %g, the converter has %g\n", n, v, k, c, (double)got[c], (double)want[k][c]);
                }
            }
            joined++;
        }
    }
    /* the half floats one by one: all 65536 */
    u32 hbad = 0;
    for (u32 h = 0; h < 65536u; h++) {
        const u8 be[2] = { (u8)(h >> 8), (u8)h }; const float c = rsx_rd_half_be(be), g = rsx_gvf_half(h);
        const int tiny = !(h & 0x7C00u) && (h & 0x3FFu);
        if (tiny ? !(c == 0.0f && g != 0.0f && (g < 0.0f) == (h >> 15) && g > -6.2e-5f && g < 6.2e-5f) : memcmp(&c, &g, 4) != 0) hbad++;
    }
    if (hbad) { printf("FAIL: %u of 65536 half floats\n", hbad); bad++; }
    const int rw = rewrite_check(argc > 1 ? argv[1] : NULL);
    printf("test_rsx_gpu_fetch: %llu values of %u draws (%u inline, %u groups with a frequency, %u with interleaved attributes, %u joined to the one before), "
           "%u refused, %u small half floats, %u elements across a page left out, %u failures\n", (unsigned long long)values, done, inlined, freq, shared, joined, refused, halves, crossed, bad + (u32)rw);
    return bad || rw || done < 10000 || inlined < 1000 || refused < 500 || freq < 1000 || shared < 1000 || joined < 300;
}
