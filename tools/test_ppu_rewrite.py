"""tools/ppu_rewrite.py: its vector helpers against the code they replace, functions in the lifter's shapes before and after
the rewrite on the same random inputs (for SSE4.1 and for AVX2), its counts, its switches and what it refuses. Needs no game file.

The helper checks are the ones of the speed package the rewrites come from (its cheap_vmx_test.cpp, and the random cases it names for
the shuffles and for vrsqrtefp / vrefp), with fewer cases so that they run in seconds: NCAA_TEST_CASES=6000000 runs them in full."""
import os, re, shutil, subprocess, sys, tempfile, unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import ppu_rewrite as R

GCC = os.environ.get('CC') or next((g for g in (r'C:\msys64\ucrt64\bin\g++.exe', shutil.which('g++')) if g and os.path.exists(g)), None)
VMX = os.path.join(ROOT, 'external', 'ps3recomp', 'runtime', 'ppu')
CASES = int(os.environ.get('NCAA_TEST_CASES') or 300000)
CPUS = (('SSE4.1', ['-msse4.1']), ('AVX2', ['-msse4.1', '-mavx2', '-mfma']))
FLAGS = ['-O2', '-std=gnu++20', '-ffp-contract=off', '-fno-strict-aliasing', '-fwrapv', '-w']


def build(d, name, sources, more):
    """Compile and run; returns what the program printed."""
    exe = os.path.join(d, name + '.exe')
    env = dict(os.environ, PATH=os.path.dirname(GCC) + os.pathsep + os.environ.get('PATH', ''))
    c = subprocess.run([GCC] + FLAGS + more + sources + ['-o', exe], capture_output=True, text=True, env=env)
    if c.returncode: raise AssertionError(name + ' does not compile:\n' + c.stderr[-3000:])
    r = subprocess.run([exe], capture_output=True, text=True, env=env)
    if r.returncode: raise AssertionError(name + ' failed:\n' + (r.stdout + r.stderr)[-3000:])
    return r.stdout


# --- the helpers against the code they replace ----------------------------------------------------------------------------
HELPERS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <immintrin.h>
#define CHEAP_VMX_TEST
#include "ppu_vmx.h"
static uint8_t mem[4096] __attribute__((aligned(16))); static uint8_t* vm_base = mem;
#include "ppu_simd.h"
#include "ppu_vmx_fast.h"
#include "cheap_vmx.h"
static uint64_t s = 88172645463325252ull; static uint32_t rn() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (uint32_t)(s >> 16); }
static uint32_t word() {
    static const uint32_t sp[] = {0,0x80000000,0x7F800000,0xFF800000,0x7FC00000,0xFFC00000,0x7F800001,0xFFA12345,1,0x807FFFFF,0x3F800000,0xBF800000,0x4F000000,0xCF000000,0x4EFFFFFF,0x7FFFFFFF,0xFFFFFFFF,31,32,0x7F7FFFFF};
    uint32_t r = rn(); if (r % 3 == 0) return sp[rn() % 20]; if (r % 3 == 1) return 0x3F000000u + (rn() & 0x81FFFFFFu); return rn(); }
/* Float bits for VSCR[NJ]: zeros, denormals, the smallest normal numbers, tiny ones (their products and differences land below the
 * normal range), huge ones, infinities, NaNs and ordinary numbers. */
static uint32_t fw() {
    static const uint32_t sp[] = {0,0x80000000,1,0x80000001,0x007FFFFF,0x807FFFFF,0x00800000,0x80800000,0x00800001,0x00FFFFFF,0x7F7FFFFF,0xFF7FFFFF,0x7F800000,0xFF800000,0x7FC00000,0xFFC00000,0x7F800001,0xFFA12345,0x3F800000,0xBF800000};
    const uint32_t r = rn(), m = rn() & 0x807FFFFFu;
    switch (r % 8) {
    case 0: return sp[rn() % 20];
    case 1: return m;                                   /* a denormal, seldom a zero */
    case 2: return m | (1u + rn() % 3) << 23;           /* the three smallest exponents */
    case 3: return m | (1u + rn() % 60) << 23;          /* tiny */
    case 4: return m | (40u + rn() % 60) << 23;         /* two of them multiplied are near the smallest normal number */
    case 5: return m | (254u - rn() % 30) << 23;        /* huge */
    case 6: return 0x3F000000u + (rn() & 0x81FFFFFFu);  /* ordinary */
    default: return rn(); } }
int bad; long differs[8];
#define T2(n, X, Y) { uint8_t p[16], q[16]; X; Y; if (memcmp(p, q, 16)) { if (bad++ < 20) printf("DIFF %s\n", n); } }
/* one helper against the lane form of ppu_vmx.h, with VSCR[NJ] clear and set, the result over an operand too; and how often NJ changes the result */
#define TN(k, n, REF, NEW, ALIAS) { uint8_t p[2][16], q[16]; for (int j = 0; j < 2; j++) { const uint32_t nj = j ? 0x10000u : 0u; uint8_t* const P = p[j]; REF; NEW; \
        if (memcmp(P, q, 16)) { if (bad++ < 20) printf("DIFF %s with VSCR %x\n", n, nj); } \
        memcpy(q, fa, 16); ALIAS; if (memcmp(P, q, 16)) { if (bad++ < 20) printf("DIFF %s in place with VSCR %x\n", n, nj); } } differs[k] += memcmp(p[0], p[1], 16) != 0; }
