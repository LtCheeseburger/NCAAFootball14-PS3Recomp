/*
 * ps3recomp - RSX guest vertex fetch (see rsx_vertex_fetch.h)
 */
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#include "rsx_vertex_fetch.h"
#include "rsx_vertex_formats.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

float rsx_rd_bef(const u8* p)
{
    u32 w; memcpy(&w, p, 4);
    w = ((w >> 24) & 0xFFu) | ((w >> 8) & 0xFF00u) |
        ((w << 8) & 0xFF0000u) | ((w << 24) & 0xFF000000u);
    float f; memcpy(&f, &w, 4); return f;
}

float rsx_rd_half_be(const u8* p)
{
    u16 h = (u16)((p[0] << 8) | p[1]);
    u32 sgn = (h >> 15) & 1u, exp = (h >> 10) & 0x1Fu, man = h & 0x3FFu, f;
    if (exp == 0)        f = sgn << 31;
    else if (exp == 31)  f = (sgn << 31) | 0x7F800000u | (man << 13);
    else                 f = (sgn << 31) | ((exp - 15u + 127u) << 23) | (man << 13);
    float o; memcpy(&o, &f, 4); return o;
}

void rsx_fetch_attrib(const rsx_state* st, int idx, u32 vi, float out[4])
{
    /* A disabled attribute array feeds the CONSTANT vertex attribute register
     * (NV4097_SET_VERTEX_DATA4F_M), not zero -- same rule as glColor4f with
     * the colour array off. Defaulting these to black multiplied Rubber
     * Ducky's duck texture away in the fragment program. Components the array
     * does not supply (size < 4) keep the register's value too. */
    out[0] = st->vertex_data4f[idx][0];
    out[1] = st->vertex_data4f[idx][1];
    out[2] = st->vertex_data4f[idx][2];
    out[3] = st->vertex_data4f[idx][3];

    const rsx_vertex_attrib* a = &st->vertex_attribs[idx];
    /* NV4097_INLINE_ARRAY draw: the attribute comes from the inline vertex
     * stream (interleaved, enabled attributes in index order), not memory. */
    const u8* p;
    if (st->inline_active) {
        if (!a->size || !st->inline_buf) return;
        p = st->inline_buf + (size_t)vi * st->inline_stride + st->inline_attr_off[idx];
        goto decode;
    }
    if (!a->enabled || a->stride == 0 || !vm_base) return;

    /* Vertex frequency divisor (instancing). An ordinary array
     * (rsx_vertex_freq_plain: freq 0, or 1 with DIVIDE) is per-vertex.
     * Otherwise the element index is either vertex/freq (DIVIDE: per-instance
     * data advances once per freq verts) or vertex%freq (MODULO: a mesh
     * repeats every freq verts). NV4097_SET_FREQUENCY_DIVIDER_OPERATION's
     * per-attribute bit selects MODULO. DeferredShading's cube rings need
     * this: the shared cube mesh is MODULO, the per-instance transform in
     * attrib9 is DIVIDE -- without it attrib9 advanced every vertex and the
     * instanced cubes drew with garbage transforms (only the baseplate,
     * which isn't instanced, survived). */
    u32 ei = vi;
    if (!rsx_vertex_freq_plain(a->frequency,
                               (st->frequency_divider_op >> idx) & 1u)) {
        static int nofreq = -1;                 /* VP_NOFREQ: instancing kill-switch */
        if (nofreq < 0) nofreq = getenv("VP_NOFREQ") ? 1 : 0;
        if (!nofreq)
            ei = (st->frequency_divider_op & (1u << idx))
                     ? (vi % a->frequency)      /* MODULO: repeat mesh */
                     : (vi / a->frequency);     /* DIVIDE: per-instance */
    }

    /* Bit 31 of the vertex-array OFFSET selects the context DMA: 0 = LOCAL
     * (VRAM), 1 = MAIN (IO-mapped system memory). Resolve LOCAL as local --
     * routing it through cellGcmResolveOffset lets the IO table win for any
     * offset whose page the IO region also covers. One title's vertex arrays
     * sit at offsets like 0x4480, shadowed by its 1MB IO window at 0x11100000:
     * the array was uploaded to VRAM 0xC0004480 but resolved to main
     * 0x11104480, which is empty -- so every INDEXED mesh fetched zeros and
     * collapsed to the origin, while non-indexed geometry whose arrays lie
     * outside the shadowed pages drew fine. */
    u32 off = (a->offset & 0x7FFFFFFFu) + ei * a->stride;
    p = vm_base + ((a->offset & 0x80000000u)
        ? cellGcmResolveLocated(0, off)   /* MAIN:  IO offset table          */
        : cellGcmResolveLocated(1, off)); /* LOCAL: VRAM, never the IO table */

decode:;
    u32 n = a->size ? a->size : 4; if (n > 4) n = 4;
    switch (a->type) {
    case 2: /* CELL_GCM_VERTEX_F: float32 BE */
        for (u32 k = 0; k < n; k++) out[k] = rsx_rd_bef(p + k * 4);
        break;
    case 3: /* SF: half float BE */
        for (u32 k = 0; k < n; k++) out[k] = rsx_rd_half_be(p + k * 2);
        break;
    case 4: /* UB: u8 normalized [0,1] */
        for (u32 k = 0; k < n; k++) out[k] = p[k] / 255.0f;
        break;
    case 1: /* S1: s16 normalized [-1,1] */
        for (u32 k = 0; k < n; k++) {
            s16 s = (s16)((p[k*2] << 8) | p[k*2+1]);
            out[k] = (float)s / 32767.0f;
        }
        break;
    case 5: /* S32K: s16 integer */
        for (u32 k = 0; k < n; k++)
            out[k] = (float)(s16)((p[k*2] << 8) | p[k*2+1]);
        break;
    case 6: /* CMP: one big-endian word, x and y signed 11 bits, z signed 10,
             * normalized. It fell to the float default, so a mesh with
             * compressed normals was lit from garbage. Same decode as
             * rsx_vertex_compact.c and rsx_live_draw.c. */
        {
            const u32 w = ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
            s32 x = (s32)(w & 0x7FF);          if (x & 0x400) x -= 0x800;
            s32 y = (s32)((w >> 11) & 0x7FF); if (y & 0x400) y -= 0x800;
            s32 z = (s32)((w >> 22) & 0x3FF); if (z & 0x200) z -= 0x400;
            out[0] = (float)x / 1023.0f;
            out[1] = (float)y / 1023.0f;
            out[2] = (float)z / 511.0f;
            /* CMP size 1 denotes one packed word, not a scalar.
             * Preserve all three decoded components during expansion. */
            n = 3;
            out[3] = 1.0f;
        }
        break;
    case 7: /* UB256: u8 unnormalized */
        for (u32 k = 0; k < n; k++) out[k] = (float)p[k];
        break;
    default:
        { static int t = -1; if (t < 0) t = getenv("VTX_TYPEDBG") ? 1 : 0;
          if (t) { static u32 seen = 0;
              if (!(seen & (1u << (a->type & 31)))) { seen |= 1u << (a->type & 31);
                  fprintf(stderr, "[VTXTYPE] UNHANDLED type=%u attr=%d size=%u stride=%u\n",
                          a->type, idx, a->size, a->stride); } } }
        for (u32 k = 0; k < n; k++) out[k] = rsx_rd_bef(p + k * 4);
        break;
    }

    /* When an attribute array is enabled with fewer than 4 components,
     * missing components expand according to standard graphics hardware rules:
     * missing y,z = 0.0, missing w = 1.0. A game may clear the constant
     * register vertex_data4f to all zeros; leaving w=0 on a 3-component position
     * array drops translation in the vertex shader and produces clip-space w=0,
     * which causes the hardware clipper to discard every vertex. */
    if (n < 4) out[3] = 1.0f;
    if (n < 3) out[2] = 0.0f;
    if (n < 2) out[1] = 0.0f;
}

