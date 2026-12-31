/* tools/ppu_rewrite.py, step "cheap": the macros of the rewritten lifted code. Included once by each generated file,
 * after PPU_MM_SNAP; they use the function's _mm (its copy of the memory model) and ctx.
 * From another contributor's speed package (cheap_hotfix.py). */
#pragma once
/* Flags: the CR bits are locals c<field><l|g|e|s>, 0 or 1; XER is _xer, and _so its summary overflow bit, which
 * nothing in this game sets. Memory gets them only where another function reads them. */
#define CRDECL(f) uint32_t c##f##l = (ctx->cr >> (31 - 4 * f)) & 1u, c##f##g = (ctx->cr >> (30 - 4 * f)) & 1u, \
                           c##f##e = (ctx->cr >> (29 - 4 * f)) & 1u, c##f##s = (ctx->cr >> (28 - 4 * f)) & 1u; \
                  (void)c##f##l; (void)c##f##g; (void)c##f##e; (void)c##f##s;
#define XERDECL   uint32_t _xer = ctx->xer; const uint32_t _so = _xer >> 31; (void)_so; (void)_xer;
#define CMPI(f)   c##f##l = a < b; c##f##g = a > b; c##f##e = a == b; c##f##s = _so;
#define CMPF(f)   c##f##l = a < b; c##f##g = a > b; c##f##e = a == b; c##f##s = __builtin_isunordered(a, b);
#define CMPR(f)   c##f##l = _r < 0; c##f##g = _r > 0; c##f##e = _r == 0; c##f##s = _so;
#define CRNIB(f, n) c##f##l = ((n) >> 3) & 1u; c##f##g = ((n) >> 2) & 1u; c##f##e = ((n) >> 1) & 1u; c##f##s = (n) & 1u;
#define CRALL(w)  CRNIB(0, (w) >> 28) CRNIB(1, (w) >> 24) CRNIB(2, (w) >> 20) CRNIB(3, (w) >> 16) \
                  CRNIB(4, (w) >> 12) CRNIB(5, (w) >> 8) CRNIB(6, (w) >> 4) CRNIB(7, (w))
#define CRF(f)    (c##f##l << (31 - 4 * f) | c##f##g << (30 - 4 * f) | c##f##e << (29 - 4 * f) | c##f##s << (28 - 4 * f))
/* Jumps to another function: a real tail call. (A test with a compiler that has no musttail defines it as return.) */
#ifndef TAILCALL
#define TAILCALL  __attribute__((musttail)) return
#endif
/* Indirect calls: the host address of every guest function, as an offset in this library, by guest address. game_start
 * fills it (game/dll/game_dll.c). What is not in it -- NULL, the program's own callbacks -- takes the program's
 * dispatcher, which reports or resolves it. A function the program replaces at start (ncaa_native_replace) is
 * replaced in place, so the table reaches the replacement too. CHEAP_NO_ICALL: always the dispatcher. */
#ifdef CHEAP_NO_ICALL
#define ICALL(ctx) ps3_indirect_call(ctx)
#else
extern "C" const uint32_t g_icall_off[0x1700000 / 4]; extern "C" const char __ImageBase;
static inline __attribute__((always_inline)) void cheap_icall(ppu_context* __restrict ctx)
{
    const uint32_t t = (uint32_t)ctx->ctr, k = (t - 0x10000u) >> 2;
    const uint32_t o = (k < 0x1700000u / 4 && !(t & 3u)) ? g_icall_off[k] : 0u;
    if (__builtin_expect(o != 0, 1)) ((void (*)(ppu_context*))(&__ImageBase + o))(ctx);
    else ps3_indirect_call(ctx);
}
#define ICALL(ctx) cheap_icall(ctx)
#endif
/* A register saved on the guest stack: taken to be a line no SPU works on. CHEAP_NO_PUSH: ask the bitmap as for
 * every other store. */
#ifdef CHEAP_NO_PUSH
#define vm_push64(a, v) vm_write64(a, v)
#else
#define vm_push64(a, v) vm_push64_mm(&_mm, a, v)
#endif
#undef VM_RAW_LD
#undef VM_RAW_ST
#define VM_RAW_LD(T, ea) ({ typedef T _T1 __attribute__((aligned(1), may_alias)); (T)*(const volatile _T1*)(_mm.vb + (uint32_t)(ea)); })
#define VM_RAW_ST(T, ea, val) do { typedef T _T1 __attribute__((aligned(1), may_alias)); *(volatile _T1*)(_mm.vb + (uint32_t)(ea)) = (val); } while (0)
/* Vectors: whole registers in one instruction. The 16-byte store does not call the vector-store watch (g_vec_watch). */
#define VRP(n)        ((__m128i*)&ctx->vr[n])
#define VRG(n)        _mm_loadu_si128(VRP(n))
#define VLD16(d, ea)  _mm_storeu_si128((__m128i*)(d), _mm_load_si128((const __m128i*)(_mm.vb + (uint32_t)(ea))))
#define VST16(ea, s)  _mm_store_si128((__m128i*)(_mm.vb + (uint32_t)(ea)), _mm_loadu_si128((const __m128i*)(s)))
#define VSPLTW(d, b, i)     _mm_storeu_si128(VRP(d), _mm_shuffle_epi32(VRG(b), (i) * 0x55))
#define VSPLTISW(d, v)      _mm_storeu_si128(VRP(d), _mm_set1_epi32((int)__builtin_bswap32((uint32_t)(int32_t)(v))))
#define VSEL(d, a_, b_, c_) do { const __m128i a = VRG(a_), b = VRG(b_), c = VRG(c_); \
                                 _mm_storeu_si128(VRP(d), _mm_or_si128(_mm_andnot_si128(c, a), _mm_and_si128(c, b))); } while (0)
#define VSLDOI(d, a_, b_, n) do { const __m128i a = VRG(a_), b = VRG(b_); _mm_storeu_si128(VRP(d), _mm_alignr_epi8(b, a, n)); } while (0)
#define VBIN(d, a_, b_, e)  do { const __m128i a = VRG(a_), b = VRG(b_); _mm_storeu_si128(VRP(d), e); } while (0)
#define VARI8(d, a_, b_, op)  VBIN(d, a_, b_, _mm_##op##_epi8(a, b))
#define VARI16(d, a_, b_, op) VBIN(d, a_, b_, CV_SW16(_mm_##op##_epi16(CV_SW16(a), CV_SW16(b))))
#define VARI32(d, a_, b_, op) VBIN(d, a_, b_, CV_SW32(_mm_##op##_epi32(CV_SW32(a), CV_SW32(b))))
#define ppu_lvlx(d, ea) cv_lvlx(_mm.vb, d, ea)
#define ppu_lvrx(d, ea) cv_lvrx(_mm.vb, d, ea)
