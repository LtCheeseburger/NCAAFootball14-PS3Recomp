/* tools/ppu_rewrite.py, step "vmx": vrsqrtefp and vrefp on all four lanes at once. The same bits as the lane forms
 * (VMX_FUN) in runtime/ppu/ppu_vmx.h: the same flushed input, the same correctly rounded 1/sqrt and 1/x, the same NaN
 * rule (vmx_vnan1) and the same output flush. SSE4.1 only. Checked by tools/test_ppu_rewrite.py.
 * From another contributor's speed package (vmx_hotfix.py). Included by each generated file, after ppu_vmx.h. */
#pragma once
#if defined(__SSE4_1__)
static inline __m128 ppu_vnan14(__m128 r, __m128 b)
{
    const __m128 q = _mm_castsi128_ps(_mm_set1_epi32(0x7FC00000));
    return _mm_blendv_ps(vmx_fix4(r), _mm_or_ps(b, q), _mm_cmpunord_ps(b, b));
}
static inline void ppu_vrsqrtefp4(void* d_, const void* b_, uint32_t vscr)
{
    const __m128 b = vmx_ldf4(b_, vscr);
    vmx_stf4(d_, ppu_vnan14(_mm_div_ps(_mm_set1_ps(1.0f), _mm_sqrt_ps(b)), b), vscr);
}
static inline void ppu_vrefp4(void* d_, const void* b_, uint32_t vscr)
{
    const __m128 b = vmx_ldf4(b_, vscr);
    vmx_stf4(d_, ppu_vnan14(_mm_div_ps(_mm_set1_ps(1.0f), b), b), vscr);
}
#else
#define ppu_vrsqrtefp4 vmx_vrsqrtefp
#define ppu_vrefp4     vmx_vrefp
#endif