/* ---- rsx_fetch_plan ---------------------------------------------------- */

#if defined(__SSE4_1__)
#include <smmintrin.h>

/* Component type in the high bits, component count - 1 in the low two. */
enum { RSX_FP_SLOW, RSX_FP_CONST, RSX_FP_CMP,
       RSX_FP_F = 4, RSX_FP_SF = 8, RSX_FP_UB = 12, RSX_FP_S1 = 16,
       RSX_FP_S32K = 20, RSX_FP_UB256 = 24 };
typedef char rsx_fetch_kinds_are_the_public_ones[(int)RSX_FP_SLOW == (int)RSX_FETCH_KIND_SLOW && (int)RSX_FP_CONST == (int)RSX_FETCH_KIND_CONST ? 1 : -1];

void rsx_fetch_plan_prepare(rsx_fetch_plan* plan, const rsx_state* st, u32 mask)
{
    plan->st = st; plan->mask = mask; plan->count = 0;
    for (u32 i = 0; i < 16; i++) {
        if (!(mask & (1u << i))) continue;
        rsx_fetch_plan_attr* p = &plan->a[plan->count++];
        const rsx_vertex_attrib* a = &st->vertex_attribs[i];
        p->index = (u8)i;
        p->kind = RSX_FP_SLOW;
        p->main = p->inl = 0;
        static int inl = -1;
        if (inl < 0) { const char* e = getenv("INLINE_PLAN"); inl = !(e && *e == '0'); }
        if (st->inline_active && !inl) continue;
        if (st->inline_active ? !a->size || !st->inline_buf : !a->enabled || a->stride == 0 || !vm_base) {
            p->kind = RSX_FP_CONST;
            memcpy(p->value, st->vertex_data4f[i], sizeof p->value);
            continue;
        }
        p->divide = p->modulo = 0;
        if (!st->inline_active && !rsx_vertex_freq_plain(a->frequency, (st->frequency_divider_op >> i) & 1u)) {
            static int nofreq = -1;
            if (nofreq < 0) nofreq = getenv("VP_NOFREQ") ? 1 : 0;
            if (nofreq) { /* every array per vertex */ }
            else if (st->frequency_divider_op & (1u << i)) p->modulo = a->frequency;
            else p->divide = a->frequency;
        }
        const u32 n = (a->size == 0 || a->size > 4) ? 4 : a->size;
        switch (a->type) {
        case 1: p->kind = (u8)(RSX_FP_S1    + n - 1); break;
        case 2: p->kind = (u8)(RSX_FP_F     + n - 1); break;
        case 3: p->kind = (u8)(RSX_FP_SF    + n - 1); break;
        case 4: p->kind = (u8)(RSX_FP_UB    + n - 1); break;
        case 5: p->kind = (u8)(RSX_FP_S32K  + n - 1); break;
        case 6: p->kind = RSX_FP_CMP; break;
        case 7: p->kind = (u8)(RSX_FP_UB256 + n - 1); break;
        default: continue;
        }
        if (st->inline_active) { p->inl = 1; p->stride = st->inline_stride; p->base = st->inline_attr_off[i]; continue; }
        p->stride = a->stride;
        p->main = (a->offset & 0x80000000u) != 0;
        p->base = a->offset & 0x7FFFFFFFu;
        if (p->main) p->page = 0xFFFFFFFFu;               /* nothing resolved yet */
        else p->base = cellGcmResolveLocated(1, p->base); /* linear over VRAM */
    }
}

