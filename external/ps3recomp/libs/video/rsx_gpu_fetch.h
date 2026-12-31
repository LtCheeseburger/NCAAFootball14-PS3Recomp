/*
 * ps3recomp - RSX vertices decoded by the vertex shader
 *
 * A backend that converts every vertex of every draw on the CPU spends most of
 * a frame there. Here is the other way, in the parts that do not depend on a
 * graphics API: the guest's own vertex bytes go into a buffer as they are, and
 * the vertex shader finds an attribute's bytes through one "line" for each of
 * the 16 attributes and decodes them (rsx_gvf_hlsl, the model of it in
 * rsx_gvf_emul).
 *
 *   line[k] = { where element 0 would lie in the buffer, stride,
 *               type | size << 8 | mode << 16, frequency }
 *   mode 0: element = vertex number, 1: vertex number / frequency,
 *        2: vertex number % frequency. Type 0xFF: no array, the attribute is
 *   the constant fd[k].
 *
 * The first field counts in bytes from the start of the buffer and wraps
 * (two's complement), as a draw that begins at vertex 5000 has only the bytes
 * of its own vertices in the buffer.
 *
 * It needs no more of the shader model than vs_5_0: a raw buffer
 * (ByteAddressBuffer) and integer arithmetic. After the work of another port
 * of NCAA Football 14 (its patches 0123 and 0124); used by
 * rsx_d3d12_backend.c, tested by tests/test_rsx_gpu_fetch.c.
 */
#ifndef PS3RECOMP_RSX_GPU_FETCH_H
#define PS3RECOMP_RSX_GPU_FETCH_H

#include "rsx_vertex_fetch.h"
#include <string.h>

#define RSX_GVF_LINES_BYTES 528u    /* fa[16], fdef[16], flim: what the shader's constant buffer holds */

static const char rsx_gvf_hlsl[] =
    "struct VSInput { uint vid:SV_VertexID; };\n"
    /* fa[k]: x = the byte in rsx_vraw where element 0 would lie (two's complement), y = stride, z = type | size<<8 |
     * mode<<16 (mode 0 plain, 1 divide, 2 modulo; type 0xFF = no array), w = frequency. fdef[k]: the constant register
     * an attribute without an array reads. flim.x: the last byte address a read may start at. A buffer bound as a root
     * SRV has NO bounds checking: a stray address (a garbage index, a primitive-restart 0xFFFF) read past it
     * page-faulted the GPU and removed the device. */
    "cbuffer VtxFetch : register(b2) { uint4 fa[16]; float4 fdef[16]; uint4 flim; };\n"
    "ByteAddressBuffer rsx_vraw : register(t20);\n"
    "uint rsx_sw(uint x) { return (x >> 24) | ((x >> 8) & 0xFF00u) | ((x << 8) & 0xFF0000u) | (x << 24); }\n"
    "float4 rsx_fetch(uint k, uint vid) {\n"
    "  uint4 d = fa[k];\n"
    "  uint type = d.z & 0xFFu, size = (d.z >> 8) & 0xFFu, mode = (d.z >> 16) & 3u;\n"
    "  if (type == 0xFFu) return fdef[k];\n"
    "  uint ei = vid; uint f = max(d.w, 1u);\n"
    "  if (mode == 1u) ei = vid / f; else if (mode == 2u) ei = vid % f;\n"
    "  uint a = d.x + ei * d.y;\n"
    "  uint b = min(a & ~3u, flim.x); uint s = (a & 3u) * 8u;\n"
    "  uint4 q = rsx_vraw.Load4(b);\n"
    "  if (s != 0u) { uint t = rsx_vraw.Load(b + 16u); q = (q >> s) | (uint4(q.yzw, t) << (32u - s)); }\n"
    "  float4 v;\n"
    "  if (type == 2u) v = asfloat(uint4(rsx_sw(q.x), rsx_sw(q.y), rsx_sw(q.z), rsx_sw(q.w)));\n"
    "  else if (type == 6u) { uint w = rsx_sw(q.x);\n"
    "    int x = ((int)(w << 21)) >> 21; int y = ((int)((w >> 11) << 21)) >> 21; int z = ((int)((w >> 22) << 22)) >> 22;\n"
    "    return float4(x / 1023.0, y / 1023.0, z / 511.0, 1.0); }\n"
    "  else if (type == 4u || type == 7u) {\n"
    "    v = float4((float)(q.x & 0xFFu), (float)((q.x >> 8) & 0xFFu), (float)((q.x >> 16) & 0xFFu), (float)(q.x >> 24));\n"
    "    if (type == 4u) v = v / 255.0; }\n"
    "  else { uint4 h = uint4(q.x & 0xFFFFu, q.x >> 16, q.y & 0xFFFFu, q.y >> 16); h = ((h & 0xFFu) << 8) | (h >> 8);\n"
    "    if (type == 3u) v = f16tof32(h);\n"
    "    else { int4 sh = ((int4)(h << 16)) >> 16; v = float4((float)sh.x, (float)sh.y, (float)sh.z, (float)sh.w); if (type == 1u) v = v / 32767.0; } }\n"
    "  if (size < 4u) v.w = 1.0; if (size < 3u) v.z = 0.0; if (size < 2u) v.y = 0.0;\n"
    "  return v; }\n";