#if defined(__FMA__)   /* what the rewritten code runs: with the instruction ppu_vmx.h's own four-lane form, without it the copy kept out of line */
#define RUN_vmaddfp vmx_vmaddfp
#define RUN_vnmsubfp vmx_vnmsubfp
#else
#define RUN_vmaddfp cv_vmaddfp
#define RUN_vnmsubfp cv_vnmsubfp
#endif
int main() {
    for (long k = 0; k < CASES; k++) {
        uint8_t a[16], b[16], c[16]; for (int i = 0; i < 4; i++) { uint32_t x = word(), y = (rn() & 7) ? word() : x, z = rn(); memcpy(a + 4*i, &x, 4); memcpy(b + 4*i, &y, 4); memcpy(c + 4*i, &z, 4); }
        if (k & 1) { for (int i = 0; i < 4; i++) { uint32_t t; memcpy(&t, a+4*i, 4); t = __builtin_bswap32(t); memcpy(a+4*i, &t, 4); memcpy(&t, b+4*i, 4); t = __builtin_bswap32(t); memcpy(b+4*i, &t, 4); } }
        const unsigned u = rn() & 31; uint32_t vs = 0, r1, r2;
        /* step cheap: cheap_vmx.h against ppu_vmx.h with VSCR[NJ] clear */
        T2("vaddfp", vmx_vaddfp(p, a, b, 0), cv_vaddfp(q, a, b, 0)) T2("vsubfp", vmx_vsubfp(p, a, b, 0), cv_vsubfp(q, a, b, 0))
#define TC(n) T2(#n, r1 = vmx_##n(p, a, b), r2 = cv_##n(q, a, b)) if (r1 != r2) { if (bad++ < 20) printf("CR6 %s %x %x\n", #n, r1, r2); }
        TC(vcmpgtfp) TC(vcmpgefp) TC(vcmpeqfp) TC(vcmpequw) TC(vcmpgtsw) TC(vcmpgtuw)
        T2("vcfsx", vmx_vcfsx(p, b, u), cv_vcfsx(q, b, u)) T2("vcfux", vmx_vcfux(p, b, u), cv_vcfux(q, b, u)) T2("vctsxs", vmx_vctsxs(p, b, u, &vs), cv_vctsxs(q, b, u, &vs))
        T2("vslw", vmx_vslw(p, a, b), cv_vslw(q, a, b)) T2("vsrw", vmx_vsrw(p, a, b), cv_vsrw(q, a, b)) T2("vsraw", vmx_vsraw(p, a, b), cv_vsraw(q, a, b))
#if !defined(__FMA__)
        T2("vmaddfp", vmx_vmaddfp(p, a, b, c, 0), cv_vmaddfp(q, a, b, c, 0)) T2("vnmsubfp", vmx_vnmsubfp(p, a, b, c, 0), cv_vnmsubfp(q, a, b, c, 0))
#endif
        /* step vmx: four lanes at once against the lane forms, with and without VSCR[NJ], NaNs and denormals among the inputs */
        for (uint32_t nj = 0; nj <= 0x10000u; nj += 0x10000u) {
            T2("vrsqrtefp", vmx_vrsqrtefp(p, a, nj), ppu_vrsqrtefp4(q, a, nj)) T2("vrefp", vmx_vrefp(p, b, nj), ppu_vrefp4(q, b, nj)) }
        /* VSCR[NJ], which step cheap hands every float helper as a constant (0x10000; 0 with NCAA_REWRITE_SKIP=nj): denormals count as zero.
         * Every helper the rewritten code runs in place of the lifter's, on operands with denormals, zeros, tiny, huge, NaN and ordinary numbers. */
        uint8_t fa[16], fb[16], fc[16];
        for (int i = 0; i < 4; i++) { uint32_t x = fw(), y = fw(), z = fw(); const uint32_t r = rn();
            if (r % 8 == 0) y = (x ^ 0x80000000u) + (rn() % 5) - 2; else if (r % 8 == 1) y = x + (rn() % 5) - 2;      /* a sum or a difference of a few last bits */
            if ((r >> 8) % 4 == 0) { const int ex = (int)((x >> 23) & 255u), ez = 128 - ex + (int)(rn() % 30) - 20;   /* a product near the smallest normal number */
                z = (z & 0x807FFFFFu) | (uint32_t)(ez < 1 ? 1 : ez > 254 ? 254 : ez) << 23; }
            vmx_sw(fa, i, x); vmx_sw(fb, i, y); vmx_sw(fc, i, z); }
        TN(0, "vaddfp", vmx_vaddfp_lanes(P, fa, fb, nj), cv_vaddfp(q, fa, fb, nj), cv_vaddfp(q, q, fb, nj))
        TN(1, "vsubfp", vmx_vsubfp_lanes(P, fa, fb, nj), cv_vsubfp(q, fa, fb, nj), cv_vsubfp(q, q, fb, nj))
        TN(2, "vmaddfp", vmx_vmaddfp_lanes(P, fa, fb, fc, nj), RUN_vmaddfp(q, fa, fb, fc, nj), RUN_vmaddfp(q, q, fb, fc, nj))
        TN(3, "vnmsubfp", vmx_vnmsubfp_lanes(P, fa, fb, fc, nj), RUN_vnmsubfp(q, fa, fb, fc, nj), RUN_vnmsubfp(q, q, fb, fc, nj))
        TN(4, "vrefp", vmx_vrefp(P, fa, nj), ppu_vrefp4(q, fa, nj), ppu_vrefp4(q, q, nj))
        TN(5, "vrsqrtefp", vmx_vrsqrtefp(P, fa, nj), ppu_vrsqrtefp4(q, fa, nj), ppu_vrsqrtefp4(q, q, nj))
        /* these do not look at VSCR in ppu_vmx.h: the same operands, as they are */
#define TD(n) T2("denormals, " #n, r1 = vmx_##n(p, fa, fb), r2 = cv_##n(q, fa, fb)) if (r1 != r2) { if (bad++ < 20) printf("CR6 denormals, %s %x %x\n", #n, r1, r2); }
        TD(vcmpgtfp) TD(vcmpgefp) TD(vcmpeqfp)
        T2("denormals, vctsxs", vmx_vctsxs(p, fa, u, &vs), cv_vctsxs(q, fa, u, &vs))
        if (k < 200000) {
            /* steps simd and cheap: the shuffles against the lifter's byte loops */
            for (int i = 0; i < 64; i++) mem[i] = (uint8_t)rn(); const uint32_t ea = rn() & 31, sh = ea & 15; const uint8_t* m = mem + (ea & ~15u);
            T2("cv_lvlx", { for (uint32_t i = 0; i < 16; i++) p[i] = i + sh < 16 ? m[i + sh] : 0; }, cv_lvlx(mem, q, ea))
            T2("cv_lvrx", { for (uint32_t i = 0; i < 16; i++) p[i] = i + sh >= 16 ? m[i + sh - 16] : 0; }, cv_lvrx(mem, q, ea))
            T2("ppu_lvlx", { for (int i = 0; i < 16; i++) p[i] = (sh + (uint32_t)i < 16) ? m[sh + i] : 0; }, ppu_lvlx(q, ea))
            T2("ppu_lvrx", { for (int i = 0; i < 16; i++) p[i] = ((uint32_t)i >= 16u - sh) ? m[i - (int)(16u - sh)] : 0; }, ppu_lvrx(q, ea))
            T2("ppu_vperm", { for (int i = 0; i < 16; i++) { uint8_t sel = c[i] & 0x1F; p[i] = (sel < 16) ? a[sel] : b[sel - 16]; } }, ppu_vperm(q, a, b, c))
            { uint8_t p[16], q[16]; for (int i = 0; i < 16; i++) { uint8_t sel = c[i] & 0x1F; p[i] = (sel < 16) ? a[sel] : b[sel - 16]; }      /* the result over an operand */
              memcpy(q, c, 16); ppu_vperm(q, a, b, q); if (memcmp(p, q, 16) && bad++ < 20) printf("DIFF ppu_vperm in place\n"); }
        }
    }
    printf("NJ changes");      /* of CASES results, how many VSCR[NJ] changed: the operands above do reach it */
    for (int i = 0; i < 6; i++) printf(" %ld", differs[i]);
    printf("\nbad %d\n", bad); return bad != 0;
}
'''

# --- a small tree in the shapes the lifter and tools/ppu_hotfix.py write ----------------------------------------------------
HEADER = r'''/* test fixture in the shape of the generated ppu_recomp.h */
#pragma once
#include <stdint.h>
#include <string.h>
typedef union { uint8_t b[16]; uint32_t w[4]; uint64_t d[2]; } ppu_vr;
typedef struct ppu_context {
    uint64_t gpr[32]; double fpr[32]; ppu_vr vr[32] __attribute__((aligned(16)));
    uint32_t cr; uint64_t lr; uint64_t ctr; uint32_t xer; uint32_t fpscr; uint32_t vscr; uint64_t cia; uint64_t thread_id;
    char     resv_pad0[64];
    uint64_t reserve_addr; uint64_t reserve_value; int reserve_valid;
    uint64_t reserve_ver;
    char     resv_pad1[64];
    uint32_t vrsave;
} ppu_context;
extern "C" {
uint8_t  vm_read8 (uint64_t addr); uint16_t vm_read16(uint64_t addr); uint32_t vm_read32(uint64_t addr); uint64_t vm_read64(uint64_t addr);
void vm_write8 (uint64_t addr, uint8_t val); void vm_write16(uint64_t addr, uint16_t val); void vm_write32(uint64_t addr, uint32_t val); void vm_write64(uint64_t addr, uint64_t val);
int ppu_stwcx32(uint64_t addr, uint32_t expected, uint32_t val); int ppu_stdcx64(uint64_t addr, uint64_t expected, uint64_t val);
extern uint8_t* vm_base;
#define VM_RAW_LD(T, ea) ({ const uint8_t* _p = vm_base + (uint32_t)(ea); T _v; memcpy(&_v, _p, sizeof(T)); _v; })
#define VM_RAW_ST(T, ea, val) do { uint8_t* _p = vm_base + (uint32_t)(ea); T _v = (val); memcpy(_p, &_v, sizeof(T)); } while (0)
static inline void vm_raw_ld16(void* dst, uint64_t ea) { memcpy(dst, vm_base + (uint32_t)ea, 16); }
extern int g_vec_watch; void ppu_vec_st_watch(uint64_t ea, const void* src);
static inline void vm_raw_st16(uint64_t ea, const void* src) { memcpy(vm_base + (uint32_t)ea, src, 16); }
extern uint32_t ppu_hle_inject_base;
extern volatile uint64_t* g_resv_ver;
static inline uint64_t ppu_resv_ver(uint64_t ea)
{ return __atomic_load_n(g_resv_ver + (size_t)((((uint32_t)ea) >> 7) & 4095u) * 8u, __ATOMIC_ACQUIRE); }
extern const unsigned char* g_spu_coh_bits;
}
typedef struct ppu_mm { uint8_t* vb; } ppu_mm;
static inline ppu_mm ppu_mm_take(void) { ppu_mm m; m.vb = vm_base; return m; }
static inline uint8_t  vm_read8_mm (const ppu_mm* m, uint64_t a) { return m->vb[(uint32_t)a]; }
static inline uint16_t vm_read16_mm(const ppu_mm* m, uint64_t a) { uint16_t v; memcpy(&v, m->vb + (uint32_t)a, 2); return __builtin_bswap16(v); }
static inline uint32_t vm_read32_mm(const ppu_mm* m, uint64_t a) { uint32_t v; memcpy(&v, m->vb + (uint32_t)a, 4); return __builtin_bswap32(v); }
static inline uint64_t vm_read64_mm(const ppu_mm* m, uint64_t a) { uint64_t v; memcpy(&v, m->vb + (uint32_t)a, 8); return __builtin_bswap64(v); }
static inline void vm_write8_mm (const ppu_mm* m, uint64_t a, uint8_t v)  { m->vb[(uint32_t)a] = v; }
static inline void vm_write16_mm(const ppu_mm* m, uint64_t a, uint16_t v) { v = __builtin_bswap16(v); memcpy(m->vb + (uint32_t)a, &v, 2); }
static inline void vm_write32_mm(const ppu_mm* m, uint64_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(m->vb + (uint32_t)a, &v, 4); }
static inline void vm_write64_mm(const ppu_mm* m, uint64_t a, uint64_t v) { v = __builtin_bswap64(v); memcpy(m->vb + (uint32_t)a, &v, 8); }
/* Outside a lifted function: a fresh copy per access. */
extern "C" void lv2_syscall(ppu_context* ctx);
void func_00010000(ppu_context* ctx);
void func_00010400(ppu_context* ctx);
void func_00010600(ppu_context* ctx);
void func_01406484(ppu_context* ctx);
void func_014064D0(ppu_context* ctx);
'''

PREAMBLE = r'''/* test fixture in the shape of a generated source file */
#include "ppu_recomp.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

