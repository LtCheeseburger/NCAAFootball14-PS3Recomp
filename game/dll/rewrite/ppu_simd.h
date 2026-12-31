/* tools/ppu_rewrite.py, step "simd": vperm, lvlx and lvrx as byte shuffles. The lifter writes each as a loop over 16
 * bytes, which the compiler does not turn into vector code. Same bytes in the same order (the vector registers hold
 * guest byte order). SSSE3 and SSE4.1 only. Checked against the loops by tools/test_ppu_rewrite.py.
 * From another contributor's speed package (simd_hotfix.py). Included by the generated ppu_recomp.h, after vm_base. */
#pragma once
#include <immintrin.h>
static inline void ppu_vperm(void* d, const void* a, const void* b, const void* c)
{
    const __m128i A = _mm_loadu_si128((const __m128i*)a), B = _mm_loadu_si128((const __m128i*)b);
    const __m128i idx = _mm_and_si128(_mm_loadu_si128((const __m128i*)c), _mm_set1_epi8(0x1F));
    const __m128i ra = _mm_shuffle_epi8(A, idx), rb = _mm_shuffle_epi8(B, idx);       /* idx < 32: bit 7 clear */
    _mm_storeu_si128((__m128i*)d, _mm_blendv_epi8(ra, rb, _mm_slli_epi16(idx, 3)));   /* bit 4 -> bit 7 picks b */
}
static inline void ppu_lvlx(void* d, uint64_t ea)
{
    const uint32_t sh = (uint32_t)(ea & 0xF);
    const __m128i v = _mm_load_si128((const __m128i*)(vm_base + (uint32_t)(ea & ~0xFULL)));
    const __m128i iota = _mm_setr_epi8(0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15);
    const __m128i idx = _mm_add_epi8(iota, _mm_set1_epi8((char)sh));                  /* sh + i, 0..30 */
    const __m128i z = _mm_cmpgt_epi8(idx, _mm_set1_epi8(15));                         /* past the block -> 0 */
    _mm_storeu_si128((__m128i*)d, _mm_shuffle_epi8(v, _mm_or_si128(idx, z)));
}
static inline void ppu_lvrx(void* d, uint64_t ea)
{
    const uint32_t sh = (uint32_t)(ea & 0xF);
    if (!sh) { _mm_storeu_si128((__m128i*)d, _mm_setzero_si128()); return; }          /* the loop read nothing */
    const __m128i v = _mm_load_si128((const __m128i*)(vm_base + (uint32_t)(ea & ~0xFULL)));
    const __m128i iota = _mm_setr_epi8(0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15);
    const __m128i idx = _mm_add_epi8(iota, _mm_set1_epi8((char)(sh - 16)));           /* i + sh - 16: below 0 -> 0 */
    _mm_storeu_si128((__m128i*)d, _mm_shuffle_epi8(v, idx));
}