/* Rewrite a decompiled vertex shader (rsx_vp_decompile: 16 float4 ATTR inputs) to fetch its attributes itself.
 * 0 when the source does not have the expected shape or `cap` is too small; the text is then not to be used.
 * *inmask (may be NULL): the attributes the program reads. Touches nothing but its arguments. */
static inline int rsx_gvf_rewrite(char* hlsl, size_t cap, u32* inmask)
{
    char* a = strstr(hlsl, "struct VSInput {");
    char* ae = a ? strstr(a, "};\n") : NULL;
    if (!a || !ae) return 0;
    ae += 3;
    const size_t gl = sizeof rsx_gvf_hlsl - 1, len = strlen(hlsl);
    if (len - (size_t)(ae - a) + gl + 256 >= cap) return 0;
    memmove(a + gl, ae, strlen(ae) + 1);
    memcpy(a, rsx_gvf_hlsl, gl);
    char* b = strstr(hlsl, "    v[0]=input.a0;");
    char* be = b ? strstr(b, "v[15]=input.a15;\n") : NULL;
    if (!b || !be) return 0;
    be += strlen("v[15]=input.a15;\n");
    if (inmask) {                /* v[k] anywhere after the lines that load them */
        u32 m = 0;
        for (const char* q = be; (q = strstr(q, "v[")) != NULL; q += 2) {
            const char pc = q[-1];
            if ((pc >= 'a' && pc <= 'z') || (pc >= 'A' && pc <= 'Z') || (pc >= '0' && pc <= '9') || pc == '_') continue;
            int k = 0, nd = 0; const char* dg = q + 2;
            while (*dg >= '0' && *dg <= '9' && nd < 3) { k = k * 10 + (*dg - '0'); dg++; nd++; }
            if (nd && *dg == ']' && k < 16) m |= 1u << k;
        }
        *inmask = m;
    }
    /* 16 explicit fetches: an [unroll] loop over them is "too large to unroll"
     * for fxc on bigger programs (X3511). */
    static const char loop[] =
        "    v[0] = rsx_fetch(0u, input.vid); v[1] = rsx_fetch(1u, input.vid); v[2] = rsx_fetch(2u, input.vid); v[3] = rsx_fetch(3u, input.vid);\n"
        "    v[4] = rsx_fetch(4u, input.vid); v[5] = rsx_fetch(5u, input.vid); v[6] = rsx_fetch(6u, input.vid); v[7] = rsx_fetch(7u, input.vid);\n"
        "    v[8] = rsx_fetch(8u, input.vid); v[9] = rsx_fetch(9u, input.vid); v[10] = rsx_fetch(10u, input.vid); v[11] = rsx_fetch(11u, input.vid);\n"
        "    v[12] = rsx_fetch(12u, input.vid); v[13] = rsx_fetch(13u, input.vid); v[14] = rsx_fetch(14u, input.vid); v[15] = rsx_fetch(15u, input.vid);\n";
    const size_t ll = sizeof loop - 1;
    memmove(b + ll, be, strlen(be) + 1);
    memcpy(b, loop, ll);
    return strstr(hlsl, "input.a") == NULL;
}