static inline double ppu_fp_quiet(double x)
{
    uint64_t b; memcpy(&b, &x, 8);
    b |= 0x0008000000000000ULL;
    memcpy(&x, &b, 8);
    return x;
}
static inline double ppu_fp_default_qnan(void)
{
    uint64_t q = 0x7FF8000000000000ULL; double d;
    memcpy(&d, &q, 8);
    return d;
}
#ifndef PPU_FAST_FP
static inline double ppu_fp_bin(double a, double b, double r)
{
    if (a != a) return ppu_fp_quiet(a);
    if (b != b) return ppu_fp_quiet(b);
    if (r != r) return ppu_fp_default_qnan();
    return r;
}
#else
static inline double ppu_fp_bin(double a, double b, double r) { (void)a; (void)b; return r; }
#endif
static inline double ppu_fadd(double a, double b) { return ppu_fp_bin(a, b, a + b); }
static inline double ppu_fsub(double a, double b) { return ppu_fp_bin(a, b, a - b); }
static inline double ppu_fmul(double a, double b) { return ppu_fp_bin(a, b, a * b); }
static inline double ppu_fdiv(double a, double b) { return ppu_fp_bin(a, b, a / b); }
static inline double ppu_fmadd_core(double a, double c, double b, int neg_b, int neg_res)
{
#ifndef PPU_FAST_FP
    if (a != a) return ppu_fp_quiet(a);
    if (b != b) return ppu_fp_quiet(b);
    if (c != c) return ppu_fp_quiet(c);
    double r = fma(a, c, neg_b ? -b : b);
    if (r != r) return ppu_fp_default_qnan();
#else
    double r = fma(a, c, neg_b ? -b : b);
#endif
    return neg_res ? -r : r;
}
static inline double ppu_fp_single(double r)
{
    return (double)(float)r;
}
static inline double ppu_frsp(double b)
{
    if (b != b) {
        double q = ppu_fp_quiet(b);
        uint64_t u; memcpy(&u, &q, 8);
        u &= ~((1ull << 29) - 1);
        memcpy(&q, &u, 8);
        return q;
    }
    return (double)(float)b;
}
static inline uint32_t ppu_vbswap32(uint32_t x) {
    return (x >> 24) | ((x >> 8) & 0xFF00u) | ((x << 8) & 0xFF0000u) | (x << 24);
}
static inline void ppu_vstu4(void* v, const uint32_t in[4]) {
    uint8_t* p = (uint8_t*)v;
    for (int i = 0; i < 4; i++) { uint32_t b = ppu_vbswap32(in[i]); memcpy(p + i*4, &b, 4); }
}

#include "ppu_vmx.h"   /* exact VMX semantics (runtime/ppu/ppu_vmx.h) */

extern "C" void ps3_indirect_call(ppu_context* ctx);
extern "C" void ps3_hle_call(unsigned int nid, ppu_context* ctx);
extern "C" void (*g_trampoline_fn)(void*);
#define DRAIN_TRAMPOLINE(ctx) do { \
    while (g_trampoline_fn) { \
        void(*_tf)(void*) = g_trampoline_fn; \
        g_trampoline_fn = 0; \
        _tf((void*)(ctx)); \
    } \
} while(0)

#define PPU_MM_SNAP const ppu_mm _mm = ppu_mm_take(); (void)_mm;
#define vm_read8(a)  vm_read8_mm(&_mm, a)
#define vm_read16(a) vm_read16_mm(&_mm, a)
#define vm_read32(a) vm_read32_mm(&_mm, a)
#define vm_read64(a) vm_read64_mm(&_mm, a)
#define vm_write8(a, v)  vm_write8_mm(&_mm, a, v)
#define vm_write16(a, v) vm_write16_mm(&_mm, a, v)
#define vm_write32(a, v) vm_write32_mm(&_mm, a, v)
#define vm_write64(a, v) vm_write64_mm(&_mm, a, v)

static inline int64_t ppc_sraw(uint32_t* xer, int32_t rs, int n) {
    int sh = n & 0x3F;
    uint32_t so = (sh == 0) ? 0u : ((sh >= 32) ? (uint32_t)rs : ((uint32_t)rs & (((uint32_t)1u << sh) - 1u)));
    uint32_t ca = (rs < 0 && so != 0u) ? 1u : 0u;
    *xer = (*xer & ~(1u << 29)) | (ca << 29);
    return (int64_t)((sh >= 32) ? (rs >> 31) : (rs >> sh));
}

