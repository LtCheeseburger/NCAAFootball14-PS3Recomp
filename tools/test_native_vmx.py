"""tools/native_vmx.py: every native vector operation against the exact one in runtime/ppu/ppu_vmx.h, and unknown statements stop it."""
import os, shutil, subprocess, sys, tempfile, unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import native_vmx

GCC = os.environ.get('CC') or next((g for g in (r'C:\msys64\ucrt64\bin\gcc.exe', shutil.which('gcc')) if g and os.path.exists(g)), None)
VMX = os.path.join(ROOT, 'external', 'ps3recomp', 'runtime', 'ppu')

PROGRAM = r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <immintrin.h>
#include "ppu_vmx.h"
static uint8_t guest[64 + 32]; static uint8_t* vm_base = guest;
#define bool int
%(ops)s
static uint64_t seed = 88172645463325252ull;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)(seed >> 16); }
/* integers of every size, or floats without NaNs, denormals among them */
static void fill(uint8_t* v, int floats) {
    for (int i = 0; i < 4; i++) {
        uint32_t w = rnd(); const uint32_t kind = rnd() %% 8;
        if (floats) { if ((w >> 23 & 255) == 255) w &= 0x80000000u; if (kind == 0) w &= 0x807FFFFFu; if (kind == 1) w &= 0x80000000u; if (kind > 3) w = (w & 0x81FFFFFFu) | 0x3E000000u; }
        else { if (kind == 0) w = 0; if (kind == 1) w = 0xFFFFFFFFu; if (kind == 2) w &= 0xFFFF; if (kind == 3) w |= 0xFFFF0000u; if (kind == 4) w &= 31; }
        w = __builtin_bswap32(w); memcpy(v + i * 4, &w, 4); } }
static int bad;
static void check(const char* n, const uint8_t* want, __m128i got) { uint8_t g[16]; _mm_storeu_si128((__m128i*)g, got);
    if (memcmp(want, g, 16) && bad++ < 20) { printf("%%s: want ", n); for (int i = 0; i < 16; i++) printf("%%02X", want[i]); printf(" got "); for (int i = 0; i < 16; i++) printf("%%02X", g[i]); printf("\n"); } }
int main(void) {
    const unsigned csr = _mm_getcsr();
    for (int k = 0; k < 200000; k++) {
        uint8_t a[16], b[16], c[16], r[16]; uint32_t vscr = 0x10000u;
#define A _mm_loadu_si128((const __m128i*)a)
#define B _mm_loadu_si128((const __m128i*)b)
#define C _mm_loadu_si128((const __m128i*)c)
#define NATIVE(n, want, call) do { _mm_setcsr(csr | 0x8040); const __m128i g = call; _mm_setcsr(csr); check(n, want, g); } while (0)
%(calls)s
        /* loads of a part of a line, permutes and selects */
        for (int i = 0; i < 16; i++) { const uint32_t p = rnd() %% 48; for (int j = 0; j < 96; j++) guest[j] = (uint8_t)(j * 7 + k);
            const uint32_t sh = p & 15; const uint8_t* m = guest + (p & ~15u);
            for (uint32_t j = 0; j < 16; j++) r[j] = sh + j < 16 ? m[sh + j] : 0; check("lvlx", r, n_lvlx(p));
            for (uint32_t j = 0; j < 16; j++) r[j] = j >= 16 - sh ? m[j - (16 - sh)] : 0; check("lvrx", r, n_lvrx(p));
            for (uint32_t j = 0; j < 16; j++) r[j] = (uint8_t)(sh + j); check("lvsl", r, n_lvsl(p)); }
        fill(a, 0); fill(b, 0); fill(c, 0);
        for (int i = 0; i < 16; i++) { const uint8_t s = c[i] & 31; r[i] = s < 16 ? a[s] : b[s - 16]; } check("perm", r, n_perm(A, B, C));
        for (int i = 0; i < 16; i++) r[i] = (uint8_t)((a[i] & ~c[i]) | (b[i] & c[i])); check("sel", r, n_sel(A, B, C));
    }
    printf("%%d differ\n", bad); return bad != 0;
}
'''

# BODY_BLEND on fixed made-up vertices. Its result was compared with the game's own job in a match (docs/upstream.md, stage 3 of the speed
# package); the sum below is the result of that version, so a change to the loop cannot go by unseen.
BLEND = r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <immintrin.h>
%s
static uint64_t seed = 88172645463325252ull;
static uint8_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint8_t)(seed >> 20); }
int main(void) {
    enum { N = 1000 }; static uint8_t s[4][N * 40 + 16], rows[256 * 16], off[N * 8 + 16], out[N * 32 + 32]; uint64_t h = 14695981039346656037ull;
    for (int k = 0; k < 4; k++) for (int i = 0; i < N * 40; i++) s[k][i] = rnd();
    for (int i = 0; i < 1024; i++) { float f = (float)rnd() / 512.0f; uint32_t w; memcpy(&w, &f, 4); w = __builtin_bswap32(w); memcpy(rows + i * 4, &w, 4); }
    for (int i = 0; i < N * 4; i++) { off[i * 2] = (uint8_t)((rnd() & 0x80) | 0x20 | (rnd() & 15)); off[i * 2 + 1] = rnd(); }
    const unsigned csr = _mm_getcsr(); memset(out, 0x55, sizeof out);
    for (int k = 0; k < 2; k++) { _mm_setcsr(csr | 0xE040u); n_body_blend(N, s[0], s[1], s[2], s[3], rows, k ? off : 0, out); _mm_setcsr(csr);
        for (int i = 0; i < N * 32; i++) h = (h ^ out[i]) * 1099511628211ull; }
    for (int i = 0; i < 32; i++) if (out[N * 32 + i] != 0x55) h = 0;       /* nothing behind the last vertex */
    printf("%%016llx\n", (unsigned long long)h); return 0;
}
'''