/* Attributes that lie interleaved in one array are one group: their bytes are copied once. */
typedef struct rsx_gvf_group {
    u32 space;          /* where its bytes are: 0 video memory (minb is an address), 1 main memory (an RSX offset), 2 the draw's inline vertices */
    u32 stride, div, mod;
    u32 minb, maxe;     /* element 0 of the group: from its first attribute's first byte to its last one's end */
    u32 at, ef, bytes;  /* for the caller: where it put the bytes of elements ef and up, and how many */
} rsx_gvf_group;
typedef struct rsx_gvf_lines {
    u32 fa[16][4]; float fd[16][4];     /* as the shader reads them */
    rsx_gvf_group g[16]; int ng;
    u8 ag[16]; u32 ab[16];              /* of each attribute with an array: its group, and where its element 0 is */
    u32 used;                           /* the attributes with an array, a bit each */
} rsx_gvf_lines;

/* A draw's lines from its fetch plan: everything but where the bytes will lie (fa[k][0], see rsx_gvf_place).
 * 0: the plan has an attribute that the shader cannot read; the draw is to be converted on the CPU. */
static inline int rsx_gvf_plan(rsx_gvf_lines* L, const rsx_fetch_plan* plan, const rsx_state* st)
{
    for (int k = 0; k < 16; k++) { L->fa[k][0] = 0; L->fa[k][1] = 0; L->fa[k][2] = 0xFFu; L->fa[k][3] = 0; memcpy(L->fd[k], st->vertex_data4f[k], 16); }
    L->ng = 0; L->used = 0;
    for (u32 j = 0; j < plan->count; j++) {
        const rsx_fetch_plan_attr* p = &plan->a[j]; const u32 k = p->index;
        if (p->kind == RSX_FETCH_KIND_SLOW) return 0;
        if (p->kind == RSX_FETCH_KIND_CONST) { memcpy(L->fd[k], p->value, 16); continue; }
        const rsx_vertex_attrib* a = &st->vertex_attribs[k];
        const u32 n = (a->size == 0 || a->size > 4) ? 4u : a->size, ty = a->type & 0xFFu;
        const u32 eb = ty == 2u ? 4u * n : (ty == 4u || ty == 7u) ? n : ty == 6u ? 4u : 2u * n;    /* bytes of one element */
        const u32 space = p->inl ? 2u : p->main ? 1u : 0u;
        if (!p->stride || ty < 1u || ty > 7u) return 0;
        int gi = -1;
        for (int q = 0; q < L->ng; q++) {
            rsx_gvf_group* g = &L->g[q];
            if (g->space != space || g->stride != p->stride || g->div != p->divide || g->mod != p->modulo) continue;
            const u32 mn = p->base < g->minb ? p->base : g->minb, mx = p->base + eb > g->maxe ? p->base + eb : g->maxe;
            if (mx - mn <= p->stride) { g->minb = mn; g->maxe = mx; gi = q; break; }
        }
        if (gi < 0) {
            gi = L->ng++;
            rsx_gvf_group* g = &L->g[gi];
            g->space = space; g->stride = p->stride; g->div = p->divide; g->mod = p->modulo;
            g->minb = p->base; g->maxe = p->base + eb; g->at = g->ef = g->bytes = 0;
        }
        L->ag[k] = (u8)gi; L->ab[k] = p->base; L->used |= 1u << k;
        L->fa[k][1] = p->stride;
        L->fa[k][2] = ty | (n << 8) | ((p->divide ? 1u : p->modulo ? 2u : 0u) << 16);
        L->fa[k][3] = p->divide ? p->divide : p->modulo;
    }
    return 1;
}
/* The elements of a group that vertices lo..hi read: the first one, and how many follow it. Their bytes are
 * `more` * stride + (maxe - minb), from minb + first * stride on. */
static inline u32 rsx_gvf_span(const rsx_gvf_group* g, u32 lo, u32 hi, u32* more)
{
    if (g->div) { *more = hi / g->div - lo / g->div; return lo / g->div; }
    if (g->mod) {
        const u32 x = lo % g->mod, y = hi % g->mod;
        if (hi - lo >= g->mod || y < x) { *more = g->mod - 1u; return 0; }
        *more = y - x; return x;
    }
    *more = hi - lo; return lo;
}
/* Each group's bytes, from element g[q].ef on, were put at g[q].at of a buffer: where the lines of the attributes
 * point in it. `at` may be given as other places for the same bytes (a kept copy): NULL takes g[q].at. */