/* n * bytes-per-component bytes, never one more: the array may end where the
 * mapped guest memory does. Missing components are zero bytes. */
static inline __m128i fp_load32(const u8* p, u32 n)
{
    switch (n) {
    case 4:  return _mm_loadu_si128((const __m128i*)p);
    case 3:  { u32 z; memcpy(&z, p + 8, 4);
               return _mm_insert_epi32(_mm_loadl_epi64((const __m128i*)p), (int)z, 2); }
    case 2:  return _mm_loadl_epi64((const __m128i*)p);
    default: { u32 x; memcpy(&x, p, 4); return _mm_cvtsi32_si128((int)x); }
    }
}
static inline __m128i fp_load16(const u8* p, u32 n)
{
    u32 x; u16 h;
    switch (n) {
    case 4:  return _mm_loadl_epi64((const __m128i*)p);
    case 3:  memcpy(&x, p, 4); memcpy(&h, p + 4, 2);
             return _mm_insert_epi16(_mm_cvtsi32_si128((int)x), h, 2);
    case 2:  memcpy(&x, p, 4); return _mm_cvtsi32_si128((int)x);
    default: memcpy(&h, p, 2); return _mm_cvtsi32_si128(h);
    }
}
static inline __m128i fp_load8(const u8* p, u32 n)
{
    u32 x = p[0];
    if (n == 4) memcpy(&x, p, 4);
    else { if (n > 1) x |= (u32)p[1] << 8; if (n > 2) x |= (u32)p[2] << 16; }
    return _mm_cvtsi32_si128((int)x);
}
/* Big-endian 16-bit components to 32-bit lanes, value in the HIGH half. */
static inline __m128i fp_be16_high(__m128i v)
{
    return _mm_shuffle_epi8(v, _mm_setr_epi8(-1, -1, 1, 0, -1, -1, 3, 2, -1, -1, 5, 4, -1, -1, 7, 6));
}
/* rsx_rd_half_be on four lanes: denormals become zero, infinity and NaN keep
 * their mantissa bits. */