'''


def cmp(kind, a, b, shift):
    test = '(a != a || b != b) ? 1 : (a < b) ? 8 : (a > b) ? 4 : 2' if kind == 'double' else '((a < b) ? 8 : (a > b) ? 4 : 2) | ((ctx->xer >> 31) & 1u)'
    return '        { %s a = %s; %s b = %s; uint32_t cr_val = %s; ctx->cr = (ctx->cr & ~(0xFu << %d)) | (cr_val << %d); }' % (kind, a, kind, b, test, shift, shift)


CARRY = 'ctx->xer = (ctx->xer & ~(1u << 29)) | '
ADDIC = '        { uint64_t _a = ctx->gpr[%d]; uint64_t _r = _a + (uint64_t)(int64_t)(%d); ctx->gpr[%d] = _r; ' + CARRY + '((_r < _a) ? (1u << 29) : 0u); }'
ADDZE = '        { uint64_t ca = (ctx->xer >> 29) & 1; uint64_t result = ctx->gpr[%d] + ca; ' + CARRY + '((result < ctx->gpr[%d]) ? (1u << 29) : 0); ctx->gpr[%d] = result; }'
VR = '&ctx->vr[%d]'


def ari(d, a, b, n, width, op):
    k = width // 8; t = 'uint%d_t' % width
    return ('        { const uint8_t* a=(const uint8_t*)&ctx->vr[%d]; const uint8_t* b=(const uint8_t*)&ctx->vr[%d]; uint8_t d[16]; for(int i=0;i<%d;i++){ %s x=0,y=0; '
            'for(int k=0;k<%d;k++){ x=(%s)((x<<8)|a[i*%d+k]); y=(%s)((y<<8)|b[i*%d+k]); } %s r=(%s)(x%sy); for(int k=0;k<%d;k++) d[i*%d+k]=(uint8_t)(r>>(8*(%d-1-k))); } memcpy(&ctx->vr[%d], d, 16); }'
            % (a, b, n, t, k, t, k, t, k, t, t, op, k, k, k, d))


def u64(d, a, b, text): return '        { uint64_t* d%s(uint64_t*)&ctx->vr[%d]; uint64_t* a%s(uint64_t*)&ctx->vr[%d]; uint64_t* b%s(uint64_t*)&ctx->vr[%d]; %s }' % (text[0], d, text[0], a, text[0], b, text[1])


def merge(d, a, b, i, j):
    return ('        { uint32_t* d=(uint32_t*)&ctx->vr[%d]; uint32_t* a=(uint32_t*)&ctx->vr[%d]; uint32_t* b=(uint32_t*)&ctx->vr[%d]; uint32_t t[4]; t[0]=a[%d]; t[1]=b[%d]; t[2]=a[%d]; t[3]=b[%d]; memcpy(d, t, 16); }'
            % (d, a, b, i, i, j, j))


FILE0 = PREAMBLE + '\n'.join([
    # integers and flags; it leaves cr2 and cr4 changed, so nothing here calls it
    'void func_00010000(ppu_context* ctx) {', '    PPU_MM_SNAP',
    cmp('int64_t', '(int32_t)ctx->gpr[3]', '(int64_t)0', 28),
    '        if (((ctx->cr >> 29) & 1)) goto loc_00010020;',
    cmp('uint64_t', '(uint32_t)ctx->gpr[4]', '(uint64_t)0x22', 24),
    '        { uint32_t a = (ctx->cr >> (31 - 0)) & 1; uint32_t b = (ctx->cr >> (31 - 5)) & 1; ctx->cr = (ctx->cr & ~(1u << (31 - 2))) | ((a | (~b & 1)) << (31 - 2)); }',
    ADDIC % (5, -1, 6), ADDZE % (7, 7, 7),
    '        ctx->gpr[8] = ppc_sraw(&ctx->xer, (int32_t)ctx->gpr[9], 2);', ADDZE % (10, 10, 10),
    'loc_00010020:',
    (ADDIC % (11, 0, 28)) + ' { int64_t _r = (int64_t)ctx->gpr[28]; uint32_t _c = (_r < 0) ? 8u : (_r > 0) ? 4u : 2u; _c |= (uint32_t)((ctx->xer >> 31) & 1u); ctx->cr = (ctx->cr & 0x0FFFFFFFu) | (_c << 28); }',
    '        { uint32_t field = (ctx->cr >> 28) & 0xF; ctx->cr = (ctx->cr & ~(0xFu << 4)) | (field << 4); }',
    cmp('int64_t', '(int32_t)ctx->gpr[12]', '(int32_t)ctx->gpr[13]', 20),
    '        ctx->gpr[14] = ctx->cr;',
    '        if ((!((ctx->cr >> 21) & 1))) goto loc_00010040;',
    '        ctx->gpr[15] = (int64_t)(int32_t)(7);', '        return;',
    'loc_00010040:',
    '        ctx->cr = (ctx->cr & 0xFFFF0FFFu) | ((uint32_t)ctx->gpr[16] & 0x0000F000u);',
    '        if (((ctx->cr >> 14) & 1)) return;',
    '        ctx->gpr[15] = (int64_t)(int32_t)(9);',
    '        ctx->cr = (uint32_t)ctx->gpr[17];', '        ctx->gpr[18] = ctx->cr;', '        return;', '}', '',
    # loads and stores
    'void func_00010100(ppu_context* ctx) {', '    PPU_MM_SNAP',
    '        vm_write64(ctx->gpr[1] + -0x90, ctx->gpr[14]);', '        vm_write64(ctx->gpr[1] + 0x70, ctx->gpr[15]);',
    '        ctx->gpr[5] = vm_read32(ctx->gpr[3] + 0x8);', '        ctx->gpr[6] = (int64_t)(int16_t)vm_read16(ctx->gpr[3] + 0x2);',
    '        ctx->gpr[7] = vm_read8(ctx->gpr[3] + 0x1);', '        ctx->gpr[8] = vm_read64(ctx->gpr[3] + 0x10);',
    '        vm_write8(ctx->gpr[4] + 0x3, ctx->gpr[5]);', '        vm_write16(ctx->gpr[4] + 0x6, ctx->gpr[6]);',
    '        vm_write32(ctx->gpr[4] + 0x8, ctx->gpr[7]);', '        vm_write64(ctx->gpr[4] + 0x11, ctx->gpr[8]);',
    '        vm_write32(ctx->gpr[22] + 0x0, ctx->gpr[5]);', '        vm_write8(ctx->gpr[22] + 0x7, ctx->gpr[6]);', '        vm_write64(ctx->gpr[22] + 0x8, ctx->gpr[7]);',
    '        { uint64_t ea = (ctx->gpr[3] + ctx->gpr[9]); uint32_t raw = VM_RAW_LD(uint32_t, ea); ctx->gpr[10] = raw; }',
    '        { uint64_t ea = (ctx->gpr[4] + ctx->gpr[9]); ea &= ~3ULL; { uint32_t _e; memcpy(&_e, (const uint8_t*)&ctx->vr[3] + (ea & 15), 4); VM_RAW_ST(uint32_t, ea, _e); } }',
    '        { uint64_t _ea = ctx->gpr[4] + 0x40; vm_write32(_ea + 0, (uint32_t)ctx->gpr[14]); vm_write32(_ea + 4, (uint32_t)ctx->gpr[15]); }',
    '        { float ftmp = (float)ctx->fpr[4]; uint32_t tmp; memcpy(&tmp, &ftmp, 4); vm_write32(ctx->gpr[4] + 0x50, tmp); }',
    '        { uint64_t ea = ctx->gpr[3] + ctx->gpr[9]; ctx->reserve_ver = ppu_resv_ver(ea); ctx->gpr[11] = vm_read32(ea); ctx->reserve_addr = (uint32_t)ea; ctx->reserve_value = ctx->gpr[11]; }',
    '        ctx->gpr[12] = ctx->gpr[11] + (int64_t)(1);',
    '        { uint64_t ea = ctx->gpr[3] + ctx->gpr[9]; int _sc = (ctx->reserve_addr == (uint32_t)ea) && ppu_stwcx32(ea, (uint32_t)ctx->reserve_value, (uint32_t)ctx->gpr[12]); '
    'ctx->cr = (ctx->cr & ~(0xFu << 28)) | (_sc ? (2u << 28) : 0u) | ((ctx->xer >> 31) << 28); ctx->reserve_addr = 0; }',
    '        if ((!((ctx->cr >> 29) & 1))) goto loc_00010180;',
    '        ctx->gpr[13] = (int64_t)(int32_t)(1);',
    'loc_00010180:',
    '        ctx->gpr[16] = vm_read32(ctx->gpr[23] + 0x0);', '        return;', '}', '',
    # vectors
    'void func_00010200(ppu_context* ctx) {', '    PPU_MM_SNAP',
    '        { uint64_t ea = ((ctx->gpr[3] + ctx->gpr[9])) & ~0xFULL; vm_raw_ld16(&ctx->vr[2], ea); }',
    '        { uint64_t ea = (ctx->gpr[3] + ctx->gpr[10]); uint32_t sh = (uint32_t)(ea & 0xF); uint8_t* m = vm_base + (uint32_t)(ea & ~0xFULL); uint8_t* d = (uint8_t*)&ctx->vr[3]; for (int i = 0; i < 16; i++) d[i] = (sh + (uint32_t)i < 16) ? m[sh + i] : 0; }',
    '        { uint64_t ea = (ctx->gpr[3] + ctx->gpr[11]); uint32_t sh = (uint32_t)(ea & 0xF); uint8_t* m = vm_base + (uint32_t)(ea & ~0xFULL); uint8_t* d = (uint8_t*)&ctx->vr[4]; for (int i = 0; i < 16; i++) d[i] = ((uint32_t)i >= 16u - sh) ? m[i - (int)(16u - sh)] : 0; }',
    '        { uint8_t* a = (uint8_t*)&ctx->vr[2]; uint8_t* b = (uint8_t*)&ctx->vr[3]; uint8_t* c = (uint8_t*)&ctx->vr[20]; uint8_t* d = (uint8_t*)&ctx->vr[5]; uint8_t tmp[16]; for (int i = 0; i < 16; i++) { uint8_t sel = c[i] & 0x1F; tmp[i] = (sel < 16) ? a[sel] : b[sel - 16]; } memcpy(d, tmp, 16); }',
    '        { uint32_t* d = (uint32_t*)&ctx->vr[6]; uint32_t val = ((uint32_t*)&ctx->vr[21])[2]; d[0] = d[1] = d[2] = d[3] = val; }',
    '        { uint32_t v[4]; for(int i=0;i<4;i++) v[i]=(uint32_t)(int32_t)-3; ppu_vstu4(&ctx->vr[7],v); }',
    '        { uint64_t* d=(uint64_t*)&ctx->vr[8]; uint64_t* a=(uint64_t*)&ctx->vr[21]; uint64_t* b=(uint64_t*)&ctx->vr[22]; uint64_t* c=(uint64_t*)&ctx->vr[23]; d[0]=(a[0]&~c[0])|(b[0]&c[0]); d[1]=(a[1]&~c[1])|(b[1]&c[1]); }',
    '        { uint8_t tmp[32]; memcpy(tmp, &ctx->vr[21], 16); memcpy(tmp+16, &ctx->vr[22], 16); memcpy(&ctx->vr[9], tmp + 5, 16); }',
    merge(10, 21, 22, 0, 1), merge(11, 21, 22, 2, 3),
    u64(12, 21, 22, ('=', 'for(int i=0;i<2;i++) d[i]=a[i]&b[i];')), u64(13, 21, 22, ('=', 'd[0]=a[0]&~b[0]; d[1]=a[1]&~b[1];')),
    u64(14, 21, 22, (' = ', 'd[0] = a[0] ^ b[0]; d[1] = a[1] ^ b[1];')), u64(15, 21, 22, (' = ', 'd[0] = a[0] | b[0]; d[1] = a[1] | b[1];')),
    u64(16, 21, 22, ('=', 'd[0]=~(a[0]|b[0]); d[1]=~(a[1]|b[1]);')),
    ari(17, 21, 22, 16, 8, '+'), ari(18, 21, 22, 8, 16, '-'), ari(19, 21, 22, 4, 32, '+'), ari(21, 21, 23, 4, 32, '-'),
    '        vmx_vaddfp(&ctx->vr[24], &ctx->vr[21], &ctx->vr[22], ctx->vscr);', '        vmx_vsubfp(&ctx->vr[25], &ctx->vr[21], &ctx->vr[22], ctx->vscr);',
    '        vmx_vmaddfp(&ctx->vr[26], &ctx->vr[21], &ctx->vr[22], &ctx->vr[23], ctx->vscr);',
    '        vmx_vrefp(&ctx->vr[27], &ctx->vr[21], ctx->vscr);', '        vmx_vrsqrtefp(&ctx->vr[28], &ctx->vr[22], ctx->vscr);',
    '        vmx_vcfsx(&ctx->vr[29], &ctx->vr[23], 3);', '        vmx_vcfux(&ctx->vr[30], &ctx->vr[23], 0);', '        vmx_vctsxs(&ctx->vr[31], &ctx->vr[21], 2, &ctx->vscr);',
    '        vmx_vslw(&ctx->vr[0], &ctx->vr[22], &ctx->vr[23]);', '        vmx_vsrw(&ctx->vr[1], &ctx->vr[22], &ctx->vr[23]);', '        vmx_vsraw(&ctx->vr[2], &ctx->vr[22], &ctx->vr[23]);',
    '        (void)vmx_vcmpgtsw(&ctx->vr[3], &ctx->vr[22], &ctx->vr[23]);', '        (void)vmx_vcmpequw(&ctx->vr[4], &ctx->vr[22], &ctx->vr[22]);',
    '        { uint32_t _c6 = vmx_vcmpgtfp(&ctx->vr[5], &ctx->vr[24], &ctx->vr[22]); ctx->cr = (ctx->cr & ~0xF0u) | (_c6 << 4); }',
    '        if (((ctx->cr >> 7) & 1)) goto loc_00010280;',
    '        { uint32_t _c6 = vmx_vcmpgefp(&ctx->vr[6], &ctx->vr[24], &ctx->vr[25]); ctx->cr = (ctx->cr & ~0xF0u) | (_c6 << 4); }',
    '        { uint32_t _c6 = vmx_vcmpeqfp(&ctx->vr[7], &ctx->vr[24], &ctx->vr[24]); ctx->cr = (ctx->cr & ~0xF0u) | (_c6 << 4); }',
    '        ctx->gpr[19] = ctx->cr;',
    '        { uint32_t _c6 = vmx_vcmpgtuw(&ctx->vr[8], &ctx->vr[22], &ctx->vr[23]); ctx->cr = (ctx->cr & ~0xF0u) | (_c6 << 4); }',
    '        if (((ctx->cr >> 5) & 1)) goto loc_00010280;',
    '        ctx->gpr[20] = (int64_t)(int32_t)(1);',
    'loc_00010280:',
    '        { uint64_t ea = ((ctx->gpr[4] + ctx->gpr[9])) & ~0xFULL; vm_raw_st16(ea, &ctx->vr[2]); }',
    '        ctx->gpr[21] = ctx->cr;', '        return;', '}', '',
    # every helper that takes VSCR, on operands with denormals (the harness sets VSCR[NJ] as the rewrite reads it), the float compares,
    # and EA's way to make a vector of length one: 1/sqrt(x*x), masked where x*x is 0
    'void func_00010A00(ppu_context* ctx) {', '    PPU_MM_SNAP',
    '        vmx_vaddfp(&ctx->vr[1], &ctx->vr[21], &ctx->vr[22], ctx->vscr);', '        vmx_vsubfp(&ctx->vr[2], &ctx->vr[21], &ctx->vr[22], ctx->vscr);',
    '        vmx_vmaddfp(&ctx->vr[3], &ctx->vr[21], &ctx->vr[22], &ctx->vr[23], ctx->vscr);', '        vmx_vnmsubfp(&ctx->vr[4], &ctx->vr[21], &ctx->vr[22], &ctx->vr[23], ctx->vscr);',
    '        vmx_vmaxfp(&ctx->vr[5], &ctx->vr[21], &ctx->vr[22], ctx->vscr);', '        vmx_vminfp(&ctx->vr[6], &ctx->vr[21], &ctx->vr[22], ctx->vscr);',
    '        vmx_vrfin(&ctx->vr[7], &ctx->vr[21], ctx->vscr);', '        vmx_vrfiz(&ctx->vr[8], &ctx->vr[22], ctx->vscr);',
    '        vmx_vrfip(&ctx->vr[9], &ctx->vr[23], ctx->vscr);', '        vmx_vrfim(&ctx->vr[10], &ctx->vr[21], ctx->vscr);',
    '        vmx_vrefp(&ctx->vr[11], &ctx->vr[22], ctx->vscr);', '        vmx_vrsqrtefp(&ctx->vr[12], &ctx->vr[23], ctx->vscr);',
    '        (void)vmx_vcmpeqfp(&ctx->vr[13], &ctx->vr[21], &ctx->vr[22]);', '        (void)vmx_vcmpgefp(&ctx->vr[14], &ctx->vr[21], &ctx->vr[22]);',
    '        (void)vmx_vcmpgtfp(&ctx->vr[15], &ctx->vr[2], &ctx->vr[23]);', '        vmx_vctsxs(&ctx->vr[16], &ctx->vr[22], 1, &ctx->vscr);',
    '        vmx_vaddfp(&ctx->vr[17], &ctx->vr[1], &ctx->vr[2], ctx->vscr);', '        vmx_vsubfp(&ctx->vr[18], &ctx->vr[3], &ctx->vr[21], ctx->vscr);',
    u64(25, 21, 21, (' = ', 'd[0] = a[0] ^ b[0]; d[1] = a[1] ^ b[1];')),
    '        vmx_vmaddfp(&ctx->vr[26], &ctx->vr[21], &ctx->vr[25], &ctx->vr[21], ctx->vscr);', '        vmx_vrsqrtefp(&ctx->vr[27], &ctx->vr[26], ctx->vscr);',
    '        { uint32_t _c6 = vmx_vcmpeqfp(&ctx->vr[28], &ctx->vr[26], &ctx->vr[25]); ctx->cr = (ctx->cr & ~0xF0u) | (_c6 << 4); }',
    u64(29, 27, 28, ('=', 'd[0]=a[0]&~b[0]; d[1]=a[1]&~b[1];')),
    '        vmx_vmaddfp(&ctx->vr[30], &ctx->vr[21], &ctx->vr[25], &ctx->vr[29], ctx->vscr);',
    '        ctx->gpr[19] = ctx->cr;', '        return;', '}', '',
    # floating point, NaNs among the operands
    'void func_00010300(ppu_context* ctx) {', '    PPU_MM_SNAP',
    '        ctx->fpr[1] = ppu_fadd(ctx->fpr[10], ctx->fpr[11]);', '        ctx->fpr[2] = ppu_fsub(ctx->fpr[10], ctx->fpr[11]);',
    '        ctx->fpr[3] = ppu_fp_single(ppu_fmul(ctx->fpr[10], ctx->fpr[12]));', '        ctx->fpr[4] = ppu_fdiv(ctx->fpr[11], ctx->fpr[12]);',
    '        ctx->fpr[5] = ppu_fmadd_core(ctx->fpr[10], ctx->fpr[11], ctx->fpr[12], 0, 0);', '        ctx->fpr[6] = ppu_fmadd_core(ctx->fpr[10], ctx->fpr[11], ctx->fpr[12], 1, 1);',
    '        ctx->fpr[7] = ppu_frsp(ctx->fpr[12]);',
    cmp('double', 'ctx->fpr[10]', 'ctx->fpr[11]', 24),
    '        if (((ctx->cr >> 24) & 1)) goto loc_00010380;',
    '        ctx->gpr[5] = (int64_t)(int32_t)(1);',
    'loc_00010380:',
    '        ctx->fpr[8] = ppu_fmadd_core(ctx->fpr[8], ctx->fpr[9], ctx->fpr[10], 0, 1); ctx->cr = (ctx->cr & ~0x0F000000u) | ((ctx->fpscr >> 4) & 0x0F000000u);',
    '        ctx->gpr[6] = ctx->cr;', '        return;', '}', '',
    # a piece of a function that is jumped to: it reads cr0 and the carry that the jumping function set
    'void func_00010400(ppu_context* ctx) {', '    PPU_MM_SNAP',
    '        if (((ctx->cr >> 30) & 1)) goto loc_00010420;', ADDZE % (7, 7, 7),
    'loc_00010420:',
    '        ctx->gpr[1] = ctx->gpr[1] + (int64_t)(0xA0);', '        ctx->gpr[0] = vm_read64(ctx->gpr[1] + 0x10);',
    '        { g_trampoline_fn = (void(*)(void*))func_014064D0; return; }', '}', '',
    # calls: the save helper, a function, an indirect call, a call with a hotfix behind it, a jump to the piece above, the restore helper
    'extern "C" void ncaa_timer_left(int64_t);',
    'void func_00010500(ppu_context* ctx) {', '    PPU_MM_SNAP',
    '        ctx->gpr[0] = ctx->lr;',
    '        ctx->lr = 0x00010508; func_01406484(ctx); DRAIN_TRAMPOLINE(ctx);',
    '        vm_write64(ctx->gpr[1] + -0xA0, ctx->gpr[1]); ctx->gpr[1] += -0xA0;', '        vm_write64(ctx->gpr[1] + 0xB0, ctx->gpr[0]);',
    '        ctx->gpr[14] = ctx->gpr[3] | 0x0;',
    cmp('int64_t', '(int32_t)ctx->gpr[5]', '(int64_t)0', 20),
    '        ctx->lr = 0x00010520; func_00010600(ctx); DRAIN_TRAMPOLINE(ctx);',
    '        if (((ctx->cr >> 23) & 1)) goto loc_00010560;',
    '        ctx->gpr[16] = (int64_t)(int32_t)(3);',
    'loc_00010560:',
    '        ctx->ctr = ctx->gpr[20];',
    '        ctx->lr = 0x00010568; if (1) { ps3_indirect_call(ctx); DRAIN_TRAMPOLINE(ctx); }',
    '        ctx->lr = 0x00010570; func_00010600(ctx); DRAIN_TRAMPOLINE(ctx); ncaa_timer_left((int64_t)ctx->gpr[3]); /* ncaa14-hotfix */',
    cmp('int64_t', '(int32_t)ctx->gpr[19]', '(int64_t)0x10', 28), ADDIC % (6, -1, 6),
    '        if (((ctx->cr >> 31) & 1)) { g_trampoline_fn = (void(*)(void*))func_00010400; return; }',
    '        ctx->gpr[1] = ctx->gpr[1] + (int64_t)(0xA0);', '        ctx->gpr[0] = vm_read64(ctx->gpr[1] + 0x10);',
    '        { g_trampoline_fn = (void(*)(void*))func_014064D0; return; }', '}', '',
    # a function that keeps the condition register as the rules ask: saves it, changes cr2, puts it back
    'void func_00010600(ppu_context* ctx) {', '    PPU_MM_SNAP',
    '        ctx->gpr[12] = ctx->cr;', '        vm_write32(ctx->gpr[1] + 0x8, ctx->gpr[12]);',
    cmp('int64_t', '(int32_t)ctx->gpr[3]', '(int32_t)ctx->gpr[4]', 20), cmp('uint64_t', '(uint32_t)ctx->gpr[3]', '(uint64_t)0x40', 28),
    '        if (((ctx->cr >> 23) & 1)) goto loc_00010640;',
    '        ctx->gpr[3] = ctx->gpr[3] + (int64_t)(5);',
    'loc_00010640:',
    '        ctx->gpr[12] = vm_read32(ctx->gpr[1] + 0x8);',
    '        ctx->cr = (ctx->cr & 0xFF0FFFFFu) | ((uint32_t)ctx->gpr[12] & 0x00F00000u);',
    # The copy of CR that it saved is the one thing that may differ after the rewrite: called from a function that has changed cr2, it holds
    # the caller's older cr2 (docs/game-code-rewrites.md). It only ever goes back into this function's own variables; leave none of it behind.
    '        ctx->gpr[12] = (int64_t)(int32_t)(0);', '        vm_write32(ctx->gpr[1] + 0x8, ctx->gpr[12]);', '        return;', '}', '',
    'void func_00010700(ppu_context* ctx) {', '    PPU_MM_SNAP', '        ctx->gpr[3] = ctx->gpr[3] + (int64_t)(2);', '        return;', '}', '',
    # the shapes tools/ppu_hotfix.py leaves: the guarded virtual call, the switch of a jump table, an import
    'void func_00010800(ppu_context* ctx) {', '    PPU_MM_SNAP',
    cmp('int64_t', '(int32_t)ctx->gpr[5]', '(int64_t)3', 16),
    '        ctx->ctr = ctx->gpr[20];',
    '        ctx->lr = 0x00010808; { int ncaa_vt_guard(void*, uint32_t); if (!ncaa_vt_guard(ctx, 0x00010808)) goto vtg_00010808; } if (1) { ps3_indirect_call(ctx); /* ncaa14-hotfix */ DRAIN_TRAMPOLINE(ctx); } vtg_00010808: ;',
    '        ctx->gpr[5] = ctx->gpr[3] + (int64_t)(1);',
    '        switch ((uint32_t)ctx->ctr) { case 0x00010840u: goto loc_00010840; default: ps3_indirect_call(ctx); return; } return;',
    'loc_00010840:',
    '        ctx->gpr[6] = (int64_t)(int32_t)(4);',
    '        ps3_hle_call(0x1234ABCDu, ctx); return;  /* import stub */', '}', '',
    # the early return of the faces hotfix, the timer calls and the bounded segment
    '/* ncaa14-hotfix-faces: tools/ppu_hotfix.py, FACES. */',
    'static int ncaa_face_blend(ppu_context* ctx) { return (ctx->gpr[30] & 3) == 0; }',
    'extern "C" void ncaa_timer_step(uint32_t);', 'extern "C" void ncaa_loop_rest(void);',
    'void func_00010900(ppu_context* ctx) {',
    '        if (ncaa_face_blend(ctx)) return; /* ncaa14-hotfix-faces */',
    '    PPU_MM_SNAP',
    cmp('int64_t', '(int32_t)ctx->gpr[5]', '(int64_t)1', 16), cmp('int64_t', '(int32_t)ctx->gpr[6]', '(int64_t)2', 28),
    '        ncaa_timer_step((uint32_t)ctx->gpr[30]); if ((!((ctx->cr >> 30) & 1))) goto loc_00010940; /* ncaa14-hotfix */',
    '        ctx->gpr[7] = (int64_t)(int32_t)(1);',
    '        if (((ctx->cr >> 29) & 1)) { ncaa_loop_rest(); goto loc_00010960; } /* ncaa14-hotfix */',
    'loc_00010940:',
    '        ctx->gpr[8] = (int64_t)(int32_t)(2);',
    '        if (1) goto loc_00010960; /* ncaa14-hotfix */',
    '        ctx->gpr[8] = (int64_t)(int32_t)(3);',
    'loc_00010960:',
    '        ctx->gpr[9] = ctx->cr;', '        return;', '}', ''])

FILE1 = PREAMBLE + '\n'.join([
    'void func_01406484(ppu_context* ctx) {', '    PPU_MM_SNAP',
    '        vm_write64(ctx->gpr[1] + -0x90, ctx->gpr[14]);', '        vm_write64(ctx->gpr[1] + -0x88, ctx->gpr[15]);', '        return;', '}', '',
    'void func_014064D0(ppu_context* ctx) {', '    PPU_MM_SNAP',
    '        ctx->gpr[14] = vm_read64(ctx->gpr[1] + -0x90);', '        ctx->gpr[15] = vm_read64(ctx->gpr[1] + -0x88);', '        ctx->lr = ctx->gpr[0];', '        return;', '}', ''] +
    [l for n in R.NATIVE_REPLACED for l in ('void func_%s(ppu_context* ctx) {' % n, '    PPU_MM_SNAP', '        ctx->gpr[4] = ctx->gpr[4] + (int64_t)(1);', '        return;', '}', '')])

HARNESS = r'''
#include "ppu_recomp.h"
#include <stdio.h>
typedef void (*fn)(ppu_context*);
#define F(a) void func_##a(ppu_context*);
F(00010000) F(00010100) F(00010200) F(00010A00) F(00010300) F(00010500) F(00010600) F(00010700) F(00010800) F(00010900) F(00F0D524)
#undef F
extern "C" {
uint8_t* vm_base; const unsigned char* g_spu_coh_bits; uint32_t ppu_hle_inject_base; int g_vec_watch; volatile uint64_t* g_resv_ver;
void (*g_trampoline_fn)(void*);
uint32_t g_icall_off[0x1700000 / 4]; extern const char __ImageBase;
static uint64_t H; static long slow;
static void mix(const void* p, size_t n) { const uint8_t* b = (const uint8_t*)p; for (size_t i = 0; i < n; i++) H = (H ^ b[i]) * 1099511628211ull; }
static void note(uint64_t v) { mix(&v, 8); }
uint8_t  vm_read8 (uint64_t a) { return vm_base[(uint32_t)a]; }
uint16_t vm_read16(uint64_t a) { uint16_t v; memcpy(&v, vm_base + (uint32_t)a, 2); return __builtin_bswap16(v); }
uint32_t vm_read32(uint64_t a) { uint32_t v; memcpy(&v, vm_base + (uint32_t)a, 4); return __builtin_bswap32(v); }
uint64_t vm_read64(uint64_t a) { uint64_t v; memcpy(&v, vm_base + (uint32_t)a, 8); return __builtin_bswap64(v); }
void vm_write8 (uint64_t a, uint8_t v)  { slow++; vm_base[(uint32_t)a] = v; }
void vm_write16(uint64_t a, uint16_t v) { slow++; v = __builtin_bswap16(v); memcpy(vm_base + (uint32_t)a, &v, 2); }
void vm_write32(uint64_t a, uint32_t v) { slow++; v = __builtin_bswap32(v); memcpy(vm_base + (uint32_t)a, &v, 4); }
void vm_write64(uint64_t a, uint64_t v) { slow++; v = __builtin_bswap64(v); memcpy(vm_base + (uint32_t)a, &v, 8); }
int ppu_stwcx32(uint64_t a, uint32_t expected, uint32_t val) { if (vm_read32(a) != expected) return 0; val = __builtin_bswap32(val); memcpy(vm_base + (uint32_t)a, &val, 4); return 1; }
int ppu_stdcx64(uint64_t a, uint64_t expected, uint64_t val) { if (vm_read64(a) != expected) return 0; val = __builtin_bswap64(val); memcpy(vm_base + (uint32_t)a, &val, 8); return 1; }
void ppu_vec_st_watch(uint64_t, const void*) {}
static const struct { uint32_t addr; fn f; } table[] = { {0x00010600u, func_00010600}, {0x00010700u, func_00010700}, {0x00F0D524u, func_00F0D524} };
void ps3_indirect_call(ppu_context* ctx) {
    for (unsigned i = 0; i < 3; i++) if (table[i].addr == (uint32_t)ctx->ctr) {
        table[i].f(ctx); while (g_trampoline_fn) { void (*t)(void*) = g_trampoline_fn; g_trampoline_fn = 0; t(ctx); } return; }
    note(0x1CA11); note(ctx->ctr);        /* an address that is no function: the program's dispatcher would report it */
}
void ps3_hle_call(unsigned int nid, ppu_context* ctx) { note(nid); note(ctx->gpr[6]); }
void lv2_syscall(ppu_context*) {}
void ncaa_timer_left(int64_t v) { note(0x71); note((uint64_t)v); }
void ncaa_timer_step(uint32_t v) { note(0x72); note(v); }
void ncaa_loop_rest(void) { note(0x73); }
}
int ncaa_vt_guard(void* c, uint32_t site) { note(site); return (((ppu_context*)c)->gpr[30] & 4) != 0; }
static uint64_t s = 88172645463325252ull; static uint64_t rn() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
static double fp() {
    static const uint64_t sp[] = {0, 0x8000000000000000ull, 0x7FF0000000000000ull, 0xFFF0000000000000ull, 0x7FF8000000000000ull, 0xFFF8000000001234ull, 0x7FF0000000000001ull,
                                  0xFFF4000000000000ull, 1, 0x800FFFFFFFFFFFFFull, 0x3FF0000000000000ull, 0xBFF0000000000000ull, 0x7FEFFFFFFFFFFFFFull, 0x47EFFFFFE0000000ull, 0x36A0000000000000ull};
    uint64_t u = rn() % 3 ? (rn() % 2 ? 0x3FF0000000000000ull + (rn() & 0x801FFFFFFFFFFFFFull) : rn()) : sp[rn() % 15]; double d; memcpy(&d, &u, 8); return d; }
