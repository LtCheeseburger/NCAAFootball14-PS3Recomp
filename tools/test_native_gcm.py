"""The native command writers of the toolkit (NATIVE_GCM: six of patch 0115 and the constant block writer func_008DEDC0)
against the lifted functions they replace.

Both are run on the same random arguments, with the command buffer full now and then so that the context's callback is
called, and must leave the same words in the buffer, the same context, the same calls of the callback and the registers a
function has to keep.

TEX_OFF, which leaves out "texture off" commands for units 7 to 15 that the writer func_01230628 has sent already: a long
run of calls on two contexts with two buffers each, where the registers a reader of the commands ends with must be those the
lifted writer's commands give after every call; with TEX_OFF=check every word must be the lifted one, some of them marked,
and every marked one must say what the register holds.
Needs the lifted code (build/gen/ppu_v102), which is made from the game: without it the test is skipped.
"""
import glob, os, re, shutil, subprocess, sys, tempfile, unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN = os.path.join(ROOT, 'build', 'gen', 'ppu_v102')
LOADER = os.path.join(ROOT, 'external', 'ps3recomp', 'runtime', 'ppu', 'ppu_loader.cpp')
NAMES = ('01230584', '01230628', '01230D0C', '012311E4', '012312C8', '01231F94', '008DEDC0')
GXX = shutil.which('g++') or next(iter(glob.glob(r'C:\msys64\ucrt64\bin\g++.exe')), None)