static inline __m128 fp_half(__m128i high)
{
    const __m128i h    = _mm_srli_epi32(high, 16);
    const __m128i sign = _mm_and_si128(high, _mm_set1_epi32((int)0x80000000u));
    const __m128i em   = _mm_and_si128(h, _mm_set1_epi32(0x7FFF));
    const __m128i exp  = _mm_and_si128(h, _mm_set1_epi32(0x7C00));
    const __m128i zero = _mm_cmpeq_epi32(exp, _mm_setzero_si128());
    const __m128i inf  = _mm_cmpeq_epi32(exp, _mm_set1_epi32(0x7C00));
    __m128i f = _mm_add_epi32(_mm_slli_epi32(em, 13), _mm_set1_epi32(112 << 23));
    f = _mm_add_epi32(f, _mm_and_si128(inf, _mm_set1_epi32(112 << 23)));
    return _mm_castsi128_ps(_mm_or_si128(sign, _mm_andnot_si128(zero, f)));
}

/* Dispatch on the complete kind once. Constant widths keep exact-size loads
 * and the missing-w fixup out of the dynamic dispatch path. */
static inline __attribute__((always_inline)) void fp_unpack(float* o, const u8* p, u32 format, u32 n)
{
    const __m128 one = _mm_set1_ps(1.0f);
    __m128 v;
    switch (format) {
    case RSX_FP_F:
        v = _mm_castsi128_ps(_mm_shuffle_epi8(fp_load32(p, n),
            _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)));
        break;
    case RSX_FP_SF:
        v = fp_half(fp_be16_high(fp_load16(p, n)));
        break;
    case RSX_FP_UB:
        v = _mm_div_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(fp_load8(p, n))), _mm_set1_ps(255.0f));
        break;
    case RSX_FP_UB256:
        v = _mm_cvtepi32_ps(_mm_cvtepu8_epi32(fp_load8(p, n)));
        break;
    case RSX_FP_S1:
        v = _mm_div_ps(_mm_cvtepi32_ps(_mm_srai_epi32(fp_be16_high(fp_load16(p, n)), 16)),
                       _mm_set1_ps(32767.0f));
        break;
    case RSX_FP_S32K:
        v = _mm_cvtepi32_ps(_mm_srai_epi32(fp_be16_high(fp_load16(p, n)), 16));
        break;
    default: {           /* RSX_FP_CMP: signed 11, 11, 10 bits */
        u32 w; memcpy(&w, p, 4);
        w = (w >> 24) | ((w >> 8) & 0xFF00u) | ((w << 8) & 0xFF0000u) | (w << 24);
        const __m128i c = _mm_setr_epi32((s32)(w << 21) >> 21, (s32)(w << 10) >> 21, (s32)w >> 22, 0);
        v = _mm_div_ps(_mm_cvtepi32_ps(c), _mm_setr_ps(1023.0f, 1023.0f, 511.0f, 1.0f));
        _mm_storeu_ps(o, _mm_blend_ps(v, one, 8));
        return;
    }
    }
    /* Missing y and z are already +0; a missing w is 1. */
    _mm_storeu_ps(o, n < 4 ? _mm_blend_ps(v, one, 8) : v);
}

