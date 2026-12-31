/* tools/ppu_rewrite.py, step "cheap": vector helpers on whole registers. The same bits as runtime/ppu/ppu_vmx.h for the
 * VSCR they are given. The rewrite gives them VSCR[NJ] SET (0x10000, non-Java mode): a PS3 thread starts that way
 * (RPCS3, Emu/Cell/PPUThread.h: nj = true) and nothing in this game changes it (the lifted code writes VSCR nowhere,
 * and ppu_rewrite.py stops if that changes). With NJ set a denormal float counts as zero: the operands and the result
 * of vaddfp, vsubfp, vmaddfp and vnmsubfp are flushed, as ppu_vmx.h does it. The compares, vcfsx, vcfux and vctsxs do
 * not look at NJ in ppu_vmx.h (nor in RPCS3), so they do not here. The first version took NJ as clear: a length of
 * 1e-40 that EA's code divides by and then masks with "length == 0" gave infinity and NaN.
 * NCAA_REWRITE_SKIP=nj hands these helpers 0 again. The saturation bit of vctsxs is not kept: nothing reads VSCR.
 * SSE4.1, with AVX2 shifts where the build has them and the lane forms of ppu_vmx.h where it has not. Checked by
 * tools/test_ppu_rewrite.py. From another contributor's speed package (cheap_hotfix.py); their corrected header
 * flushes only the results of the four, and the operands of the float compares. Included by each generated file,
 * after ppu_vmx.h. */
#pragma once
#define CV_SW32(x) _mm_shuffle_epi8(x, _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12))
#define CV_SW16(x) _mm_shuffle_epi8(x, _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14))
#define CV_LD(p)     CV_SW32(_mm_loadu_si128((const __m128i*)(p)))
#define CV_LDF(p)    _mm_castsi128_ps(CV_LD(p))
#define CV_ST(p, x)  _mm_storeu_si128((__m128i*)(p), CV_SW32(x))
#define CV_STM(p, x) _mm_storeu_si128((__m128i*)(p), x)
/* With VSCR[NJ]: denormal operands and a denormal result become zeros of the same sign (vmx_flush4; nothing with NJ
 * clear). vscr is a constant at every use, so the test in vmx_flush4 costs nothing. A NaN is no denormal. */
#define CV_LDN(p, vscr)    _mm_castsi128_ps(vmx_flush4(CV_LD(p), vscr))
#define CV_STN(p, r, vscr) CV_ST(p, vmx_flush4(_mm_castps_si128(r), vscr))
static inline void cv_vaddfp(void* d, const void* a_, const void* b_, uint32_t vscr)
{
    const __m128 a = CV_LDN(a_, vscr), b = CV_LDN(b_, vscr); __m128 r = _mm_add_ps(a, b);
    if (__builtin_expect(_mm_movemask_ps(_mm_cmpunord_ps(r, r)), 0)) r = vmx_vnan24(r, a, b);
    CV_STN(d, r, vscr);
}
static inline void cv_vsubfp(void* d, const void* a_, const void* b_, uint32_t vscr)
{
    const __m128 a = CV_LDN(a_, vscr), b = CV_LDN(b_, vscr); __m128 r = _mm_sub_ps(a, b);
    if (__builtin_expect(_mm_movemask_ps(_mm_cmpunord_ps(r, r)), 0)) r = vmx_vnan24(r, a, b);
    CV_STN(d, r, vscr);
}
/* The compare helpers return the CR6 nibble: 8 = every lane, 2 = none. The float compares take their operands as they
 * are, denormals too, as ppu_vmx.h does (VMX_CMP has no VSCR). */
static inline uint32_t cv_cr6(__m128i m) { const int k = _mm_movemask_ps(_mm_castsi128_ps(m)); return (k == 15 ? 8u : 0u) | (k == 0 ? 2u : 0u); }
#define CV_CMP(name, expr) static inline uint32_t name(void* d, const void* a_, const void* b_) \
    { const __m128i a = CV_LD(a_), b = CV_LD(b_), m = expr; CV_STM(d, m); return cv_cr6(m); }
