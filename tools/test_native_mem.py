"""The native memcpy and strcmp of the toolkit (NATIVE_MEM, runtime/ppu/ppu_loader.cpp) against the lifted functions they
replace, func_013E98CC and func_0069D6E4.

Both are run on the same random blocks and strings and must leave the same memory, the same result in r3 and the
registers a function has to keep. The copies: blocks apart from each other at every alignment and length, with and
without lines an SPU has reserved (single stores exactly then), and blocks that overlap. Of the overlapping ones those the native copy says it gets
right (see the comment in the loader) must be the same; the rest are counted, and the test wants to see that some of
them do differ, so that the count the game prints with NATIVE_MEM=check means something.
Needs the lifted code (build/gen/ppu_v102), which is made from the game: without it the test is skipped.
"""
import glob, os, shutil, subprocess, sys, tempfile, unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN = os.path.join(ROOT, 'build', 'gen', 'ppu_v102')
LOADER = os.path.join(ROOT, 'external', 'ps3recomp', 'runtime', 'ppu', 'ppu_loader.cpp')
NAMES = ('013E98CC', '0069D6E4')
GXX = shutil.which('g++') or next(iter(glob.glob(r'C:\msys64\ucrt64\bin\g++.exe')), None)

PROGRAM = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>
struct ppu_context { uint64_t gpr[32], lr, ctr; uint32_t cr, xer; uint64_t thread_id; };
enum { SIZE = 0x40000 };
static uint8_t mem[2][SIZE + 64]; static int side;      /* 0: lifted, 1: native */
static uint8_t* vm_base;
static const unsigned char* g_spu_coh_bits;
static unsigned long long GetTickCount64(void) { return 0; }
static uint8_t* at(uint64_t a) { return mem[side] + ((uint32_t)a %% SIZE); }
static uint8_t  vm_read8(uint64_t a) { return *at(a); }
static uint16_t vm_read16(uint64_t a) { const uint8_t* p = at(a); return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t vm_read32(uint64_t a) { const uint8_t* p = at(a); return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint64_t vm_read64(uint64_t a) { return (uint64_t)vm_read32(a) << 32 | vm_read32(a + 4); }
static unsigned long stores;                              /* the native copy's single stores: its way for reserved lines */
static void vm_write8(uint64_t a, uint64_t v) { *at(a) = (uint8_t)v; stores++; }
static void vm_write16(uint64_t a, uint64_t v) { uint8_t* p = at(a); p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void vm_write32(uint64_t a, uint64_t v) { uint8_t* p = at(a); p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void vm_write64(uint64_t a, uint64_t v) { vm_write32(a, v >> 32); vm_write32(a + 4, v); stores++; }
#define PPU_MM_SNAP
#define DRAIN_TRAMPOLINE(c)
%(rotate)s
%(lifted)s
%(native)s
static uint64_t seed = 88172645463325252ull;
static uint64_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
static int kept(const ppu_context& a, const ppu_context& b)
{
    for (int r = 13; r < 32; r++) if (a.gpr[r] != b.gpr[r]) return 0;
    return a.gpr[1] == b.gpr[1] && a.gpr[2] == b.gpr[2] && a.lr == b.lr && ((a.cr ^ b.cr) & 0x00FFF000u) == 0;
}
static ppu_context fresh(void)
{
    ppu_context c; memset(&c, 0, sizeof c);
    for (int r = 0; r < 32; r++) c.gpr[r] = rnd();
    c.gpr[1] = 0x30000; c.lr = 0x1234; c.cr = (uint32_t)rnd(); c.thread_id = 1;
    return c;
}
int main(void)
{
    static unsigned char bits[(1u << 25) / 8];
    vm_base = mem[1];
    for (uint32_t i = 0; i < SIZE; i++) mem[0][i] = mem[1][i] = (uint8_t)rnd();
    unsigned long apart = 0, single = 0, over = 0, sure = 0, unsure = 0, unsure_bad = 0;
    for (int n = 0; n < 400000; n++) {
        const int overlap = (rnd() %% 5) < 2, lines = (rnd() %% 4) == 0;
        uint32_t len, d, s;
        if (!overlap) {
            const uint32_t k = (uint32_t)(rnd() %% 16);
            len = k < 9 ? (uint32_t)(rnd() %% 81) : k < 15 ? (uint32_t)(rnd() %% 700) : (uint32_t)(rnd() %% 6000);
            do { d = 0x100 + (uint32_t)(rnd() %% (SIZE - 0x4000)); s = 0x100 + (uint32_t)(rnd() %% (SIZE - 0x4000)); }
            while (d != s && (d > s ? d - s : s - d) < len);
            if ((rnd() %% 64) == 0) s = d;
            if ((rnd() %% 8) == 0 && (d > s ? d - s : s - d) > 0x3000 && s >= 0x1000) s = (s & ~0xFFFu) | (d & 0xFFFu) | (rnd() & 1 ? 8 : 0);      /* the page offsets decide the direction */
        } else {
            const uint32_t gap = 1 + (uint32_t)(rnd() %% ((rnd() & 1) ? 16 : 300));
            len = gap + 1 + (uint32_t)(rnd() %% ((rnd() & 1) ? 24 : 500));
            s = 0x1000 + (uint32_t)(rnd() %% (SIZE - 0x4000));
            d = (rnd() & 1) ? s + gap : s - gap;
        }
        memset(bits, 0, SIZE / 128 / 8 + 1);
        if (lines) for (int q = 0; q < 6; q++) { const uint32_t l = (d + (uint32_t)(rnd() %% (len + 300)) - 100) >> 7; if (l < SIZE / 128) bits[l >> 3] |= (unsigned char)(1u << (l & 7)); }
        g_spu_coh_bits = (rnd() & 1) || lines ? bits : nullptr;
        ppu_context start = fresh(), c[2];
        start.gpr[3] = d | (n & 1 ? rnd() << 32 : 0); start.gpr[4] = s | (n & 2 ? rnd() << 32 : 0); start.gpr[5] = len;
        for (side = 0; side < 2; side++) { c[side] = start; stores = 0; (side ? ncaa_memcpy_013E98CC : lifted_013E98CC)(&c[side]); }
        const uint32_t lo = (d < s ? d : s) - 64, hi = (d > s ? d : s) + len + 64;
        const int same = !memcmp(mem[0] + lo, mem[1] + lo, hi - lo);
        const uint32_t gap = d > s ? d - s : s - d; const int back = len > 7 && (s & 0xFFFu) < (d & 0xFFFu);
        const int is_over = gap && gap < len, is_sure = !is_over || len <= 7 || gap >= 48 || back == (d > s);
        int reserved = d < 0x10000;
        if (g_spu_coh_bits && len) for (uint32_t l = d >> 7; l <= (d + len - 1) >> 7; l++) reserved |= bits[l >> 3] >> (l & 7) & 1;
        if (len && (stores != 0) != (reserved || is_over)) { printf("copy %%d: %%lu single stores, lines reserved %%d, overlap %%d (d %%X s %%X n %%u)\n", n, stores, reserved, is_over, d, s, len); return 1; }
        single += stores != 0;
        if (!is_over) apart++; else { over++; if (is_sure) sure++; else { unsure++; unsure_bad += !same; } }
        if (c[0].gpr[3] != c[1].gpr[3] || c[1].gpr[3] != d || !kept(c[0], start) || !kept(c[1], start)) { printf("copy %%d: r3 or a kept register differs (d %%X s %%X n %%u)\n", n, d, s, len); return 1; }
        if (!same && is_sure) { printf("copy %%d differs: d %%X s %%X n %%u, gap %%u, %%s, lines %%d\n", n, d, s, len, gap, back ? "backwards" : "forwards", lines); return 1; }
        if (!same) memcpy(mem[1] + lo, mem[0] + lo, hi - lo);
        if (!(n %% 2000) && memcmp(mem[0], mem[1], SIZE)) { printf("copy %%d: bytes outside the block changed\n", n); return 1; }
    }
    if (memcmp(mem[0], mem[1], SIZE)) { printf("copies: bytes outside the blocks changed\n"); return 1; }
    printf("copies: %%lu apart, %%lu overlapping, of them %%lu sure and the same, %%lu unsure, %%lu of those differ; %%lu by single stores\n", apart, over, sure, unsure, unsure_bad, single);
    if (!unsure_bad || !sure || apart < 100000) return 1;
    g_spu_coh_bits = nullptr;
    unsigned long differ = 0, equal = 0;
    for (int n = 0; n < 400000; n++) {
        const uint32_t a = 0x100 + (uint32_t)(rnd() %% (SIZE - 0x1000)), b = (rnd() %% 16) ? 0x100 + (uint32_t)(rnd() %% (SIZE - 0x1000)) : a + (uint32_t)(rnd() %% 8);
        const uint32_t la = (uint32_t)(rnd() %% 60), common = (uint32_t)(rnd() %% (la + 1));
        if ((a > b ? a - b : b - a) < 200 && a != b && (rnd() & 3)) continue;
        for (side = 0; side < 2; side++) {
            uint8_t* p = mem[side] + a; uint8_t* q = mem[side] + b; uint64_t keep = seed;
            for (uint32_t i = 0; i < la; i++) p[i] = (uint8_t)(1 + rnd() %% 255);
            p[la] = 0;
            if (a != b && (a > b ? a - b : b - a) >= 200) {
                for (uint32_t i = 0; i < 80; i++) q[i] = i < common ? p[i] : (uint8_t)(rnd() %% ((rnd() & 3) ? 256 : 2));
                if (rnd() & 1) q[la] = 0;
                q[80] = 0;
            }
            if (side == 0) seed = keep;
        }
        ppu_context start = fresh(), c[2];
        start.gpr[3] = a | (n & 1 ? rnd() << 32 : 0); start.gpr[4] = b | (n & 2 ? rnd() << 32 : 0);
        for (side = 0; side < 2; side++) { c[side] = start; (side ? ncaa_strcmp_0069D6E4 : lifted_0069D6E4)(&c[side]); }
        if (c[0].gpr[3] != c[1].gpr[3] || !kept(c[0], start) || !kept(c[1], start)) { printf("compare %%d: %%llX and %%llX\n", n, (unsigned long long)c[0].gpr[3], (unsigned long long)c[1].gpr[3]); return 1; }
        if (c[0].gpr[3]) differ++; else equal++;
    }
    if (memcmp(mem[0], mem[1], SIZE)) { printf("compares: memory changed\n"); return 1; }
    printf("compares: %%lu equal, %%lu not\n", equal, differ);
    return equal > 1000 && differ > 1000 ? 0 : 1;
}
'''


def function(text, head):
    i = text.index(head); return text[i:text.index('\n}\n', i) + 3]


@unittest.skipUnless(os.path.isdir(GEN), 'no lifted code: it is made from the game')
@unittest.skipUnless(GXX, 'no C++ compiler')
class NativeMem(unittest.TestCase):
    def test_same_as_lifted(self):
        lifted = {}; rotate = ''
        for path in sorted(glob.glob(os.path.join(GEN, 'ppu_recomp_*.cpp'))):
            with open(path, encoding='utf-8', errors='replace') as f: text = f.read()
            for n in NAMES:
                head = 'void func_%s(ppu_context* ctx) {' % n
                if head not in text: continue
                i = text.index('/* Rotate helpers */'); rotate = text[i:text.index('\nvoid func_', i)]
                lifted[n] = function(text, head).replace('void func_', 'static void lifted_').replace('func_' + n + '(ctx)', 'lifted_' + n + '(ctx)')
        self.assertEqual(sorted(lifted), sorted(NAMES), 'the two functions are not in the lifted code')
        rotate = '\n'.join(l for l in rotate.split('\n') if not l.startswith('#'))
        for n in NAMES: self.assertNotIn('func_', lifted[n].replace('lifted_', ''))      # neither calls another function
        with open(LOADER, encoding='utf-8', errors='replace') as f: loader = f.read().replace('\r\n', '\n')
        i = loader.index('#define NATIVE_MEMCPY_DEFAULT'); native = loader[i:loader.index('/* NATIVE_MEM ends */', i)].replace('extern "C" void', 'static void')
        src = PROGRAM % {'rotate': rotate, 'lifted': lifted[NAMES[0]] + lifted[NAMES[1]], 'native': native}
        with tempfile.TemporaryDirectory() as d:
            c, exe = os.path.join(d, 't.cpp'), os.path.join(d, 't.exe')
            with open(c, 'w', encoding='utf-8') as f: f.write(src)
            env = dict(os.environ, PATH=os.path.dirname(GXX) + os.pathsep + os.environ.get('PATH', ''))
            r = subprocess.run([GXX, '-O1', '-w', '-std=c++17', c, '-o', exe], capture_output=True, text=True, env=env)
            self.assertEqual(r.returncode, 0, r.stderr[-3000:])
            r = subprocess.run([exe], capture_output=True, text=True, env=env)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            if '-v' in sys.argv: print(r.stdout.strip())


if __name__ == '__main__':
    unittest.main()