void rsx_fetch_plan_vertex(rsx_fetch_plan* plan, u32 vi, float (*out)[4])
{
    for (u32 k = 0; k < plan->count; k++) {
        rsx_fetch_plan_attr* a = &plan->a[k];
        float* o = out[a->index];
        if (a->kind == RSX_FP_CONST) { _mm_storeu_ps(o, _mm_loadu_ps(a->value)); continue; }
        if (a->kind == RSX_FP_SLOW) {
            float v[4];
            rsx_fetch_attrib(plan->st, a->index, vi, v);
            _mm_storeu_ps(o, _mm_loadu_ps(v));
            continue;
        }
        const u32 ei = a->divide ? vi / a->divide : a->modulo ? vi % a->modulo : vi;
        u32 ea = a->base + ei * a->stride;
        if (a->main) {       /* the IO table maps 1 MB pages */
            const u32 off = ea;
            if ((off >> 20) != a->page) {
                a->page = off >> 20;
                a->page_ea = cellGcmResolveLocated(0, off & 0xFFF00000u);
            }
            ea = a->page_ea + (off & 0xFFFFFu);
        }
        const u8* p = (a->inl ? plan->st->inline_buf : vm_base) + ea;
#define UNPACK_WIDTHS(fmt) \
        case fmt:     fp_unpack(o, p, fmt, 1); break; \
        case fmt + 1: fp_unpack(o, p, fmt, 2); break; \
        case fmt + 2: fp_unpack(o, p, fmt, 3); break; \
        case fmt + 3: fp_unpack(o, p, fmt, 4); break
        switch (a->kind) {
        UNPACK_WIDTHS(RSX_FP_F);
        UNPACK_WIDTHS(RSX_FP_SF);
        UNPACK_WIDTHS(RSX_FP_UB);
        UNPACK_WIDTHS(RSX_FP_UB256);
        UNPACK_WIDTHS(RSX_FP_S1);
        UNPACK_WIDTHS(RSX_FP_S32K);
        default: fp_unpack(o, p, RSX_FP_CMP, 4); break;
        }
#undef UNPACK_WIDTHS
    }
}

/* An attribute's format is the same for the whole draw: choose it once and convert that attribute for 16 vertices, into
 * memory of our own. Then the vertices are written in order, as `out` may be write-combined. */