static inline void rsx_gvf_place(const rsx_gvf_lines* L, const u32* at, u32 (*fa)[4])
{
    for (u32 m = L->used; m; m &= m - 1) {
        const u32 k = (u32)__builtin_ctz(m); const rsx_gvf_group* g = &L->g[L->ag[k]];
        fa[k][0] = (at ? at[L->ag[k]] : g->at) + (L->ab[k] - g->minb) - g->ef * g->stride;
    }
}
/* A draw whose one array has the layout of the record before it can be drawn by that record: its bytes then go where
 * that record's array would have them, a whole number of strides from its element 0. `base`: where element 0 of that
 * array lies in the buffer (may be below 0); `off`: the buffer's first free byte; `ef`: the first element the new draw
 * reads. Returns the place for that element's bytes; *shift is what the new draw's vertex numbers move by. */
static inline u32 rsx_gvf_continue(long long base, u32 off, u32 stride, u32 ef, long long* shift)
{
    long long r = (base - (long long)off) % (long long)stride;
    if (r < 0) r += stride;
    const u32 at = off + (u32)r;
    *shift = ((long long)at - (long long)ef * stride - base) / (long long)stride;
    return at;
}

/* What f16tof32 gives: a value below the smallest normal one stays what it is (rsx_rd_half_be makes it 0). */
static inline float rsx_gvf_half(u32 h)
{
    const u32 sg = (h & 0x8000u) << 16, e = (h >> 10) & 31u, m = h & 0x3FFu; u32 x; float r;
    if (e == 0) { r = (float)m * (1.0f / 16777216.0f); memcpy(&x, &r, 4); x |= sg; }
    else if (e == 31u) x = sg | 0x7F800000u | (m << 13);
    else x = sg | ((e + 112u) << 23) | (m << 13);
    memcpy(&r, &x, 4); return r;
}
static inline u32 rsx_gvf_ld(const u8* raw, u32 size, u32 a) { u32 x = 0; if ((u64)a + 4u <= size) memcpy(&x, raw + a, 4); return x; }
/* What rsx_fetch in the shader gives for the line d and vertex vid, from a buffer of `size` bytes. */
static inline void rsx_gvf_emul(const u8* raw, u32 size, const u32* d, const float* def, u32 vid, float* o)
{
    const u32 type = d[2] & 0xFFu, n = (d[2] >> 8) & 0xFFu, mode = (d[2] >> 16) & 3u;
    memcpy(o, def, 16);
    if (type == 0xFFu) return;
    u32 ei = vid; const u32 f = d[3] ? d[3] : 1u;
    if (mode == 1u) ei = vid / f; else if (mode == 2u) ei = vid % f;
    const u32 a = d[0] + ei * d[1];
    if (type == 6u) {
        const u32 w = __builtin_bswap32(rsx_gvf_ld(raw, size, a));
        o[0] = (float)((int)(w << 21) >> 21) / 1023.0f; o[1] = (float)((int)((w >> 11) << 21) >> 21) / 1023.0f;
        o[2] = (float)((int)((w >> 22) << 22) >> 22) / 511.0f; o[3] = 1.0f;
        return;
    }
    o[0] = o[1] = o[2] = o[3] = 0.0f;       /* the shader's v starts from the bytes, not from the constant */
    for (u32 c = 0; c < 4u && c < n; c++) {
        const u32 w16 = rsx_gvf_ld(raw, size, a + c * 2u), be16 = ((w16 & 0xFFu) << 8) | ((w16 >> 8) & 0xFFu);
        float r;
        if (type == 3u) r = rsx_gvf_half(be16);
        else if (type == 4u) r = (float)(rsx_gvf_ld(raw, size, a + c) & 0xFFu) / 255.0f;
        else if (type == 7u) r = (float)(rsx_gvf_ld(raw, size, a + c) & 0xFFu);
        else if (type == 1u) r = (float)(short)be16 / 32767.0f;
        else if (type == 5u) r = (float)(short)be16;
        else { const u32 x = __builtin_bswap32(rsx_gvf_ld(raw, size, a + c * 4u)); memcpy(&r, &x, 4); }
        o[c] = r;
    }
    if (n < 4u) o[3] = 1.0f;
    if (n < 3u) o[2] = 0.0f;
    if (n < 2u) o[1] = 0.0f;
}

#endif /* PS3RECOMP_RSX_GPU_FETCH_H */