static uint32_t word() {
    static const uint32_t sp[] = {0,0x80000000,0x7F800000,0xFF800000,0x7FC00000,0xFFC00000,0x7F800001,0xFFA12345,1,0x807FFFFF,0x3F800000,0xBF800000,0x4F000000,0xCF000000,0x4EFFFFFF,0x7FFFFFFF,0xFFFFFFFF,31,32,0x7F7FFFFF};
    uint32_t r = (uint32_t)rn(); if (r % 3 == 0) return sp[rn() % 20]; if (r % 3 == 1) return 0x3F000000u + ((uint32_t)rn() & 0x81FFFFFFu); return (uint32_t)rn(); }
/* A vector register as the game holds it, big-endian: float bits with denormals, the smallest normal numbers and tiny ones among them. */
static uint32_t fword() {
    const uint32_t r = (uint32_t)rn(), m = (uint32_t)rn() & 0x807FFFFFu; uint32_t v;
    switch (r % 4) { case 0: v = word(); break; case 1: v = m | (uint32_t)(rn() % 4) << 23; break; case 2: v = m | (uint32_t)(1 + rn() % 60) << 23; break; default: v = 0x3F000000u + ((uint32_t)rn() & 0x81FFFFFFu); }
    return __builtin_bswap32(v); }
