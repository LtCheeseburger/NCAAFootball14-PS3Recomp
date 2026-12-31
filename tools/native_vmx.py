"""Turn lifted PowerPC vector code into native vector instructions, statement by statement.

The lifter writes every vector instruction as a call or a loop over bytes in memory (runtime/ppu/ppu_vmx.h). That is exact but slow: 36 us for a
step that takes 2 us in native instructions. For the few functions where it matters, translate() rewrites the generated C++ of a function with the
registers as local variables and each vector operation as its AVX2 or FMA equivalent. It knows the statements the lifter writes for the functions it
is used on (tools/ppu_hotfix.py, faces) and stops at any other, so a change in the lifter cannot go by unseen.

What differs from the exact version: a NaN is not told apart from another NaN, and the saturation flag is not kept.
"""
import re

OPERATIONS = r"""static inline uint8_t  n_read8(uint64_t a)  { return vm_base[(uint32_t)a]; }
static inline uint16_t n_read16(uint64_t a) { uint16_t v; memcpy(&v, vm_base + (uint32_t)a, 2); return __builtin_bswap16(v); }
static inline uint32_t n_read32(uint64_t a) { uint32_t v; memcpy(&v, vm_base + (uint32_t)a, 4); return __builtin_bswap32(v); }
static inline uint64_t n_read64(uint64_t a) { uint64_t v; memcpy(&v, vm_base + (uint32_t)a, 8); return __builtin_bswap64(v); }
static inline void n_write16(uint64_t a, uint64_t x) { uint16_t v = __builtin_bswap16((uint16_t)x); memcpy(vm_base + (uint32_t)a, &v, 2); }
static inline void n_write32(uint64_t a, uint64_t x) { uint32_t v = __builtin_bswap32((uint32_t)x); memcpy(vm_base + (uint32_t)a, &v, 4); }
static inline void n_write64(uint64_t a, uint64_t x) { uint64_t v = __builtin_bswap64(x); memcpy(vm_base + (uint32_t)a, &v, 8); }
static inline __m128i n_ld(uint32_t a) { return _mm_loadu_si128((const __m128i*)(vm_base + a)); }
static inline void n_st(uint32_t a, __m128i v) { _mm_storeu_si128((__m128i*)(vm_base + a), v); }
static inline __m128i n_w(__m128i v) { return _mm_shuffle_epi8(v, _mm_setr_epi8(3,2,1,0, 7,6,5,4, 11,10,9,8, 15,14,13,12)); }
static inline __m128i n_h(__m128i v) { return _mm_shuffle_epi8(v, _mm_setr_epi8(1,0, 3,2, 5,4, 7,6, 9,8, 11,10, 13,12, 15,14)); }
static inline __m128 n_f(__m128i v) { return _mm_castsi128_ps(n_w(v)); }
static inline __m128i n_r(__m128 f) { return n_w(_mm_castps_si128(f)); }
static inline __m128i n_seq(void) { return _mm_setr_epi8(0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15); }
static inline __m128i n_lvsl(uint32_t a) { return _mm_add_epi8(_mm_set1_epi8((char)(a & 15)), n_seq()); }
/* from a on, zeros after the end of its 16-byte line; and the start of a's line, moved to the end of the register */
static inline __m128i n_lvlx(uint32_t a) { const __m128i i = n_lvsl(a); return _mm_shuffle_epi8(n_ld(a & ~15u), _mm_or_si128(i, _mm_cmpgt_epi8(i, _mm_set1_epi8(15)))); }
static inline __m128i n_lvrx(uint32_t a) { return _mm_shuffle_epi8(n_ld(a & ~15u), _mm_sub_epi8(n_seq(), _mm_set1_epi8((char)(16 - (a & 15))))); }
static inline __m128i n_sel(__m128i a, __m128i b, __m128i c) { return _mm_or_si128(_mm_andnot_si128(c, a), _mm_and_si128(b, c)); }
static inline __m128i n_perm(__m128i a, __m128i b, __m128i c) { const __m128i i = _mm_and_si128(c, _mm_set1_epi8(15)); return _mm_blendv_epi8(_mm_shuffle_epi8(a, i), _mm_shuffle_epi8(b, i), _mm_slli_epi16(c, 3)); }
static inline __m128i n_vmaddfp(__m128i a, __m128i b, __m128i c) { return n_r(_mm_fmadd_ps(n_f(a), n_f(c), n_f(b))); }
static inline __m128i n_vaddfp(__m128i a, __m128i b) { return n_r(_mm_add_ps(n_f(a), n_f(b))); }
static inline __m128i n_vcfsx(__m128i b) { return n_r(_mm_cvtepi32_ps(n_w(b))); }
static inline __m128i n_vcfux(__m128i b) { b = n_w(b); return n_r(_mm_fmadd_ps(_mm_cvtepi32_ps(_mm_srli_epi32(b, 16)), _mm_set1_ps(65536.0f), _mm_cvtepi32_ps(_mm_and_si128(b, _mm_set1_epi32(0xFFFF))))); }
static inline __m128i n_vctsxs(__m128i b) { const __m128 f = n_f(b); __m128i r = _mm_xor_si128(_mm_cvttps_epi32(f), _mm_castps_si128(_mm_cmpge_ps(f, _mm_set1_ps(2147483648.0f)))); return n_w(_mm_and_si128(r, _mm_castps_si128(_mm_cmpord_ps(f, f)))); }
static inline __m128i n_cnt(__m128i b) { return _mm_and_si128(n_w(b), _mm_set1_epi32(31)); }
static inline __m128i n_vslw(__m128i a, __m128i b) { return n_w(_mm_sllv_epi32(n_w(a), n_cnt(b))); }
static inline __m128i n_vsrw(__m128i a, __m128i b) { return n_w(_mm_srlv_epi32(n_w(a), n_cnt(b))); }
static inline __m128i n_vsraw(__m128i a, __m128i b) { return n_w(_mm_srav_epi32(n_w(a), n_cnt(b))); }
static inline __m128i n_vrlw(__m128i a, __m128i b) { const __m128i x = n_w(a), c = n_cnt(b); return n_w(_mm_or_si128(_mm_sllv_epi32(x, c), _mm_srlv_epi32(x, _mm_sub_epi32(_mm_set1_epi32(32), c)))); }
static inline __m128i n_vpkswss(__m128i a, __m128i b) { return n_h(_mm_packs_epi32(n_w(a), n_w(b))); }
static inline __m128i n_vpkuwus(__m128i a, __m128i b) { const __m128i m = _mm_set1_epi32(0xFFFF); return n_h(_mm_packus_epi32(_mm_min_epu32(n_w(a), m), _mm_min_epu32(n_w(b), m))); }
static inline __m128i n_vpkuwum(__m128i a, __m128i b) { const __m128i m = _mm_set1_epi32(0xFFFF); return n_h(_mm_packus_epi32(_mm_and_si128(n_w(a), m), _mm_and_si128(n_w(b), m))); }
static inline __m128i n_vupksh(__m128i b) { return n_w(_mm_cvtepi16_epi32(n_h(b))); }
static inline __m128i n_vcmpequw(__m128i a, __m128i b) { return _mm_cmpeq_epi32(a, b); }
static inline __m128i n_vcmpgtsw(__m128i a, __m128i b) { return _mm_cmpgt_epi32(n_w(a), n_w(b)); }
static inline __m128i n_vcmpgtuw(__m128i a, __m128i b) { const __m128i s = _mm_set1_epi32((int)0x80000000u); return _mm_cmpgt_epi32(_mm_xor_si128(n_w(a), s), _mm_xor_si128(n_w(b), s)); }
"""