class NativeVmxTest(unittest.TestCase):
    @unittest.skipUnless(GCC, 'no C compiler')
    def test_body_blend(self):
        with tempfile.TemporaryDirectory() as d:
            src, exe = os.path.join(d, 'b.c'), os.path.join(d, 'b.exe')
            with open(src, 'w') as f: f.write(BLEND % native_vmx.BODY_BLEND)
            env = dict(os.environ, PATH=os.path.dirname(GCC) + os.pathsep + os.environ.get('PATH', ''))
            c = subprocess.run([GCC, '-O2', '-mavx2', '-mfma', '-ffp-contract=off', '-frounding-math', '-fno-strict-aliasing', '-w', src, '-o', exe], capture_output=True, text=True, env=env)
            self.assertEqual(c.returncode, 0, c.stderr[-2000:])
            self.assertEqual(subprocess.run([exe], capture_output=True, text=True, env=env).stdout.strip(), 'caf1d300fa1d69ec')

    @unittest.skipUnless(GCC, 'no C compiler')
    def test_operations(self):
        more = {'vmaddfp': ['vscr'], 'vaddfp': ['vscr'], 'vcfsx': ['0'], 'vcfux': ['0'], 'vctsxs': ['0', '&vscr'], 'vupksh': ['0'],
                'vpkswss': ['&vscr'], 'vpkuwus': ['&vscr'], 'vpkuwum': ['&vscr']}; calls = []
        for op, n in native_vmx.OPS.items():
            floats = int(op in ('vmaddfp', 'vaddfp', 'vctsxs')); args = ['r'] + list('abc'[:n]) + more.get(op, [])
            fills = ' '.join('fill(%s, %d);' % ('abc'[i], floats) for i in range(n))
            calls.append('        %s vmx_%s(%s); NATIVE("%s", r, n_%s(%s));' % (fills, op, ', '.join(args), op, op, ', '.join('ABC'[i] for i in range(n))))
        with tempfile.TemporaryDirectory() as d:
            src, exe = os.path.join(d, 't.c'), os.path.join(d, 't.exe')
            with open(src, 'w') as f: f.write(PROGRAM % {'ops': native_vmx.OPERATIONS, 'calls': '\n'.join(calls)})
            env = dict(os.environ, PATH=os.path.dirname(GCC) + os.pathsep + os.environ.get('PATH', ''))
            c = subprocess.run([GCC, '-O2', '-mavx2', '-mfma', '-ffp-contract=off', '-frounding-math', '-fno-strict-aliasing', '-w', '-I', VMX, src, '-o', exe], capture_output=True, text=True, env=env)
            self.assertEqual(c.returncode, 0, c.stderr[-2000:])
            r = subprocess.run([exe], capture_output=True, text=True, env=env)
            self.assertEqual(r.returncode, 0, r.stdout)

    def test_reachable_code_only(self):
        f = ('void func_00000010(ppu_context* ctx) {\n        ctx->gpr[3] = vm_read32(ctx->gpr[4] + 0x4);\n        goto loc_00000020;\n'
             '        ctx->lr = 0x18; func_00001234(ctx); DRAIN_TRAMPOLINE(ctx);\nloc_00000020:\n        return;\n}\n')
        out = native_vmx.translate(f, [('n_f', '00000010', None)])
        self.assertIn('g[3] = n_read32(g[4] + 0x4);', out); self.assertNotIn('00001234', out)

    def test_unknown_statement_stops(self):
        for line in ('ctx->lr = 0x18; func_00001234(ctx); DRAIN_TRAMPOLINE(ctx);', 'vmx_vnmsubfp(&ctx->vr[1], &ctx->vr[2], &ctx->vr[3], &ctx->vr[4], ctx->vscr);', 'ctx->fpr[1] = 0;'):
            with self.assertRaises(SystemExit):
                native_vmx.translate('void func_00000010(ppu_context* ctx) {\n        %s\n        return;\n}\n' % line, [('n_f', '00000010', None)])


if __name__ == '__main__': unittest.main()