static uint8_t mem[0x200000] __attribute__((aligned(4096)));
static unsigned char bits[1u << 22];
static uint64_t ver[4096 * 8];
int main() {
    static const struct { const char* name; fn f; } entry[] = { {"flags", func_00010000}, {"memory", func_00010100}, {"vectors", func_00010200}, {"non-Java", func_00010A00}, {"floats", func_00010300},
                                                                {"calls", func_00010500}, {"hotfix shapes", func_00010800}, {"early return", func_00010900} };
    static const uint32_t targets[] = { 0x00010600u, 0x00010700u, 0x00F0D524u, 0, 0x00010840u, 0x00012344u, 0xFFFFFFFCu, 0x00010602u };
    vm_base = mem; g_spu_coh_bits = bits; g_resv_ver = ver; ppu_hle_inject_base = 0x00140000u - 0x2008u;
    for (uint32_t a = 0x120000u; a < 0x120100u; a += 128) bits[a >> 10] |= (unsigned char)(1u << ((a >> 7) & 7));       /* lines an SPU "holds": stores take the long way */
    for (unsigned i = 0; i < 3; i++) g_icall_off[(table[i].addr - 0x10000u) >> 2] = (uint32_t)((const char*)table[i].f - &__ImageBase);
    for (unsigned e = 0; e < sizeof entry / sizeof entry[0]; e++) {
        H = 1469598103934665603ull;
        for (uint32_t a = 0x100000u; a < 0x104400u; a++) mem[a] = (uint8_t)rn();
        for (int k = 0; k < CASES; k++) {
            static ppu_context c;
            for (int i = 0; i < 32; i++) { c.gpr[i] = rn() % 4 ? rn() : (rn() % 2 ? rn() & 0xFF : (uint64_t)(int64_t)(int8_t)rn()); c.fpr[i] = fp(); for (int j = 0; j < 4; j++) c.vr[i].w[j] = word(); }
            if (k & 1) { for (int i = 21; i < 24; i++) for (int j = 0; j < 4; j++) c.vr[i].w[j] = fword();      /* the operands of the float helpers */
                         if (k & 2) for (int j = 0; j < 4; j++) c.vr[22].w[j] = __builtin_bswap32((__builtin_bswap32(c.vr[21].w[j]) ^ (k & 4 ? 0x80000000u : 0u)) + (uint32_t)(rn() % 5) - 2); }
            for (int j = 0; j < 16; j++) c.vr[20].b[j] = (uint8_t)rn();
            c.gpr[1] = 0x180000u; c.gpr[3] = 0x100000u + (rn() & 0x3FF0); c.gpr[4] = 0x100000u + (rn() & 0x3FF0);
            c.gpr[9] = rn() & 0xFC; c.gpr[10] = rn() & 0x3F; c.gpr[11] = rn() & 0x3F; c.gpr[20] = targets[rn() % 8]; c.gpr[22] = 0x120000u + (rn() & 0xF0); c.gpr[23] = 0x140000u;
            c.cr = (uint32_t)rn(); c.xer = (uint32_t)(rn() & 1) << 29; c.fpscr = (uint32_t)rn(); c.vscr = VSCR; c.lr = rn(); c.ctr = rn(); c.reserve_addr = 0;
            for (int i = 0; i < 8; i++) mem[0x100000u + (rn() % 0x4400)] = (uint8_t)rn();
            entry[e].f(&c);
            while (g_trampoline_fn) { void (*t)(void*) = g_trampoline_fn; g_trampoline_fn = 0; t(&c); }
            mix(c.gpr, sizeof c.gpr); mix(c.fpr, sizeof c.fpr); mix(c.vr, sizeof c.vr); note(c.lr); note(c.ctr); note(c.fpscr); note(c.reserve_addr); note(c.reserve_value);
            note(c.cr & 0x00FFF000u);       /* the fields a function hands back; the others and XER are the caller's to lose */
            if (k % 16 == 0) { mix(mem + 0x100000, 0x4400); mix(mem + 0x120000, 0x100); mix(mem + 0x17FC00, 0x800); }
        }
        mix(mem + 0x100000, 0x4400); mix(mem + 0x120000, 0x100); mix(mem + 0x17FC00, 0x800);
        printf("%s %016llx\n", entry[e].name, (unsigned long long)H);
    }
    fprintf(stderr, "stores the long way: %ld\n", slow);
    return 0;
}
'''


def tree(d, header=HEADER, file0=FILE0, file1=FILE1):
    os.makedirs(d)
    for name, text in (('ppu_recomp.h', header), ('ppu_recomp_000.cpp', file0), ('ppu_recomp_001.cpp', file1)):
        with open(os.path.join(d, name), 'w', newline='') as f: f.write(text.replace('\n', '\r\n'))      # as the lifter writes on Windows
    return d


def whole(d):
    out = {}
    for f in os.listdir(d):
        with open(os.path.join(d, f), 'rb') as g: out[f] = g.read()
    return out


def stopped(test, d, text, steps=R.STEPS, **changes):
    """The rewrite of a changed fixture stops, with `text` in what it says, and leaves nothing behind."""
    src = tree(os.path.join(d, 'src%d' % len(os.listdir(d))), **changes); out = src + '.out'
    with test.assertRaises(R.Stop) as e: R.run(src, out, steps, jobs=1, say=lambda *a: None)
    test.assertIn(text, str(e.exception)); test.assertFalse(os.path.exists(out) or os.path.exists(out + '.part'))


class RewriteTest(unittest.TestCase):
    def test_switches(self):
        self.assertEqual(R.steps({}), R.STEPS)
        self.assertEqual(R.steps({'NCAA_REWRITE': '0', 'NCAA_REWRITE_SKIP': 'simd'}), ())
        self.assertEqual(R.steps({'NCAA_REWRITE': '1', 'NCAA_REWRITE_SKIP': 'simd, vmx'}), ('restrict', 'cheap'))
        self.assertEqual(R.steps({'NCAA_REWRITE_SKIP': 'icall,push'}), R.STEPS + ('no-icall', 'no-push'))
        self.assertEqual(R.steps({'NCAA_REWRITE_SKIP': 'cheap,push'}), ('restrict', 'simd', 'vmx'))
        self.assertEqual(R.steps({'NCAA_REWRITE_SKIP': 'nj'}), R.STEPS + ('no-nj',))
        self.assertEqual(R.steps({'NCAA_REWRITE_SKIP': 'cheap,nj'}), ('restrict', 'simd', 'vmx'))
        with self.assertRaises(SystemExit): R.steps({'NCAA_REWRITE_SKIP': 'cheep'})
        self.assertEqual([R.default_jobs(c, (0, f)) for c, f in ((24, 14), (12, 2.7), (4, 8), (4, 1))], [24, 3, 4, 1])

    def test_replaced_functions_are_the_toolkits(self):
        found = R.replaced_in_toolkit()
        if found is None: self.skipTest('no toolkit source')
        self.assertEqual(found, sorted(R.NATIVE_REPLACED), 'ncaa_native_replace in ppu_loader.cpp and NATIVE_REPLACED in ppu_rewrite.py differ')

    @unittest.skipUnless(GCC, 'no C++ compiler')
    def test_helpers(self):
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, 'h.cpp')
            with open(src, 'w') as f: f.write(HELPERS)
            for name, cpu in CPUS:
                out = build(d, 'helpers-' + name, [src], cpu + ['-DCASES=%d' % CASES, '-I', VMX, '-I', R.HEADERS]).split('\n')
                self.assertEqual(out[1:], ['bad 0', ''], name)
                # VSCR[NJ] changed the result of each float helper in a good part of the cases: the operands do reach it
                changed = out[0].split()
                self.assertEqual(changed[:2], ['NJ', 'changes'], name)
                self.assertTrue(len(changed) == 8 and all(int(n) > CASES // 20 for n in changed[2:]), '%s: %s of %d cases' % (name, out[0], CASES))

    @unittest.skipUnless(GCC, 'no C++ compiler')
    def test_functions_before_and_after(self):
        v = subprocess.run([GCC, '-dumpversion'], capture_output=True, text=True).stdout.strip().split('.')[0]
        old_gcc = ['-DTAILCALL=return'] if 'clang' not in os.path.basename(GCC).lower() and v.isdigit() and int(v) < 15 else []      # no musttail before GCC 15
        with tempfile.TemporaryDirectory() as d:
            src = tree(os.path.join(d, 'lift')); har = os.path.join(d, 'harness.cpp')
            with open(har, 'w') as f: f.write(HARNESS)
            before = whole(src)
            # The lift reads VSCR from the context; step cheap gives the helpers a constant: VSCR[NJ] set, and 0 with NCAA_REWRITE_SKIP=nj. So the
            # lift runs with the VSCR that the rewritten tree was made for (-DVSCR), and must give the same results both ways.
            NJ, CLEAR = '0x10000u', '0u'
            trees = [('all steps', R.STEPS, 2, NJ)]
            trees += [('without ' + s, tuple(x for x in R.STEPS if x != s), 1, NJ) for s in R.STEPS] + [('without icall and push', R.STEPS + ('no-icall', 'no-push'), 1, NJ)]
            trees += [('without nj', R.STEPS + ('no-nj',), 2, CLEAR), ('without cheap, VSCR 0', tuple(x for x in R.STEPS if x != 'cheap'), 1, CLEAR)]
            want = {}
            for name, steps, cpus, vscr in trees:
                out = os.path.join(d, 'out-' + name.replace(' ', '-'))
                counts = R.run(src, out, steps, jobs=1, say=lambda *a: None)
                self.assertEqual(R.stamp(out)['steps'], list(steps))
                if name == 'all steps':
                    self.assertEqual({k: counts.get(k) for k in EXPECT}, EXPECT)
                    text = whole(out)['ppu_recomp_001.cpp'].decode()
                    for n in R.NATIVE_REPLACED: self.assertIn('__attribute__((noinline)) void func_%s(' % n, text)
                    self.assertEqual(R.ensure(src, out, steps, say=self.fail), out)                    # nothing to do a second time
                    with self.assertRaises(R.Stop): R.run(out, out + '2', steps, jobs=1, say=lambda *a: None)      # its own result is no input
                    r = subprocess.run([sys.executable, '-I', os.path.join(ROOT, 'tools', 'ppu_hotfix.py'), out], capture_output=True, text=True)
                    self.assertTrue(r.returncode != 0 and 'ppu_rewrite.py' in r.stderr, r.stderr[-500:])      # and none for the hotfixes
                for cpu_name, cpu in CPUS[:cpus]:
                    more = cpu + ['-DCASES=%d' % max(2000, CASES // 30), '-DVSCR=' + vscr, '-I', VMX]; k = (cpu_name, vscr)
                    if k not in want: want[k] = build(d, 'before', [har] + [os.path.join(src, f) for f in ('ppu_recomp_000.cpp', 'ppu_recomp_001.cpp')], more + ['-I', src])
                    got = build(d, 'after', [har] + [os.path.join(out, f) for f in ('ppu_recomp_000.cpp', 'ppu_recomp_001.cpp')], more + old_gcc + ['-I', out])
                    self.assertEqual(got, want[k], '%s, %s: the rewritten functions give other results' % (name, cpu_name))
                if name == 'without nj':
                    text = whole(out)['ppu_recomp_000.cpp'].decode()
                    self.assertTrue(', 0u);' in text and R.VSCR_NJ not in text and counts['cheap: vector, VSCR read as 0'] == EXPECT[READ_NJ] and READ_NJ not in counts)
                    self.assertIn('#define CHEAP_NO_NJ 1', whole(out)['ppu_recomp.h'].decode())
            self.assertEqual(len(want['AVX2', NJ].splitlines()), 8)
            # VSCR[NJ] is seen in the results (so a rewrite that hands the helpers the wrong VSCR fails above), and only in the vector functions
            for cpu_name, _ in CPUS:
                a, b = (dict(l.rsplit(' ', 1) for l in want[cpu_name, v].splitlines()) for v in (NJ, CLEAR))
                self.assertEqual(sorted(n for n in a if a[n] != b[n]), ['non-Java', 'vectors'], cpu_name)
            self.assertEqual(before, whole(src), 'the lift was changed')

    def test_unknown_text_stops(self):
        with tempfile.TemporaryDirectory() as d:
            stopped(self, d, 'function definitions', file1=FILE1.replace('void func_014064D0(ppu_context* ctx) {', 'void func_014064D0(ppu_context *ctx) {'))
            stopped(self, d, 'store-conditionals', file0=FILE0.replace('&& ppu_stwcx32(ea, ', '&&  ppu_stwcx32(ea, '))
            stopped(self, d, 'vperm loops', file0=FILE0.replace('uint8_t sel = c[i] & 0x1F; tmp[i]', 'uint8_t sel = c[i] & 0x1F;  tmp[i]'))
            stopped(self, d, 'lvlx loops', file0=FILE0.replace('uint8_t* d = (uint8_t*)&ctx->vr[3]; for (int i = 0;', 'uint8_t* d = (uint8_t*)&ctx->vr[3]; for (int i = 0 ;'))
            stopped(self, d, 'includes ppu_vmx.h', file1=FILE1.replace('/* exact VMX semantics (runtime/ppu/ppu_vmx.h) */', ''))
            stopped(self, d, 'condition register', file0=FILE0.replace('ctx->gpr[18] = ctx->cr;', 'ctx->gpr[18] = ctx->cr + 1;'))
            stopped(self, d, 'XER is written', file0=FILE0.replace('ctx->gpr[15] = (int64_t)(int32_t)(9);', 'ctx->xer = (uint32_t)ctx->gpr[15];'))
            stopped(self, d, 'a call that is not written as expected', file0=FILE0.replace('func_00010600(ctx); DRAIN_TRAMPOLINE(ctx);\n', 'func_00010600(ctx); DRAIN_TRAMPOLINE(ctx); ctx->gpr[3] = 0;\n', 1))
            stopped(self, d, 'VSCR', file0=FILE0.replace('ctx->gpr[21] = ctx->cr;', 'ctx->gpr[21] = ctx->cr; ctx->gpr[22] = ctx->vscr;'))
            # a float helper that the rewrite has not seen must not get the constant VSCR without a look at it
            stopped(self, d, 'NJ_OPS', file0=FILE0.replace('vmx_vmaxfp(&ctx->vr[5], ', 'vmx_vnewfp(&ctx->vr[5], '))
            # the lifter's mtvscr: the game would change VSCR, and the constant would be wrong
            stopped(self, d, 'VSCR', file0=FILE0.replace('        ctx->gpr[21] = ctx->cr;', '        { const uint8_t* _b = (const uint8_t*)&ctx->vr[3]; ctx->vscr = ((uint32_t)_b[12] << 24 | (uint32_t)_b[13] << 16 | (uint32_t)_b[14] << 8 | _b[15]) & 0x00010001u; }'))
            stopped(self, d, 'helper block', file1=FILE1.replace('if (r != r) return ppu_fp_default_qnan();\n    return r;', 'if (r != r) return ppu_fp_default_qnan();\n    return  r;'))
            stopped(self, d, 'before PPU_MM_SNAP', file0=FILE0.replace('        if (ncaa_face_blend(ctx)) return; /* ncaa14-hotfix-faces */', '        if (ncaa_face_blend(ctx)) { g_trampoline_fn = 0; return; } /* ncaa14-hotfix-faces */'))
            # a flag that a function reads after a call that set it: the rewrite cannot keep that, so it must say so
            stopped(self, d, 'volatile flag after a call', file0=FILE0.replace('        ctx->gpr[16] = (int64_t)(int32_t)(3);', '        if (((ctx->cr >> 30) & 1)) return;'))
            stopped(self, d, 'ppu_hotfix.py has not run', header=HEADER.replace('ppu_vec_st_watch', 'ppu_vec_watch'))
            stopped(self, d, 'ppu_hotfix.py has not run', file0=FILE0.replace('/* ncaa14-hotfix-faces: tools/ppu_hotfix.py, FACES. */', ''))
            stopped(self, d, 'functions the program replaces', file1=FILE1.replace('void func_%s(' % R.NATIVE_REPLACED[0], 'void func_00000004('))
            stopped(self, d, 'register save helpers', file1=FILE1.replace('func_01406484', 'func_01506484').replace('func_014064D0', 'func_015064D0'),
                    file0=FILE0.replace('func_01406484', 'func_01506484').replace('func_014064D0', 'func_015064D0'))
            # with the step left out, its text is not looked at
            src = tree(os.path.join(d, 'ok')); R.run(src, src + '.out', ('restrict', 'vmx'), jobs=1, say=lambda *a: None)
            with open(os.path.join(src + '.out', 'ppu_recomp_000.cpp')) as f: text = f.read()
            self.assertTrue('uint8_t sel = c[i] & 0x1F' in text and '__restrict ctx) {' in text and 'ppu_vrefp4(' in text and 'TAILCALL' not in text)

    def test_code_after_the_last_return_is_not_looked_at(self):
        # What stands behind a function's end (constants that the lifter takes for instructions) reads flags after "calls". Nothing comes there.
        junk = '        return;\n        lv2_syscall(ctx);\n        if (((ctx->cr >> 0) & 1)) return;\n}\n\nvoid func_00010700('
        fn = lambda text: {n: R.parse(ls) for n, ls in R.split(text) if n}
        R.analyse(fn(FILE0.replace('        return;\n}\n\nvoid func_00010700(', junk) + FILE1[len(PREAMBLE):]))
        with self.assertRaises(R.Stop): R.analyse(fn(FILE0.replace('        return;\n}\n\nvoid func_00010700(', junk.replace('        return;\n        lv2', '        lv2', 1))))
        # a function whose first act is to call itself never comes back, so nothing is read after that call either
        self.assertTrue(R.endless('00000010', R.parse(['{\n', '        ctx->lr = 0x14; func_00000010(ctx); DRAIN_TRAMPOLINE(ctx);\n', '        if (((ctx->cr >> 0) & 1)) return;\n', '}\n'])))
        self.assertFalse(R.endless('00000010', R.parse(['{\n', '        if (((ctx->cr >> 0) & 1)) return;\n', '        ctx->lr = 0x14; func_00000010(ctx); DRAIN_TRAMPOLINE(ctx);\n', '}\n'])))


# What the fixture holds, so that a rewrite which quietly does less is seen here too.
READ_NJ = 'cheap: vector, VSCR read as non-Java, NJ set'
EXPECT = {READ_NJ: 22, 'restrict: functions': 13 + len(R.NATIVE_REPLACED), 'restrict: store-conditionals': 1, 'simd: vperm': 1, 'simd: lvlx': 1, 'simd: lvrx': 1, 'vmx: vrefp': 2, 'vmx: vrsqrtefp': 3,
          'cheap: functions': 13 + len(R.NATIVE_REPLACED), 'cheap: tail call': 1, 'cheap: save helper pasted (call)': 1, 'cheap: save helper pasted (jump)': 2, 'cheap: indirect call': 3,
          'cheap: save helpers found': 2, 'functions kept out of line for the program': len(R.NATIVE_REPLACED), 'cheap: vector, 16-byte load': 1, 'cheap: vector, 16-byte store': 1,
          'cheap: vector, add and subtract': 4, 'cheap: vector, vsel': 1, 'cheap: vector, vsldoi': 1, 'cheap: vector, vspltw': 1, 'cheap: vector, vspltisw': 1,
          'cheap: vector, vmrghw': 1, 'cheap: vector, vmrglw': 1, 'cheap: vector, vand': 1, 'cheap: vector, vandc': 2, 'cheap: vector, vxor': 2, 'cheap: vector, vor': 1,
          'cheap: vector, vnor': 1, 'cheap: functions that read flags at entry': 1, 'cheap: of these, jumped to (they get the flags through memory)': 1,
          'cheap: of these, called normally (the caller writes the flags to memory first)': 0}

if __name__ == '__main__': unittest.main()