# The vertex loop of the SPU job BodyBlendsHelper (local store 0x250; the lifter's folder for it is ShaderPatchSPU) as host code, from
# another contributor's patch 0121. One job makes the vertices of one part of a player from four body shapes: s0 to s2 packed, 17 bytes a
# vertex (one unused, 3 u8 bone weights, 3 s16 position, 4 x 14 bits of half-float UVs), and s3 full, 40 bytes (s16x4 position, 11:11:10
# normal and tangent, half4 UVs, 4 bytes copied, one unused and 3 u8 bone weights, 4 u8 row numbers, 4 u8 row weights). The row weights mix
# rows of `rows` (four floats each) into the four shape weights. `off` (may be NULL): a half4 per vertex, x 32767, added to the position.
# Out: 32 bytes a vertex. All data is big-endian. Every step in the job's order and precision, so with the SPU's rounding (toward zero,
# denormals are zero: MXCSR bits 0xE040, set by the caller) it is the job's result to the bit.
BODY_BLEND = r"""static inline __m128i n_body_half(__m128i h)           /* halves in the high 16 bits -> float bits, the title's way */
{
    const __m128i z = _mm_cmpeq_epi32(_mm_and_si128(h, _mm_set1_epi32(0x7C000000)), _mm_setzero_si128());
    return _mm_andnot_si128(z, _mm_add_epi32(_mm_and_si128(_mm_srai_epi32(h, 3), _mm_set1_epi32((int)0x8FFFE000)), _mm_set1_epi32(0x38000000)));
}
static inline __m256 n_body_packed(const uint8_t* p, __m128 w3)    /* position (4th from s3) | UVs */
{
    const __m128i v = _mm_loadu_si128((const __m128i*)(p + 1));    /* bytes 1..16 */
    const __m128i s = _mm_srai_epi32(_mm_shuffle_epi8(v, _mm_setr_epi8(-1,-1,4,3, -1,-1,6,5, -1,-1,8,7, -1,-1,-1,-1)), 16);
    /* 4 x 14 bits: u0 = bits 55..42 of the 7 bytes 9..15, each taken from a 32-bit window */
    const __m128i u = _mm_shuffle_epi8(v, _mm_setr_epi8(12,11,10,9, 13,12,11,10, 15,14,13,12, 15,14,13,12));
    const __m128i h = _mm_and_si128(_mm_sllv_epi32(u, _mm_setr_epi32(0, 6, 4, 18)), _mm_set1_epi32((int)0xFFFC0000));
    return _mm256_set_m128(_mm_castsi128_ps(n_body_half(h)), _mm_blend_ps(_mm_cvtepi32_ps(s), w3, 8));
}
static void n_body_blend(uint32_t n, const uint8_t* s0, const uint8_t* s1, const uint8_t* s2, const uint8_t* s3,
                         const uint8_t* rows, const uint8_t* off, uint8_t* out)
{
    const __m128i sw32 = _mm_setr_epi8(3,2,1,0, 7,6,5,4, 11,10,9,8, 15,14,13,12);
    const __m128i hi16 = _mm_setr_epi8(-1,-1,1,0, -1,-1,3,2, -1,-1,5,4, -1,-1,7,6);
    const __m256 big = _mm256_set1_ps(2147483520.0f);              /* past it the job's conversion stays at the top */
#define N_BODY_ROW(k) _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(rows + 16u * s3[32 + (k)])), sw32))
    for (uint32_t i = 0; i < n; i++, s0 += 17, s1 += 17, s2 += 17, s3 += 40, out += 32) {
        int t; memcpy(&t, s3 + 36, 4);
        const __m128 c = _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(t))), _mm_castsi128_ps(_mm_set1_epi32(0x3B808080)));
        __m128 w = _mm_mul_ps(N_BODY_ROW(0), _mm_shuffle_ps(c, c, 0x00));
        w = _mm_fmadd_ps(N_BODY_ROW(1), _mm_shuffle_ps(c, c, 0x55), w);
        w = _mm_fmadd_ps(N_BODY_ROW(2), _mm_shuffle_ps(c, c, 0xAA), w);
        w = _mm_fmadd_ps(N_BODY_ROW(3), _mm_shuffle_ps(c, c, 0xFF), w);
        const __m256 w0 = _mm256_broadcastss_ps(w), w1 = _mm256_broadcastss_ps(_mm_permute_ps(w, 0x55)),
                     w2 = _mm256_broadcastss_ps(_mm_permute_ps(w, 0xAA)), w3 = _mm256_broadcastss_ps(_mm_permute_ps(w, 0xFF));
        /* position and UVs */
        const __m128 p3 = _mm_cvtepi32_ps(_mm_srai_epi32(_mm_shuffle_epi8(_mm_loadl_epi64((const __m128i*)s3), hi16), 16));
        const __m128 u3 = _mm_castsi128_ps(n_body_half(_mm_shuffle_epi8(_mm_loadl_epi64((const __m128i*)(s3 + 16)), hi16)));
        __m256 a = _mm256_mul_ps(n_body_packed(s0, p3), w0);
        a = _mm256_fmadd_ps(n_body_packed(s1, p3), w1, a);
        a = _mm256_fmadd_ps(n_body_packed(s2, p3), w2, a);
        a = _mm256_fmadd_ps(_mm256_set_m128(u3, p3), w3, a);
        __m128 p = _mm256_castps256_ps128(a);
        if (off) {
            const __m128 o = _mm_castsi128_ps(n_body_half(_mm_shuffle_epi8(_mm_loadl_epi64((const __m128i*)off), hi16)));
            p = _mm_fmadd_ps(o, _mm_set1_ps(32767.0f), p); off += 8;
        }
        const __m128i pi = _mm_cvttps_epi32(_mm_min_ps(p, _mm256_castps256_ps128(big)));
        const __m128i f = _mm_castps_si128(_mm256_extractf128_ps(a, 1)), sg = _mm_set1_epi32((int)0x80000000);
        const __m128i ok = _mm_cmpgt_epi32(_mm_andnot_si128(sg, f), _mm_set1_epi32(0x387FFFFF));
        const __m128i m = _mm_slli_epi32(_mm_sub_epi32(f, _mm_set1_epi32(0x38000000)), 3);
        const __m128i h = _mm_srli_epi32(_mm_and_si128(ok, _mm_or_si128(_mm_and_si128(sg, f), _mm_andnot_si128(sg, m))), 16);
        const __m128i pu = _mm_unpacklo_epi64(_mm_packs_epi32(pi, pi), _mm_packus_epi32(h, h));
        const __m128i be = _mm_or_si128(_mm_slli_epi16(pu, 8), _mm_srli_epi16(pu, 8));
        _mm_storel_epi64((__m128i*)out, be);
        _mm_storeh_pd((double*)(out + 16), _mm_castsi128_pd(be));
        /* normal and tangent: only s3 has them; the weights apply one after the other */
        uint32_t nv, tv; memcpy(&nv, s3 + 8, 4); memcpy(&tv, s3 + 12, 4);
        const __m256i nt = _mm256_set_m128i(_mm_set1_epi32((int)__builtin_bswap32(tv)), _mm_set1_epi32((int)__builtin_bswap32(nv)));
        const __m256i up = _mm256_setr_epi32(21, 10, 0, 32, 21, 10, 0, 32), dn = _mm256_setr_epi32(21, 21, 22, 31, 21, 21, 22, 31);
        const __m256 v = _mm256_cvtepi32_ps(_mm256_srav_epi32(_mm256_sllv_epi32(nt, up), dn));
        __m256 r = _mm256_mul_ps(v, w0);
        r = _mm256_fmadd_ps(v, w1, r); r = _mm256_fmadd_ps(v, w2, r); r = _mm256_fmadd_ps(v, w3, r);
        __m256i q = _mm256_cvttps_epi32(_mm256_min_ps(r, big));
        q = _mm256_srlv_epi32(_mm256_sllv_epi32(q, _mm256_setr_epi32(21, 21, 22, 32, 21, 21, 22, 32)), _mm256_setr_epi32(21, 10, 0, 0, 21, 10, 0, 0));
        q = _mm256_or_si256(q, _mm256_shuffle_epi32(q, 0x4E)); q = _mm256_or_si256(q, _mm256_shuffle_epi32(q, 0xB1));
        nv = __builtin_bswap32((uint32_t)_mm256_extract_epi32(q, 0)); tv = __builtin_bswap32((uint32_t)_mm256_extract_epi32(q, 4));
        memcpy(out + 8, &nv, 4); memcpy(out + 12, &tv, 4);
        memcpy(out + 24, s3 + 24, 4);
        /* bone weights: bytes 1..3 of the word at +0 (s0..s2) and at +28 (s3); byte 0 is what is left of 255 */
#define N_BODY_BW(ptr) (memcpy(&t, (ptr), 4), _mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(t))))
        __m128 b = _mm_mul_ps(N_BODY_BW(s0), _mm256_castps256_ps128(w0));
        b = _mm_fmadd_ps(N_BODY_BW(s1), _mm256_castps256_ps128(w1), b);
        b = _mm_fmadd_ps(N_BODY_BW(s2), _mm256_castps256_ps128(w2), b);
        b = _mm_fmadd_ps(N_BODY_BW(s3 + 28), _mm256_castps256_ps128(w3), b);
        const __m128i bi = _mm_cvttps_epi32(_mm_min_ps(b, _mm256_castps256_ps128(big)));
        const uint32_t b1 = (uint32_t)_mm_extract_epi32(bi, 1), b2 = (uint32_t)_mm_extract_epi32(bi, 2), b3 = (uint32_t)_mm_extract_epi32(bi, 3);
        out[28] = (uint8_t)(255u - b1 - b2 - b3); out[29] = (uint8_t)b1; out[30] = (uint8_t)b2; out[31] = (uint8_t)b3;
    }
#undef N_BODY_ROW
#undef N_BODY_BW
}
"""

