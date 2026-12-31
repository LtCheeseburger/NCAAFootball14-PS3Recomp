/*
 * ps3recomp - RSX guest vertex fetch
 *
 * Reading a vertex out of guest memory is RSX semantics, not host-API
 * semantics: big-endian components, the NV4097 type encodings, the vertex
 * frequency divisor, and the context-DMA bit in the array offset. Nothing
 * about it is specific to D3D12, Metal or anything else.
 *
 * It nevertheless existed twice -- once in rsx_d3d12_backend.c and again in
 * rsx_metal_backend.m, whose header openly said "ported from the D3D12
 * backend's read_vp_vertex" -- and the two copies had already drifted apart in
 * two ways that matter:
 *
 *   - A DISABLED attribute array must feed the constant vertex attribute
 *     register (NV4097_SET_VERTEX_DATA4F_M), exactly like glColor4f with the
 *     colour array switched off. The D3D12 copy learned this the hard way
 *     (defaulting to black multiplied Rubber Ducky's duck texture away); the
 *     Metal copy substituted caller-supplied literals and never read the
 *     register at all.
 *
 *   - A LOCAL (VRAM) array offset must resolve as local. Routing it through
 *     cellGcmResolveOffset lets the IO table win for any offset whose page the
 *     IO window also covers, and the array silently reads from empty main
 *     memory. The D3D12 copy resolves LOCAL explicitly; the Metal copy did
 *     not, which is that bug still sitting there.
 *
 * So this is the D3D12 version, which is the one that has met real games,
 * lifted out to a single definition. A third backend that needs vertices calls
 * this rather than porting the logic a third time.
 */
#ifndef PS3RECOMP_RSX_VERTEX_FETCH_H
#define PS3RECOMP_RSX_VERTEX_FETCH_H

#include "rsx_commands.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Guest memory, and the RSX offset -> effective address resolvers.
 *
 * Declared here because every backend that reads guest data needs them, and
 * each one was otherwise carrying its own local `extern` block -- which is how
 * the Metal backend ended up with a use whose declaration lived inside a
 * duplicated fetch routine, and lost it when that duplicate was removed.
 *
 * location: 0 = MAIN (IO-mapped system memory), 1 = LOCAL (VRAM). Resolving
 * LOCAL through cellGcmResolveOffset instead lets the IO table shadow it; see
 * the note on rsx_fetch_attrib below. */
extern u8* vm_base;
u32 cellGcmResolveOffset(u32 offset);
u32 cellGcmResolveLocated(int location, u32 offset);

/* Big-endian scalar reads. Every component in a guest vertex array is stored
 * in the PS3's byte order, so these are the bottom of every fetch path. */
float rsx_rd_bef(const u8* p);      /* 4-byte IEEE float          */
float rsx_rd_half_be(const u8* p);  /* 2-byte IEEE half -> float  */

/* Fetch attribute `idx` (0..15) of vertex `vi` as a float4 into `out`.
 *
 * `out` is always fully written: when the attribute's array is disabled or
 * has a zero stride, it receives the constant vertex attribute register for
 * that slot, which is what the hardware feeds. Components the attribute does
 * not supply (size < 4) keep that register's value.
 *
 * Handles the frequency divisor (instancing) and resolves the array offset
 * through the correct context DMA. Reads guest memory; requires vm_base.
 */
void rsx_fetch_attrib(const rsx_state* st, int idx, u32 vi, float out[4]);

/* rsx_fetch_attrib for many vertices of one draw. _prepare reads each
 * attribute's array setup once: where it lives, its stride and its format.
 * _vertex then only computes addresses and converts, and gives exactly the
 * bytes rsx_fetch_attrib would. Unknown types still go through
 * rsx_fetch_attrib, and with INLINE_PLAN=0 inline arrays too.
 *
 * A plan is valid until the vertex state or the IO mapping changes; prepare
 * it again for every draw. */
enum { RSX_FETCH_KIND_SLOW = 0,     /* a type the plan leaves to rsx_fetch_attrib */
       RSX_FETCH_KIND_CONST = 1 };  /* no array: `value`                          */
typedef struct rsx_fetch_plan_attr {
    u8  index;          /* attribute register, 0..15                      */
    u8  kind;           /* the two above, or an array's format: RSX_FP_* in rsx_vertex_fetch.c */
    u8  inl;            /* 1 = among the draw's inline vertices: base is an offset into inline_buf */
    u8  main;           /* 1 = MAIN: ea/page below are a one-entry cache  */
    u32 base;           /* LOCAL: address of element 0; MAIN: its offset  */
    u32 stride;
    u32 divide, modulo; /* frequency divisor of an instanced array, or 0  */
    u32 page, page_ea;  /* MAIN: last 1 MB page resolved and its address  */
    float value[4];     /* constant register of a disabled array          */
} rsx_fetch_plan_attr;

typedef struct rsx_fetch_plan {
    const rsx_state* st;
    u32 mask, count;
    rsx_fetch_plan_attr a[16];
} rsx_fetch_plan;

void rsx_fetch_plan_prepare(rsx_fetch_plan* plan, const rsx_state* st, u32 mask);

/* Writes the plan's attributes of vertex `vi` to out[attribute]; the other
 * slots are left alone. Never reads `out`, which may be write-combined. */
void rsx_fetch_plan_vertex(rsx_fetch_plan* plan, u32 vi, float (*out)[4]);
/* `count` vertices in a row, out[v * 16 + attribute], the same bytes as _vertex. 0 = nothing written, this plan needs _vertex. */
int rsx_fetch_plan_run(rsx_fetch_plan* plan, u32 first, u32 count, float (*out)[4]);

/* The guest bytes behind a plan: vertex v reads `bytes` bytes at ea + e * stride of every range, where the element
 * e is v, v / divide or v % modulo. Interleaved attributes share one range. key[] identifies the layout, its
 * addresses and its constant attributes. Returns the number of ranges, or -1 when an array is not a plain VRAM one
 * (main memory, inline, odd types). */
typedef struct rsx_fetch_range { u32 ea, stride, bytes, divide, modulo; } rsx_fetch_range;
/* The elements vertices lo..hi read: the first one, and how many follow it. */
static inline u32 rsx_fetch_range_first(const rsx_fetch_range* r, u32 lo, u32 hi, u32* more)
{
    if (r->divide) { *more = hi / r->divide - lo / r->divide; return lo / r->divide; }
    if (r->modulo) {
        const u32 a = lo % r->modulo, b = hi % r->modulo;
        if (hi - lo >= r->modulo || b < a) { *more = r->modulo - 1u; return 0; }
        *more = b - a; return a;
    }
    *more = hi - lo; return lo;
}
int rsx_fetch_plan_ranges(const rsx_fetch_plan* plan, u64 key[2], rsx_fetch_range out[16]);
u64 rsx_bytes_hash(const u8* p, u64 n, u64 seed);

#ifdef __cplusplus
}
#endif
#endif /* PS3RECOMP_RSX_VERTEX_FETCH_H */