int rsx_fetch_plan_run(rsx_fetch_plan* plan, u32 first, u32 count, float (*out)[4])
{
    enum { BLOCK = 16 };
    static _Alignas(64) float tmp[BLOCK * 16][4];
    for (u32 k = 0; k < plan->count; k++) {
        const rsx_fetch_plan_attr* a = &plan->a[k];
        if (a->kind == RSX_FP_SLOW || (a->kind != RSX_FP_CONST && (a->divide || a->modulo))) return 0;
    }
    for (u32 at = 0; at < count; at += BLOCK) {
        const u32 n = count - at < BLOCK ? count - at : BLOCK;
        for (u32 k = 0; k < plan->count; k++) {
            rsx_fetch_plan_attr* a = &plan->a[k];
            float (*o)[4] = &tmp[a->index];
            if (a->kind == RSX_FP_CONST) {
                const __m128 v = _mm_loadu_ps(a->value);
                for (u32 i = 0; i < n; i++) _mm_storeu_ps(o[i * 16], v);
                continue;
            }
            const u8* src[BLOCK]; const u8* const mem = a->inl ? plan->st->inline_buf : vm_base;
            u32 ea = a->base + (first + at) * a->stride;
            for (u32 i = 0; i < n; i++, ea += a->stride) {
                u32 x = ea;
                if (a->main) {
                    if ((x >> 20) != a->page) { a->page = x >> 20; a->page_ea = cellGcmResolveLocated(0, x & 0xFFF00000u); }
                    x = a->page_ea + (x & 0xFFFFFu);
                }
                src[i] = mem + x;
            }
#define RUN(kind_, fmt, w) case kind_: for (u32 i = 0; i < n; i++) fp_unpack(o[i * 16], src[i], fmt, w); break
#define RUN_WIDTHS(fmt) RUN(fmt, fmt, 1); RUN(fmt + 1, fmt, 2); RUN(fmt + 2, fmt, 3); RUN(fmt + 3, fmt, 4)
            switch (a->kind) {
            RUN_WIDTHS(RSX_FP_F);
            RUN_WIDTHS(RSX_FP_SF);
            RUN_WIDTHS(RSX_FP_UB);
            RUN_WIDTHS(RSX_FP_UB256);
            RUN_WIDTHS(RSX_FP_S1);
            RUN_WIDTHS(RSX_FP_S32K);
            default: for (u32 i = 0; i < n; i++) fp_unpack(o[i * 16], src[i], RSX_FP_CMP, 4); break;
            }
#undef RUN_WIDTHS
#undef RUN
        }
        for (u32 i = 0; i < n; i++)
            for (u32 k = 0; k < plan->count; k++) {
                const u32 x = i * 16 + plan->a[k].index;
                _mm_storeu_ps(out[at * 16 + x], _mm_load_ps(tmp[x]));
            }
    }
    return 1;
}

int rsx_fetch_plan_ranges(const rsx_fetch_plan* plan, u64 key[2], rsx_fetch_range out[16])
{
    static const u8 comp[8] = { 0, 2, 4, 2, 1, 2, 0, 1 };
    u32 desc[16 * 6]; u32 nd = 0; int n = 0;
    for (u32 k = 0; k < plan->count; k++) {
        const rsx_fetch_plan_attr* a = &plan->a[k];
        desc[nd++] = (u32)a->index << 8 | a->kind;
        if (a->kind == RSX_FP_CONST) { memcpy(&desc[nd], a->value, 16); nd += 4; continue; }
        if (a->kind == RSX_FP_SLOW || a->inl || a->main || !a->stride) return -1;
        desc[nd++] = a->base; desc[nd++] = a->stride; desc[nd++] = a->divide; desc[nd++] = a->modulo;
        const rsx_vertex_attrib* v = &plan->st->vertex_attribs[a->index];
        const u32 bytes = v->type == 6 ? 4u : comp[v->type & 7u] * ((v->size == 0 || v->size > 4) ? 4u : v->size);
        int r = 0;
        for (; r < n; r++) {                                  /* the same interleaved array? */
            if (out[r].stride != a->stride || out[r].divide != a->divide || out[r].modulo != a->modulo) continue;
            const u32 lo = a->base < out[r].ea ? a->base : out[r].ea;
            const u32 e0 = out[r].ea + out[r].bytes, e1 = a->base + bytes, hi = e0 > e1 ? e0 : e1;
            if (hi - lo <= a->stride) { out[r].ea = lo; out[r].bytes = hi - lo; break; }
        }
        if (r == n) { out[n].ea = a->base; out[n].stride = a->stride; out[n].bytes = bytes;
                      out[n].divide = a->divide; out[n].modulo = a->modulo; n++; }
    }
    key[0] = rsx_bytes_hash((const u8*)desc, nd * 4u, 0x2D358DCCAA6C78A5ull);
    key[1] = rsx_bytes_hash((const u8*)desc, nd * 4u, 0x8BB84B93962EACC9ull);
    return n;
}