def body(g, n):
    i = g.index('void func_%s(ppu_context* ctx) {\n' % n); return g[i:g.index('\n}\n', i)].split('\n')[1:]
def v(k): return 'v%s'%k
def stmt(l,fn):
    s=l.strip()
    if not s or s.startswith('PPU_MM_SNAP') or s.startswith('/*'): return ''
    if re.fullmatch(r'loc_\w+:',s): return s
    m=re.search(r'ctx->lr = 0x\w+; (func_\w+)\(ctx\); DRAIN_TRAMPOLINE\(ctx\);',s)
    if m:
        f=m[1]
        if f in('func_01406484','func_01406488'): return ''                      # save registers: they are locals here
        if f=='func_005CA69C': return 'n_005CA69C(g);'
        if f=='func_0069C19C': return 'memset(vm_base + (uint32_t)g[3], (int)g[4], (uint32_t)g[5]);'
        if f=='func_005C1B7C': return 'return false;'                            # only without a scratch buffer: the caller checks that
        raise SystemExit('call '+f)
    if 'g_trampoline_fn' in s: return 'return true;'
    if 'ctx->vr' in s:
        t=re.fullmatch(r'\{ uint64_t ea = \((.*)\) & ~0xFULL; vm_raw_ld16\(&ctx->vr\[(\d+)\], ea\); \}',s)
        if t: return '%s = n_ld((uint32_t)(%s) & ~15u);'%(v(t[2]),gp(t[1]))
        t=re.fullmatch(r'\{ uint64_t ea = \((.*)\) & ~0xFULL; vm_raw_st16\(ea, &ctx->vr\[(\d+)\]\); \}',s)
        if t: return 'n_st((uint32_t)(%s) & ~15u, %s);'%(gp(t[1]),v(t[2]))
        t=re.fullmatch(r'\{ uint64_t ea = (.*?); uint32_t sh = .*? uint8_t\* d = \(uint8_t\*\)&ctx->vr\[(\d+)\]; for \(int i = 0; i < 16; i\+\+\) d\[i\] = (.*?); \}',s)
        if t:
            if t[3]=='(sh + (uint32_t)i < 16) ? m[sh + i] : 0': return '%s = n_lvlx((uint32_t)(%s));'%(v(t[2]),gp(t[1]))
            if t[3]=='((uint32_t)i >= 16u - sh) ? m[i - (int)(16u - sh)] : 0': return '%s = n_lvrx((uint32_t)(%s));'%(v(t[2]),gp(t[1]))
        t=re.fullmatch(r'\{ uint8_t b = \(uint8_t\)\(\((.*)\) & 0xF\); for \(int i = 0; i < 16; i\+\+\) \(\(uint8_t\*\)&ctx->vr\[(\d+)\]\)\[i\] = b \+ i; \}',s)
        if t: return '%s = n_lvsl((uint32_t)(%s));'%(v(t[2]),gp(t[1]))
        t=re.fullmatch(r'(?:\(void\))?vmx_(\w+)\(&ctx->vr\[(\d+)\], (.*)\);',s)
        if t:
            op,d,rest=t[1],t[2],t[3]; a=re.findall(r'&ctx->vr\[(\d+)\]',rest); extra=re.sub(r'&ctx->vr\[\d+\]|&?ctx->vscr|[, ]','',rest)
            if extra not in('','0'): raise SystemExit('operand '+s)
            if op not in OPS or len(a)!=OPS[op]: raise SystemExit('operation '+s)
            return '%s = n_%s(%s);'%(v(d),op,', '.join(map(v,a)))
        t=re.fullmatch(r'\{ uint32_t\* d = \(uint32_t\*\)&ctx->vr\[(\d+)\]; uint32_t val = \(\(uint32_t\*\)&ctx->vr\[(\d+)\]\)\[(\d)\]; d\[0\] = d\[1\] = d\[2\] = d\[3\] = val; \}',s)
        if t: return '%s = _mm_shuffle_epi32(%s, %d);'%(v(t[1]),v(t[2]),int(t[3])*0x55)
        t=re.fullmatch(r'\{ uint32_t v\[4\]; for\(int i=0;i<4;i\+\+\) v\[i\]=\(uint32_t\)\(int32_t\)(-?\d+); ppu_vstu4\(&ctx->vr\[(\d+)\],v\); \}',s)
        if t: return '%s = n_w(_mm_set1_epi32(%s));'%(v(t[2]),t[1])
        k=re.findall(r'&ctx->vr\[(\d+)\]',s); z=re.sub(r'&ctx->vr\[\d+\]','#',s); z=re.sub(r'\s+','',z)
        U='{uint64_t*d=(uint64_t*)#;uint64_t*a=(uint64_t*)#;uint64_t*b=(uint64_t*)#;'
        for op,x in(('_mm_and_si128','&'),('_mm_or_si128','|'),('_mm_xor_si128','^')):
            if z in(U+'d[0]=a[0]%sb[0];d[1]=a[1]%sb[1];}'%(x,x),U+'for(inti=0;i<2;i++)d[i]=a[i]%sb[i];}'%x): return '%s = %s(%s, %s);'%(v(k[0]),op,v(k[1]),v(k[2]))
        if z==U+'uint64_t*c=(uint64_t*)#;d[0]=(a[0]&~c[0])|(b[0]&c[0]);d[1]=(a[1]&~c[1])|(b[1]&c[1]);}': return '%s = n_sel(%s, %s, %s);'%(v(k[0]),v(k[1]),v(k[2]),v(k[3]))
        if z.startswith('{constuint8_t*a=(constuint8_t*)#;constuint8_t*b=(constuint8_t*)#;uint8_td[16];for(inti=0;i<4;i++)') and z.endswith('memcpy(#,d,16);}'):
            for x,op in(('x+y','add'),('x-y','sub')):
                if '(uint32_t)(%s)'%x in z: return '%s = n_w(_mm_%s_epi32(n_w(%s), n_w(%s)));'%(v(k[2]),op,v(k[0]),v(k[1]))
        if z=='{uint8_t*a=(uint8_t*)#;uint8_t*b=(uint8_t*)#;uint8_t*c=(uint8_t*)#;uint8_t*d=(uint8_t*)#;uint8_ttmp[16];for(inti=0;i<16;i++){uint8_tsel=c[i]&0x1F;tmp[i]=(sel<16)?a[sel]:b[sel-16];}memcpy(d,tmp,16);}':
            return '%s = n_perm(%s, %s, %s);'%(v(k[3]),v(k[0]),v(k[1]),v(k[2]))
        raise SystemExit('vector statement not known: '+s[:300])
    return gp(s)