PROGRAM = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>
#include <initializer_list>
struct ppu_context { uint64_t gpr[32], lr, ctr; uint32_t cr, xer; uint64_t thread_id; };
static uint8_t mem[2][0x400000]; static int side;      /* 0: lifted, 1: native */
static uint8_t* vm_base;
static uint32_t rd32(uint64_t a) { const uint8_t* p = mem[side] + (uint32_t)a; return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void wr32(uint64_t a, uint32_t v) { uint8_t* p = mem[side] + (uint32_t)a; p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static uint32_t vm_read32(uint64_t a) { return rd32(a); }
static uint64_t vm_read64(uint64_t a) { return (uint64_t)rd32(a) << 32 | rd32(a + 4); }
static void vm_write32(uint64_t a, uint64_t v) { wr32(a, (uint32_t)v); }
static void vm_write64(uint64_t a, uint64_t v) { wr32(a, (uint32_t)(v >> 32)); wr32(a + 4, (uint32_t)v); }
static inline uint32_t nv_rd32(uint32_t a) { return rd32(a); }
static inline void nv_wr32(uint32_t a, uint32_t v) { wr32(a, v); }
static inline void nv_wr64(uint32_t a, uint64_t v) { vm_write64(a, v); }
#define PPU_MM_SNAP
#define DRAIN_TRAMPOLINE(c)
static void (*g_trampoline_fn)(void*) = nullptr;
enum { GC = 0x1000, CB = 0x1100, GCB = 0x1200, BUF = 0x2000, BUF2 = 0x8000, SRC = 0x10000, SP = 0x30000, LONG_A = 0x100000, LONG_B = 0x200000 };
static uint64_t calls[2], said[2]; static int refuse;
/* The context's callback: a new buffer, or a refusal. What it was called with goes into a sum. */
static void ps3_indirect_call(ppu_context* ctx)
{
    uint64_t h = calls[side] * 1099511628211ull + 7;
    for (uint64_t v : { ctx->gpr[3], ctx->gpr[4], ctx->ctr, ctx->gpr[2], ctx->lr })      /* not the stack pointer: the frames differ in size */ h = (h ^ (uint32_t)v) * 1099511628211ull;
    said[side] ^= h; calls[side]++;
    if (refuse) { ctx->gpr[3] = 5; return; }
    wr32(GC + 8, BUF2); wr32(GC + 4, BUF2 + 0x1000); ctx->gpr[3] = 0;
}
%(rotate)s
%(lifted)s
%(native)s
static uint64_t seed = 88172645463325252ull;
static uint64_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
static int kept(const ppu_context& a, const ppu_context& b)
{
    for (int r = 13; r < 32; r++) if (a.gpr[r] != b.gpr[r]) return 0;
    return a.gpr[1] == b.gpr[1] && (uint32_t)a.gpr[2] == (uint32_t)b.gpr[2] && a.lr == b.lr && ((a.cr ^ b.cr) & 0x00FFF000u) == 0;
}
typedef void (*fn)(ppu_context*);
static const fn lifted[] = { %(lifted_list)s }, native[] = { %(native_list)s };
/* Random arguments, the buffer full now and then. */
static int same_as_lifted(void)
{
    for (int f = 0; f < 7; f++) for (int n = 0; n < 200000; n++) {
        ppu_context start; memset(&start, 0, sizeof start);
        for (int r = 13; r < 32; r++) start.gpr[r] = rnd();
        for (int r = 4; r <= 10; r++) start.gpr[r] = n & 1 ? rnd() : rnd() & 0xFFFFFFFFu;
        start.gpr[3] = GC; start.gpr[1] = SP; start.gpr[2] = 0x01C75050ull; start.lr = 0x1234; start.cr = (uint32_t)rnd(); start.thread_id = 1;
        uint32_t room = (uint32_t)(rnd() %% 7) * 4;       /* 0 to 24 bytes left: the six need 8 or 16 */
        if (f == 6) {                                        /* rows, from where, how many: up to 40 rows, 5 commands and a rest */
            const uint32_t rows = (uint32_t)(rnd() %% 41), need = (rows / 8) * 0x88 + (rows %% 8 ? (rows %% 8) * 16 + 8 : 0);
            start.gpr[5] = rows | (n & 1 ? rnd() << 32 : 0); start.gpr[6] = (SRC + (uint32_t)(rnd() %% 0x400) * 4) | (n & 1 ? rnd() << 32 : 0);
            room = (rnd() & 1) ? need + (uint32_t)(rnd() %% 3) * 4 : (uint32_t)(rnd() %% (need / 4 + 1)) * 4;
        }
        refuse = (rnd() & 7) == 0;
        ppu_context c[2];
        for (side = 0; side < 2; side++) {
            memset(mem[side] + GC, 0, 0x200); memset(mem[side] + BUF, 0x55, 0x1000); memset(mem[side] + BUF2, 0x55, 0x1000);
            wr32(GC + 4, BUF + 0x40 + room); wr32(GC + 8, BUF + 0x40); wr32(GC + 0xC, CB); wr32(CB, 0x00ABCDE0); wr32(CB + 4, 0x00777770);
            c[side] = start; (side ? native[f] : lifted[f])(&c[side]);
            if (!kept(c[side], start)) { printf("function %%d: stack, link, TOC or a register it has to keep not put back (side %%d)\n", f, side); return 1; }
        }
        if (memcmp(mem[0] + GC, mem[1] + GC, 0x200) || memcmp(mem[0] + BUF, mem[1] + BUF, 0x1000) || memcmp(mem[0] + BUF2, mem[1] + BUF2, 0x1000) ||
            calls[0] != calls[1] || said[0] != said[1]) { printf("function %%d differs at try %%d (room %%u, refuse %%d)\n", f, n, room, refuse); return 1; }
    }
    printf("ok %%llu callbacks\n", (unsigned long long)calls[0]);
    return calls[0] > 1000 ? 0 : 1;
}
/* TEX_OFF=1 and =check: what a reader of the commands holds for each unit, after every call. */
static int texture_off(int check)
{
    static uint32_t held[2][16], run[16]; uint32_t ctx_at = GC; unsigned long left_out = 0, marked = 0, sent = 0;
    for (side = 0; side < 2; side++) for (uint32_t g = GC; g <= GCB; g += GCB - GC) {
        const uint32_t buf = g == GC ? LONG_A : LONG_B;
        wr32(g + 4, buf + 0x40000); wr32(g + 8, buf); wr32(g + 0xC, CB);
    }
    memset(held, 0xEE, sizeof held); memset(run, 0xEE, sizeof run);
    for (int n = 0; n < 2000000; n++) {
        /* A word may only be left out or marked after the same word in the same run of calls: one context, one buffer.
         * Whatever was sent before that run may be read in another order, or by someone else. */
        const int other_buffer = (rnd() %% 211) == 0;
        if ((rnd() %% 97) == 0) { ctx_at = ctx_at == GC ? GCB : GC; memset(run, 0xEE, sizeof run); }
        if (other_buffer) memset(run, 0xEE, sizeof run);
        ppu_context start; memset(&start, 0, sizeof start);
        start.gpr[3] = ctx_at; start.gpr[1] = SP; start.gpr[2] = 0x01C75050ull; start.lr = 0x1234; start.thread_id = 1;
        start.gpr[4] = (rnd() %% 4) ? 7 + rnd() %% 9 : rnd() %% 16;               /* the unit */
        start.gpr[5] = (rnd() %% 5) == 0;                                       /* on */
        start.gpr[6] = (rnd() %% 3) ? 0 : rnd() %% 3; start.gpr[7] = (rnd() %% 3) ? 0x0C00 : rnd() %% 3; start.gpr[8] = (rnd() %% 3) ? 0 : rnd() %% 4;
        uint32_t word[2][2], count[2];
        for (side = 0; side < 2; side++) {
            if (other_buffer) { const uint32_t base = ctx_at == GC ? LONG_A : LONG_B, to = rd32(ctx_at + 4) == base + 0x40000 ? base + 0x40000 : base;
                                wr32(ctx_at + 8, to); wr32(ctx_at + 4, to + 0x40000); }       /* the context is given another list to fill */
            if (rd32(ctx_at + 8) + 64 > rd32(ctx_at + 4)) wr32(ctx_at + 8, rd32(ctx_at + 4) - 0x40000);
            const uint32_t before = rd32(ctx_at + 8);
            ppu_context c = start; (side ? native[1] : lifted[1])(&c);
            count[side] = (rd32(ctx_at + 8) - before) / 4; word[side][0] = rd32(before); word[side][1] = rd32(before + 4);
            if (count[side] != 2 && !(side && count[side] == 0 && !check)) { printf("texture off: %%u words at call %%d\n", count[side], n); return 1; }
            if (side && (!count[1] || (word[1][1] & 8u)) && run[start.gpr[4]] != word[0][1]) { printf("texture off: call %%d leaves out or marks a word this run has not sent\n", n); return 1; }
            if (side) run[start.gpr[4]] = word[0][1];
            if (!count[side]) { left_out++; continue; }
            const uint32_t unit = ((word[side][0] & 0x1FFCu) - 0x1A0Cu) / 0x20u; uint32_t v = word[side][1];
            if (unit > 15) { printf("texture off: header %%08X\n", word[side][0]); return 1; }
            if (side && (v & 8u)) {
                marked++; v &= ~8u;
                if (!check || held[1][unit] != v) { printf("texture off: call %%d marks %%08X, unit %%u holds %%08X\n", n, v, unit, held[1][unit]); return 1; }
            }
            if (side) { sent++; if (word[0][0] != word[1][0] || word[0][1] != v) { printf("texture off: call %%d sends %%08X %%08X, the lifted writer %%08X %%08X\n", n, word[1][0], v, word[0][0], word[0][1]); return 1; } }
            held[side][unit] = v;
        }
        if (memcmp(held[0], held[1], sizeof held[0])) { printf("texture off: the units differ after call %%d\n", n); return 1; }
    }
    printf("texture off%%s: %%lu sent, %%lu left out, %%lu marked\n", check ? " (check)" : "", sent, left_out, marked);
    return check ? (marked > 100000 && !left_out ? 0 : 1) : (left_out > 100000 && !marked ? 0 : 1);
}
int main(int argc, char** argv)
{
    vm_base = mem[1];
    for (uint32_t i = 0; i < 0x2000; i++) mem[0][SRC + i] = mem[1][SRC + i] = (uint8_t)rnd();
    const char* e = getenv("TEX_OFF");
    if (argc > 1 && !strcmp(argv[1], "off")) return e && (*e == '1' || *e == 'c') ? texture_off(*e == 'c') : 1;
    return e && *e == '0' ? same_as_lifted() : 1;
}
'''


def function(text, head):
    i = text.index(head); return text[i:text.index('\n}\n', i) + 3]


@unittest.skipUnless(os.path.isdir(GEN), 'no lifted code: it is made from the game')
@unittest.skipUnless(GXX, 'no C++ compiler')
class NativeGcm(unittest.TestCase):
    def test_same_as_lifted(self):
        lifted = ''
        found = {}
        for path in sorted(glob.glob(os.path.join(GEN, 'ppu_recomp_*.cpp'))):
            with open(path, encoding='utf-8', errors='replace') as f: text = f.read()
            for n in NAMES:
                if 'void func_%s(ppu_context* ctx) {' % n not in text: continue
                i = text.index('/* Rotate helpers */'); rotate = text[i:text.index('\nvoid func_', i)]
                rotate = '\n'.join(l for l in rotate.split('\n') if not l.startswith('#'))
                found[n] = function(text, 'void func_%s(ppu_context* ctx) {' % n).replace('void func_', 'static void lifted_')
        lifted = ''.join(found.get(n, '') for n in NAMES)
        self.assertTrue(lifted, 'the six functions are not in the lifted code')
        self.assertEqual(lifted.count('static void lifted_'), len(NAMES), 'not all of the functions are in the lifted code')
        for n in NAMES: self.assertNotIn('func_' + n + '(ctx)', lifted)          # none calls another: nothing left to resolve
        with open(LOADER, encoding='utf-8', errors='replace') as f: loader = f.read().replace('\r\n', '\n')
        native = function(loader, 'static uint32_t gcmn_reserve(ppu_context* ctx, uint32_t gc, uint32_t words, uint32_t ret)\n{')
        i = loader.index('#define GCMN_ARGS'); native += loader[i:loader.index("/* A lifted function's host code", i)].replace('extern "C" void', 'static void')
        src = PROGRAM % {'rotate': rotate, 'lifted': lifted, 'native': native, 'lifted_list': ', '.join('lifted_' + n for n in NAMES),
                         'native_list': ', '.join('ncaa_gcm_' + ('const_block_' if n == '008DEDC0' else '') + n for n in NAMES)}
        with tempfile.TemporaryDirectory() as d:
            c, exe = os.path.join(d, 't.cpp'), os.path.join(d, 't.exe')
            with open(c, 'w', encoding='utf-8') as f: f.write(src)
            env = dict(os.environ, PATH=os.path.dirname(GXX) + os.pathsep + os.environ.get('PATH', ''))
            r = subprocess.run([GXX, '-O1', '-w', '-std=c++17', c, '-o', exe], capture_output=True, text=True, env=env)
            self.assertEqual(r.returncode, 0, r.stderr[-3000:])
            said = ''
            for args, mode in (([], '0'), (['off'], '1'), (['off'], 'check')):      # the switch is read once: a run for each value
                r = subprocess.run([exe] + args, capture_output=True, text=True, env=dict(env, TEX_OFF=mode))
                self.assertEqual(r.returncode, 0, 'TEX_OFF=%s: ' % mode + r.stdout + r.stderr)
                said += r.stdout
            if '-v' in sys.argv: print(said.strip())


if __name__ == '__main__':
    unittest.main()