#else  /* no SSE4.1: the same interface over rsx_fetch_attrib */

void rsx_fetch_plan_prepare(rsx_fetch_plan* plan, const rsx_state* st, u32 mask)
{
    plan->st = st; plan->mask = mask; plan->count = 0;
    for (u32 i = 0; i < 16; i++)
        if (mask & (1u << i)) { plan->a[plan->count].kind = RSX_FETCH_KIND_SLOW; plan->a[plan->count++].index = (u8)i; }     /* so that nobody takes it for an array it can read */
}
void rsx_fetch_plan_vertex(rsx_fetch_plan* plan, u32 vi, float (*out)[4])
{
    for (u32 k = 0; k < plan->count; k++)
        rsx_fetch_attrib(plan->st, plan->a[k].index, vi, out[plan->a[k].index]);
}
int rsx_fetch_plan_run(rsx_fetch_plan* plan, u32 first, u32 count, float (*out)[4])
{
    (void)plan; (void)first; (void)count; (void)out;
    return 0;
}
int rsx_fetch_plan_ranges(const rsx_fetch_plan* plan, u64 key[2], rsx_fetch_range out[16])
{
    (void)plan; (void)key; (void)out;
    return -1;
}
#endif

/* 64-bit hash of n bytes, 64 at a time in four lanes (wyhash's mixing step). */
static inline u64 mix64(u64 a, u64 b)
{
#if defined(_MSC_VER) && defined(_M_X64)
    u64 hi; const u64 lo = _umul128(a, b, &hi); return lo ^ hi;
#else
    const unsigned __int128 m = (unsigned __int128)a * b; return (u64)m ^ (u64)(m >> 64);
#endif
}
static inline u64 rd64(const u8* p) { u64 v; memcpy(&v, p, 8); return v; }
u64 rsx_bytes_hash(const u8* p, u64 n, u64 seed)
{
    const u64 s0 = 0x2D358DCCAA6C78A5ull, s1 = 0x8BB84B93962EACC9ull, s2 = 0x4B33A62ED433D4A3ull, s3 = 0x4D5A2DA51DE1AA47ull;
    const u64 len = n;
    u64 a = seed ^ s0, b = seed ^ s1, c = seed ^ s2, d = seed ^ s3;
    for (; n >= 64; n -= 64, p += 64) {
        a = mix64(rd64(p)      ^ s0, rd64(p + 8)  ^ a);
        b = mix64(rd64(p + 16) ^ s1, rd64(p + 24) ^ b);
        c = mix64(rd64(p + 32) ^ s2, rd64(p + 40) ^ c);
        d = mix64(rd64(p + 48) ^ s3, rd64(p + 56) ^ d);
    }
    for (; n >= 16; n -= 16, p += 16) a = mix64(rd64(p) ^ s1, rd64(p + 8) ^ a);
    if (n) { u8 t[16] = { 0 }; memcpy(t, p, (size_t)n); b = mix64(rd64(t) ^ s2, rd64(t + 8) ^ b); }
    return mix64(a ^ mix64(b ^ s0, c ^ s1), d ^ len ^ s3);
}