#define CV_F(x) _mm_castsi128_ps(x)
#define CV_BIAS(x) _mm_xor_si128(x, _mm_set1_epi32((int)0x80000000))
CV_CMP(cv_vcmpgtfp, _mm_castps_si128(_mm_cmplt_ps(CV_F(b), CV_F(a))))
CV_CMP(cv_vcmpgefp, _mm_castps_si128(_mm_cmple_ps(CV_F(b), CV_F(a))))
CV_CMP(cv_vcmpeqfp, _mm_castps_si128(_mm_cmpeq_ps(CV_F(a), CV_F(b))))
CV_CMP(cv_vcmpequw, _mm_cmpeq_epi32(a, b))
CV_CMP(cv_vcmpgtsw, _mm_cmpgt_epi32(a, b))
CV_CMP(cv_vcmpgtuw, _mm_cmpgt_epi32(CV_BIAS(a), CV_BIAS(b)))
static inline void cv_vcfsx(void* d, const void* b, unsigned u)
{ CV_ST(d, _mm_castps_si128(_mm_mul_ps(_mm_cvtepi32_ps(CV_LD(b)), _mm_set1_ps(vmx_pow2(-(int)(u & 31u)))))); }
static inline void cv_vcfux(void* d, const void* b, unsigned u)
{
    typedef uint32_t v4u __attribute__((vector_size(16))); typedef float v4f __attribute__((vector_size(16)));
    const __m128 f = (__m128)__builtin_convertvector((v4u)CV_LD(b), v4f);
    CV_ST(d, _mm_castps_si128(_mm_mul_ps(f, _mm_set1_ps(vmx_pow2(-(int)(u & 31u))))));
}
static inline void cv_vctsxs(void* d, const void* b, unsigned u, uint32_t*)
{
    const __m128 f = _mm_mul_ps(CV_LDF(b), _mm_set1_ps(vmx_pow2((int)(u & 31u))));
    __m128i r = _mm_xor_si128(_mm_cvttps_epi32(f), _mm_castps_si128(_mm_cmpge_ps(f, _mm_set1_ps(2147483648.0f))));
    CV_ST(d, _mm_andnot_si128(_mm_castps_si128(_mm_cmpunord_ps(f, f)), r));
}
#if defined(__AVX2__)
#define CV_SH(name, fn) static inline void name(void* d, const void* a, const void* b) \
    { CV_ST(d, fn(CV_LD(a), _mm_and_si128(CV_LD(b), _mm_set1_epi32(31)))); }
CV_SH(cv_vslw, _mm_sllv_epi32) CV_SH(cv_vsrw, _mm_srlv_epi32) CV_SH(cv_vsraw, _mm_srav_epi32)
#else
#define cv_vslw vmx_vslw
#define cv_vsrw vmx_vsrw
#define cv_vsraw vmx_vsraw
#endif
static inline void cv_lvlx(const uint8_t* vb, void* d, uint64_t ea)
{
    const __m128i v = _mm_load_si128((const __m128i*)(vb + (uint32_t)(ea & ~0xFULL)));
    /* sh + i, saturated into bit 7 (a zero byte) once past the block */
    const __m128i idx = _mm_add_epi8(_mm_setr_epi8(0x70,0x71,0x72,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x7B,0x7C,0x7D,0x7E,0x7F), _mm_set1_epi8((char)(ea & 0xF)));
    _mm_storeu_si128((__m128i*)d, _mm_shuffle_epi8(v, idx));
}
static inline void cv_lvrx(const uint8_t* vb, void* d, uint64_t ea)
{
    const __m128i v = _mm_load_si128((const __m128i*)(vb + (uint32_t)(ea & ~0xFULL)));
    const __m128i idx = _mm_add_epi8(_mm_setr_epi8(0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15), _mm_set1_epi8((char)((int)(ea & 0xF) - 16)));
    _mm_storeu_si128((__m128i*)d, _mm_shuffle_epi8(v, idx));   /* i + sh - 16: below 0 -> bit 7 -> zero */
}
#if !defined(__FMA__)
/* Without the fused multiply-add instruction vmaddfp and vnmsubfp are long: four lanes of the exact software form. With
 * VSCR a constant the compiler would paste them at every use (12,000 in one file, 16 MB of code). One copy per file,
 * as before the rewrite. With the instruction they are four short lines and stay inline. Both ways they are the
 * helpers of ppu_vmx.h with the VSCR the rewrite gives them, so they flush with NJ as written there. */
static __attribute__((noinline)) void cv_vmaddfp(void* d, const void* a, const void* b, const void* c, uint32_t vscr) { vmx_vmaddfp(d, a, b, c, vscr); }
static __attribute__((noinline)) void cv_vnmsubfp(void* d, const void* a, const void* b, const void* c, uint32_t vscr) { vmx_vnmsubfp(d, a, b, c, vscr); }
#ifndef CHEAP_VMX_TEST
#define vmx_vmaddfp  cv_vmaddfp
#define vmx_vnmsubfp cv_vnmsubfp
#endif
#endif
#ifndef CHEAP_VMX_TEST
#define vmx_vaddfp   cv_vaddfp
#define vmx_vsubfp   cv_vsubfp
#define vmx_vcmpgtfp cv_vcmpgtfp
#define vmx_vcmpgefp cv_vcmpgefp
#define vmx_vcmpeqfp cv_vcmpeqfp
#define vmx_vcmpequw cv_vcmpequw
#define vmx_vcmpgtsw cv_vcmpgtsw
#define vmx_vcmpgtuw cv_vcmpgtuw
#define vmx_vcfsx    cv_vcfsx
#define vmx_vcfux    cv_vcfux
#define vmx_vctsxs   cv_vctsxs
#define vmx_vslw     cv_vslw
#define vmx_vsrw     cv_vsrw
#define vmx_vsraw    cv_vsraw
#endif