OPS=dict(vmaddfp=3,vaddfp=2,vcfsx=1,vcfux=1,vctsxs=1,vrlw=2,vslw=2,vsrw=2,vsraw=2,vpkswss=2,vpkuwus=2,vpkuwum=2,vupksh=1,vcmpgtuw=2,vcmpgtsw=2,vcmpequw=2)
def gp(s):
    s=s.replace('ctx->gpr[','g[').replace('ctx->cr','cr').replace('ctx->xer','xer').replace('ctx->ctr','ctr').replace('ctx->lr','lr')
    s=re.sub(r'\bvm_(read|write)(8|16|32|64)\(',r'n_\1\2(',s)
    if 'ctx' in s: raise SystemExit('left over: '+s[:200])
    return s
def make(g, n, start=None):
    L=body(g, n)
    if start: L=L[next(i for i,l in enumerate(L) if l.startswith(start+':')):]
    # follow the code from its start: only what can be reached is translated
    lab_at={l.strip()[:-1]:i for i,l in enumerate(L) if re.fullmatch(r'loc_\w+:',l.strip())}; seen=set(); todo=[0]
    while todo:
        i=todo.pop()
        while i<len(L) and i not in seen:
            seen.add(i); x=L[i].strip()
            for q in re.findall(r'goto (loc_\w+)',x):
                if q not in lab_at: raise SystemExit('label missing: '+q)
                todo.append(lab_at[q])
            if 'g_trampoline_fn = (' in x or re.match(r'(goto|return)\b',x): break
            i+=1
    keep=[]
    for i in sorted(seen):
        t=stmt(L[i],n)
        if t: keep.append(t+';' if t.endswith(':') else '    '+t)
    lab=[k[:-2] for k in keep if k.startswith('loc_')]
    txt='\n'.join(keep); miss={m for m in re.findall(r'goto (loc_\w+)',txt)}-set(lab)
    if miss: raise SystemExit('labels missing: %s'%miss)
    vs=sorted({int(x) for x in re.findall(r'\bv(\d+)\b',txt)})
    dec=('    __m128i '+', '.join('v%d = _mm_setzero_si128()'%x for x in vs)+';\n') if vs else ''
    return dec,txt,lab

def translate(src, functions, helpers=()):
    """C++ for `functions`, [(name, address, first label or None)], and for `helpers`, addresses of small functions they call. src is the generated
    source that holds them. Each becomes static bool name(const uint64_t* gpr): false when it needs the lifted version."""
    g = src.replace('\r\n', '\n'); out = [OPERATIONS]
    for n in helpers:
        d, t, _ = make(g, n)
        out.append('static inline void n_%s(uint64_t* g) {\n    uint64_t lr = 0; (void)lr;\n%s\n}\n' % (n, t.replace('return true;', 'return;')))
    for name, n, start in functions:
        d, t, _ = make(g, n, start)
        out.append('static __attribute__((noinline)) bool %s(const uint64_t* gin) {\n    uint64_t g[32]; memcpy(g, gin, sizeof g); uint32_t cr = 0, xer = 0; uint64_t ctr = 0, lr = 0; (void)lr; (void)ctr; (void)xer;\n%s%s\n}\n' % (name, d, t))
    return '\n'.join(out)
