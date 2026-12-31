"""Make the lifted PowerPC code cheaper to run: rewrites of the generated C++ text. The results of the code stay the same.

  python -I tools/ppu_rewrite.py <lift>\\ppu_v102 <output folder> [--jobs N] [--check]

--check runs every step and prints the counts without making the output folder: for after a change to the lifter or the hotfixes.

About two thirds of the time in lifted code is the imitation of the PowerPC, not the game's own work. Four steps, from
another contributor's speed package (docs/game-code-rewrites.md says what each does and how it was checked):

  restrict  the context pointer of every function is __restrict, so registers can stay in host registers
  simd      vperm, lvlx and lvrx as byte shuffles in place of 16-step loops
  vmx       vrsqrtefp and vrefp on four lanes at once
  cheap     loads and stores with one test or none, real tail calls, indirect calls through a table in the library,
            register save helpers pasted into their callers, flags as local variables, one NaN test per operation,
            vector loads, stores and simple operations as single instructions

ORDER. The input is the lifter's output AFTER tools/ppu_hotfix.py, which also runs tools/native_vmx.py: both read the
text as the lifter writes it. This script refuses a tree without their marks, refuses its own output as input, and
never changes the input: the result is a second tree, and tools/build_game_dll.py compiles that one. ppu_hotfix.py
in turn refuses a rewritten tree. A stopped run leaves only <output>.part, which the next run throws away.

SWITCHES, read when game.dll is built:
  NCAA_REWRITE=0             none of it: the library is compiled from the lift, as before
  NCAA_REWRITE_SKIP=a,b      leave steps out: restrict, simd, vmx, cheap; and three parts of cheap alone: icall (indirect
                             calls go to the program's dispatcher again), push (register saves on the stack ask the
                             SPU bitmap again), nj (the vector helpers get VSCR = 0 and keep denormal floats, as
                             before the correction of 2026-12-30; see VSCR below)

Every rewrite counts its places and stops when the text is not what it expects, so that a change in the lifter or a
new hotfix cannot make it do less without a word. Only the standard library is used.
"""
import argparse, collections, ctypes, glob, hashlib, json, multiprocessing as mp, os, re, shutil, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
HEADERS = os.path.join(ROOT, 'game', 'dll', 'rewrite')
STEPS = ('restrict', 'simd', 'vmx', 'cheap')
PARTS = ('icall', 'push', 'nj')                # parts of cheap that can be left out alone
STEP_HEADERS = {'simd': ('ppu_simd.h',), 'vmx': ('ppu_vmx_fast.h',), 'cheap': ('cheap_mm.h', 'cheap_ops.h', 'cheap_vmx.h')}
STAMP = 'rewrite.json'
MARK = '/* tools/ppu_rewrite.py: '             # in the generated header of a rewritten tree
HOTFIX_MARK = 'ncaa14-hotfix'
# Functions the program replaces at start with host code, by a jump written over their first bytes (ncaa_native_replace,
# runtime/ppu/ppu_loader.cpp). They must stay functions of their own: a copy the compiler pasted into a caller would
# go on running the lifted code. A patch that replaces another function must add it here; where the toolkit's source is
# at hand (not in a release) the script compares the two and stops, and so does tools/test_ppu_rewrite.py.
NATIVE_REPLACED = ('00F0D524', '00558928', '0068F508', '005A8730', '01230628', '01230D0C', '012312C8', '01230584', '012311E4', '01231F94', '008DEDC0', '0069D6E4', '013E98CC')
LOADER = os.path.join(ROOT, 'external', 'ps3recomp', 'runtime', 'ppu', 'ppu_loader.cpp')


class Stop(Exception):
    """A text that is not what a rewrite expects. Not SystemExit: that would end a worker process without a word."""


def need(ok, text):
    if not ok: raise Stop(text)


def steps(env=None):
    """The steps the switches ask for, in order; parts of cheap that are left out follow as 'no-<part>'."""
    env = os.environ if env is None else env
    if env.get('NCAA_REWRITE', '').strip() == '0': return ()
    skip = {s for s in re.split(r'[,; ]+', env.get('NCAA_REWRITE_SKIP', '').strip().lower()) if s}
    if skip - set(STEPS) - set(PARTS):
        raise SystemExit('NCAA_REWRITE_SKIP: unknown %s. Known: %s' % (', '.join(sorted(skip - set(STEPS) - set(PARTS))), ', '.join(STEPS + PARTS)))
    out = tuple(s for s in STEPS if s not in skip)
    return out + (tuple('no-' + p for p in PARTS if p in skip) if 'cheap' in out else ())


def default_jobs(cores=None, memory=None):
    """One worker per logical processor, but no more than the free memory carries. Measured on v1.02: under 0.1 GB a
    worker and 0.53 GB for the analysis of all functions in the main process. Counted here: 0.2 GB a worker, 0.6 GB
    for the main process, and 1.5 GB that stay free for everything else."""
    if memory is None:
        if HERE not in sys.path: sys.path.insert(0, HERE)      # python -I leaves the script's folder out
        import build_game_dll
        memory = build_game_dll.memory_gb()
    return max(1, min(cores or os.cpu_count() or 4, int(round((memory[1] - 2.1) * 10)) // 2))


def read(path):
    with open(path, encoding='latin-1', newline='') as f: return f.read()


def write(path, text):
    with open(path, 'w', encoding='latin-1', newline='') as f: f.write(text)


def newline(text): return '\r\n' if '\r\n' in text else '\n'


# --- restrict ----------------------------------------------------------------------------------------------------------
# Every lifted function keeps the PPU registers in *ctx. A guest store goes through a pointer the compiler cannot tell
# apart from ctx, so after every store it reads every register again. __restrict promises that inside the function
# *ctx is only reached through ctx. What would break the promise is runtime code that is called WITHOUT ctx and reaches
# this thread's context another way (g_active_ctx). From lifted code that is ppu_stwcx32 and ppu_stdcx64, which read
# reserve_addr and reserve_ver: each store-conditional gets PPU_CTX_SYNC first, an empty asm that takes ctx and
# clobbers memory, so every register is in *ctx before the call. The out-of-line store path (ppu_resv_break_line) can
# also refresh this thread's reserve_ver; a stale value there costs a store-conditional that is tried again. The host
# functions our hotfixes call without ctx (ncaa_timer_step, ncaa_timer_left, ncaa_loop_rest) do not touch a context.
SIG = re.compile(r'^void (func_[0-9A-F]+)\(ppu_context\* ctx\) \{', re.M)
ANY_DEF = re.compile(r'^void func_\w+\(', re.M)
STC = re.compile(r'int _sc = \(ctx->reserve_addr == \(uint32_t\)ea\) && ppu_st[wd]cx')
STC_CALL = re.compile(r'\bppu_st[wd]cx(?:32|64)\(')
RESV_VER = 'extern volatile uint64_t* g_resv_ver;'
SYNC = ('/* tools/ppu_rewrite.py, restrict: every register into *ctx before a runtime call that reads it through g_active_ctx */\n'
        '#define PPU_CTX_SYNC __asm__ volatile("" : : "r"(ctx) : "memory");')


def restrict(s, cnt):
    defs = len(ANY_DEF.findall(s))
    s, a = SIG.subn(r'void \1(ppu_context* __restrict ctx) {', s)
    need(a == defs, 'restrict: %d of %d function definitions are not written as "void func_X(ppu_context* ctx) {"' % (defs - a, defs))
    s, b = STC.subn(lambda m: 'PPU_CTX_SYNC ' + m.group(0), s)
    calls = len(STC_CALL.findall(s))
    need(b == calls, 'restrict: %d of %d store-conditionals are not written as expected, so they would read a stale context' % (calls - b, calls))
    cnt['restrict: functions'] += a; cnt['restrict: store-conditionals'] += b
    return s


# --- simd --------------------------------------------------------------------------------------------------------------
_V = r'(\d+)'
SIMD = [
    ('vperm', re.compile(r'\{ uint8_t\* a = \(uint8_t\*\)&ctx->vr\[' + _V + r'\]; uint8_t\* b = \(uint8_t\*\)&ctx->vr\[' + _V +
                         r'\]; uint8_t\* c = \(uint8_t\*\)&ctx->vr\[' + _V + r'\]; uint8_t\* d = \(uint8_t\*\)&ctx->vr\[' + _V +
                         r'\]; uint8_t tmp\[16\]; for \(int i = 0; i < 16; i\+\+\) \{ uint8_t sel = c\[i\] & 0x1F; '
                         r'tmp\[i\] = \(sel < 16\) \? a\[sel\] : b\[sel - 16\]; \} memcpy\(d, tmp, 16\); \}'),
     lambda m: 'ppu_vperm(&ctx->vr[%s], &ctx->vr[%s], &ctx->vr[%s], &ctx->vr[%s]);' % (m[4], m[1], m[2], m[3]),
     'uint8_t sel = c[i] & 0x1F'),
    ('lvlx', re.compile(r'uint32_t sh = \(uint32_t\)\(ea & 0xF\); uint8_t\* m = vm_base \+ \(uint32_t\)\(ea & ~0xFULL\); '
                        r'uint8_t\* d = \(uint8_t\*\)&ctx->vr\[' + _V + r'\]; for \(int i = 0; i < 16; i\+\+\) '
                        r'd\[i\] = \(sh \+ \(uint32_t\)i < 16\) \? m\[sh \+ i\] : 0; \}'),
     lambda m: 'ppu_lvlx(&ctx->vr[%s], ea); }' % m[1], '? m[sh + i] : 0'),
    ('lvrx', re.compile(r'uint32_t sh = \(uint32_t\)\(ea & 0xF\); uint8_t\* m = vm_base \+ \(uint32_t\)\(ea & ~0xFULL\); '
                        r'uint8_t\* d = \(uint8_t\*\)&ctx->vr\[' + _V + r'\]; for \(int i = 0; i < 16; i\+\+\) '
                        r'd\[i\] = \(\(uint32_t\)i >= 16u - sh\) \? m\[i - \(int\)\(16u - sh\)\] : 0; \}'),
     lambda m: 'ppu_lvrx(&ctx->vr[%s], ea); }' % m[1], '? m[i - (int)(16u - sh)] : 0'),
]


def simd(s, cnt):
    for name, rx, to, loop in SIMD:
        s, n = rx.subn(to, s); cnt['simd: ' + name] += n
        need(loop not in s, 'simd: %d %s loops are not written as expected and would stay byte loops' % (s.count(loop), name))
    return s


# --- vmx ---------------------------------------------------------------------------------------------------------------
INC_VMX = '#include "ppu_vmx.h"   /* exact VMX semantics (runtime/ppu/ppu_vmx.h) */'
INC_FAST = '#include "ppu_vmx_fast.h"'


def vmx(s, cnt):
    need(s.count(INC_VMX) == 1, 'vmx: the line that includes ppu_vmx.h is there %d times, not once' % s.count(INC_VMX))
    s = s.replace(INC_VMX, INC_VMX + newline(s) + INC_FAST)
    cnt['vmx: vrsqrtefp'] += s.count('vmx_vrsqrtefp('); cnt['vmx: vrefp'] += s.count('vmx_vrefp(')
    return s.replace('vmx_vrsqrtefp(', 'ppu_vrsqrtefp4(').replace('vmx_vrefp(', 'ppu_vrefp4(')


# --- cheap: flags ------------------------------------------------------------------------------------------------------
FN = re.compile(r'^void func_([0-9A-F]{8})\(ppu_context\* (?:__restrict )?ctx\) \{')
LAB = re.compile(r'^\s*(loc_[0-9A-F]+):')
GOTO = re.compile(r'goto (\w+);')
CALL = re.compile(r'\bfunc_([0-9A-F]{8})\(ctx\);')
TAIL = re.compile(r'\{ g_trampoline_fn = \(void\(\*\)\(void\*\)\)func_([0-9A-F]{8}); return; \}')
PLAIN_CALL = re.compile(r'(ctx->lr = 0x[0-9A-Fa-f]+; )func_[0-9A-F]{8}\(ctx\); DRAIN_TRAMPOLINE\(ctx\);(.*)$')
CA = 1 << 32
bit = lambda b: 1 << b
fld = lambda f: 0xF << (4 * f)                 # bit b of the set = CR bit b (0 = the most significant)
NV = fld(2) | fld(3) | fld(4)                  # the fields a function must hand back as it got them
L = 'lges'
var = lambda b: 'c%d%s' % (b >> 2, L[b & 3])

R_CMP = re.compile(r'\{ (u?int64_t|double) a = ([^;]*); (u?int64_t|double) b = ([^;]*); uint32_t cr_val = ([^;]*); ctx->cr = \(ctx->cr & ~\(0xFu << (\d+)\)\) \| \(cr_val << \6\); \}')
R_REC = re.compile(r'uint32_t _c = \(_r < 0\) \? 8u : \(_r > 0\) \? 4u : 2u; _c \|= \(uint32_t\)\(\(ctx->xer >> 31\) & 1u\); ctx->cr = \(ctx->cr & 0x0FFFFFFFu\) \| \(_c << 28\);')
R_LOG = re.compile(r'\{ uint32_t a = \(ctx->cr >> \(31 - (\d+)\)\) & 1; uint32_t b = \(ctx->cr >> \(31 - (\d+)\)\) & 1; ctx->cr = \(ctx->cr & ~\(1u << \(31 - (\d+)\)\)\) \| \((.*) << \(31 - \3\)\); \}')
R_C6 = re.compile(r'\{ uint32_t _c6 = (.*?); ctx->cr = \(ctx->cr & ~0xF0u\) \| \(_c6 << 4\); \}')
R_FP = re.compile(r'ctx->cr = \(ctx->cr & ~0x0F000000u\) \| \(\(ctx->fpscr >> 4\) & 0x0F000000u\);')
R_SC = re.compile(r'ctx->cr = \(ctx->cr & ~\(0xFu << 28\)\) \| \(_sc \? \(2u << 28\) : 0u\) \| \(\(ctx->xer >> 31\) << 28\);')
R_MCRF = re.compile(r'\{ uint32_t field = \(ctx->cr >> (\d+)\) & 0xF; ctx->cr = \(ctx->cr & ~\(0xFu << (\d+)\)\) \| \(field << \2\); \}')
R_MFCR = re.compile(r'^(\s*)ctx->gpr\[(\d+)\] = ctx->cr;')
R_MTF = re.compile(r'ctx->cr = \(ctx->cr & 0x([0-9A-F]{8})u\) \| \(\(uint32_t\)ctx->gpr\[(\d+)\] & 0x([0-9A-F]{8})u\);')
R_MTA = re.compile(r'ctx->cr = \(uint32_t\)ctx->gpr\[(\d+)\];')
R_TST = re.compile(r'\(\(ctx->cr >> (\d+)\) & 1\)')
CMP_INT = '((a < b) ? 8 : (a > b) ? 4 : 2) | ((ctx->xer >> 31) & 1u)'
CMP_FP = '(a != a || b != b) ? 1 : (a < b) ? 8 : (a > b) ? 4 : 2'
XER_SET = 'ctx->xer = '
XER_CARRY = 'ctx->xer = (ctx->xer & ~(1u << 29)) | '     # the only way lifted code writes XER: the carry bit


def flags(s):
    """One statement: (new text, bits read, bits mfcr reads, bits written)."""
    rd = wr = 0; mf = 0
    def cmp_(m):
        nonlocal wr
        f = 7 - int(m[6]) // 4; wr |= fld(f)
        need(m[5] in (CMP_INT, CMP_FP), 'cheap: a compare that is not known: ' + m[0][:300])
        kind = {CMP_INT: 'CMPI', CMP_FP: 'CMPF'}[m[5]]
        need((kind == 'CMPF') == (m[1] == 'double') and m[1] == m[3], 'cheap: a compare of mixed types: ' + m[0][:300])
        return '{ %s a = %s; %s b = %s; %s(%d) }' % (m[1], m[2], m[3], m[4], kind, f)
    def rec(m):
        nonlocal wr
        wr |= fld(0); return 'CMPR(0)'
    def log(m):
        nonlocal rd, wr
        a, b, d = int(m[1]), int(m[2]), int(m[3]); rd |= bit(a) | bit(b); wr |= bit(d)
        return '{ uint32_t a = %s, b = %s; %s = %s; }' % (var(a), var(b), var(d), m[4])
    def c6(m):
        nonlocal wr
        wr |= fld(6); return '{ const uint32_t _n = %s; CRNIB(6, _n) }' % m[1]
    def fp(m):
        nonlocal wr
        wr |= fld(1); return '{ const uint32_t _n = ctx->fpscr >> 28; CRNIB(1, _n) }'
    def sc(m):
        nonlocal wr
        wr |= fld(0); return 'c0l = 0; c0g = 0; c0e = (_sc != 0); c0s = _so;'
    def mcrf(m):
        nonlocal rd, wr
        a, d = 7 - int(m[1]) // 4, 7 - int(m[2]) // 4; rd |= fld(a); wr |= fld(d)
        return ' '.join('c%d%s = c%d%s;' % (d, x, a, x) for x in L)
    def mfcr(m):
        nonlocal mf
        mf |= 0xFFFFFFFF; return '%sctx->gpr[%s] = @MFCR@;' % (m[1], m[2])
    def mtf(m):
        nonlocal wr
        k = int(m[3], 16); fs = [f for f in range(8) if k & (0xF0000000 >> 4 * f)]
        need(int(m[1], 16) == k ^ 0xFFFFFFFF and k == sum(0xF0000000 >> 4 * f for f in fs), 'cheap: a mtcrf of part of a field: ' + m[0])
        for f in fs: wr |= fld(f)
        return '{ const uint32_t _w = (uint32_t)ctx->gpr[%s]; %s }' % (m[2], ' '.join('CRNIB(%d, _w >> %d)' % (f, 28 - 4 * f) for f in fs))
    def mta(m):
        nonlocal wr
        wr |= 0xFFFFFFFF; return '{ const uint32_t _w = (uint32_t)ctx->gpr[%s]; CRALL(_w) }' % m[1]
    def tst(m):
        nonlocal rd
        b = 31 - int(m[1]); rd |= bit(b); return var(b)
    if 'ctx->cr' in s:
        s = R_CMP.sub(cmp_, s); s = R_REC.sub(rec, s); s = R_LOG.sub(log, s); s = R_C6.sub(c6, s)
        s = R_FP.sub(fp, s); s = R_SC.sub(sc, s); s = R_MCRF.sub(mcrf, s); s = R_MFCR.sub(mfcr, s)
        s = R_MTF.sub(mtf, s); s = R_MTA.sub(mta, s); s = R_TST.sub(tst, s)
        need('ctx->cr' not in s, 'cheap: a use of the condition register that is not known: ' + s.strip()[:300])
    if 'ctx->xer' in s:
        need(s.count(XER_SET) == s.count(XER_CARRY), 'cheap: XER is written other than in its carry bit: ' + s.strip()[:300])
        if '(ctx->xer >> 29)' in s: rd |= CA                          # adde and friends: read, then write
        s = s.replace('(ctx->xer >> 31)', '_so')
        if XER_SET in s or '&ctx->xer' in s: wr |= CA
        s = s.replace('ctx->xer', '_xer')
    return s, rd, mf, wr


def split(text):
    """[(name or None, [lines])] of a file: the functions, and what stands between them."""
    out = []; cur = []; name = None
    for l in text.split('\n'):
        l += '\n'
        if name is None:
            m = FN.match(l)
            if m:
                out.append((None, cur)); cur = [l]; name = m[1]
            else: cur.append(l)
        else:
            cur.append(l)
            if l.startswith('}'):
                out.append((name, cur)); cur = []; name = None
    need(name is None, 'cheap: func_%s has no end' % name)
    if cur and cur[-1] == '\n': cur[-1] = ''          # the split's own last piece, when the text ends with a newline
    else: cur[-1] = cur[-1][:-1]
    out.append((None, cur)); return out


def parse(lines):
    """Control flow of a function: nodes [use, mfcr, def, callee|None, tail callee|None, successors, falls through?, kind]."""
    nodes = []; labels = {}
    use = mfs = de = 0
    def close(callee=None, tail=None, gotos=(), fall=True, kind=''):
        nonlocal use, mfs, de
        nodes.append([use, mfs, de, callee, tail, list(gotos), fall, kind]); use = mfs = de = 0
    for l in lines[1:-1]:
        m = LAB.match(l)
        if m:
            close(); labels[m[1]] = len(nodes)
            l = l[m.end():]
        s = l
        if 'ctx->cr' in s or 'ctx->xer' in s:
            _, r, f, w = flags(s)
            use |= r & ~de; mfs |= f & ~de; de |= w
        body = s.strip()
        # A statement that one of our hotfixes changed may hold its jump anywhere: take it to fall through as well.
        cond = (body.startswith('if (') and not re.match(r'if \((/\*.*?\*/ )?1\)', body)) or HOTFIX_MARK in body
        t = TAIL.search(s); g = GOTO.findall(s); c = CALL.search(s)
        if 'switch ((uint32_t)ctx->ctr)' in s: close(gotos=g, fall=False, kind='itail'); continue
        if c: close(callee=c[1])
        elif 'ps3_indirect_call(ctx)' in s:
            if 'return' in s: close(gotos=g, fall=cond, kind='itail')
            else: close(callee='*', gotos=g)
        elif 'lv2_syscall(ctx)' in s: close(callee='*')
        elif 'ps3_hle_call(' in s: close(callee='*', fall=False, kind='ret')
        elif t: close(tail=t[1], gotos=g, fall=cond)
        elif g: close(gotos=g, fall=cond)
        elif re.search(r'\breturn;', s): close(fall=cond, kind='ret')
    close(kind='ret', fall=False)
    n = len(nodes)
    for i, x in enumerate(nodes):
        x[5] = [labels[y] for y in x[5] if y in labels] + ([i + 1] if x[6] and i + 1 < n else [])
    return nodes


def reachable(nodes):
    """The nodes that control can come to from the function's first statement. The lifter also translates what stands
    behind a function's last return (constants, padding) as if it were code."""
    seen = {0}; todo = [0]
    while todo:
        for j in nodes[todo.pop()][5]:
            if j not in seen: seen.add(j); todo.append(j)
    return seen


def endless(name, nodes):
    """Whether the function's first statement that does anything is a plain call of itself: as lifted it never comes
    back. Two exist in v1.02 (0056917C, 00BF9C84): calls of a function that was not linked in, behind a test that keeps
    the game from making them."""
    for x in nodes:
        if x[3] is not None: return x[3] == name
        if x[4] is not None or x[7] or len(x[5]) != 1: return False
    return False


def solve(nodes, liveR, liveM, check=None):
    """Bits live at entry: (really read, read by tests or mfcr). check (the names of the endless functions): also the
    volatile bits that are read after a call that comes back, in code that can be reached."""
    n = len(nodes); R = [0] * n; M = [0] * n; bad = 0; again = True
    reach = reachable(nodes) if check is not None else ()
    while again:
        again = False
        for i in range(n - 1, -1, -1):
            use, mfs, de, callee, tail, succ, _, _ = nodes[i]
            r = m = 0
            for j in succ: r |= R[j]; m |= M[j]
            if callee is not None:
                if check is not None and i in reach and callee not in check: bad |= r & ~NV
                r &= NV; m &= NV
                r |= liveR.get(callee, 0); m |= liveR.get(callee, 0)
            if tail is not None: r |= liveR.get(tail, 0); m |= liveM.get(tail, 0)
            r = use | (r & ~de); m = use | mfs | (m & ~de)
            if r != R[i] or m != M[i]: R[i] = r; M[i] = m; again = True
    return R[0], M[0], bad


def analyse(funcs):
    """Which flags each function reads before it sets them, through its calls and jumps. Returns (liveR, liveM, figures)."""
    liveR, liveM = {}, {}
    callers = collections.defaultdict(set)
    for n, nd in funcs.items():
        for x in nd:
            for c in (x[3], x[4]):
                if c and c != '*': callers[c].add(n)
    work = set(funcs); rounds = 0
    while work:
        rounds += 1; nxt = set()
        for n in work:
            r, m, _ = solve(funcs[n], liveR, liveM)
            r |= liveR.get(n, 0); m |= liveM.get(n, 0)
            if r != liveR.get(n, 0) or m != liveM.get(n, 0):
                liveR[n], liveM[n] = r, m; nxt |= callers[n]
        work = nxt
    liveR = {k: v for k, v in liveR.items() if v}; liveM = {k: v for k, v in liveM.items() if v}
    called = {x[3] for nd in funcs.values() for x in nd if x[3]}; tailed = {x[4] for nd in funcs.values() for x in nd if x[4]}
    never = {n for n, nd in funcs.items() if endless(n, nd)}
    bad = sorted(n for n, nd in funcs.items() if solve(nd, liveR, liveM, never)[2])
    info = collections.OrderedDict()
    info['cheap: functions analysed'] = len(funcs)
    info['cheap: functions that read flags at entry'] = len(liveR)
    info['cheap: of these, called normally (the caller writes the flags to memory first)'] = len(set(liveR) & called)
    info['cheap: of these, jumped to (they get the flags through memory)'] = len(set(liveR) & tailed)
    info['cheap: of these, neither called nor jumped to by name'] = len(set(liveR) - called - tailed)
    info['cheap: functions that read the whole register at entry (mfcr)'] = len(liveM)
    info['cheap: functions that call themselves first and never come back'] = len(never)
    # After a call the caller's copy of a volatile flag is the one from before the call: no rewrite can be right there.
    need(not bad, 'cheap: %d functions read a volatile flag after a call, which the flag rewrite cannot keep: %s'
         % (len(bad), ', '.join('func_' + n for n in bad[:12])))
    return liveR, liveM, info


# --- cheap: register saves ---------------------------------------------------------------------------------------------
R_STK = re.compile(r'vm_write64\((ctx->gpr\[1\] \+ -?(?:0x[0-9A-Fa-f]+|\d+)), ')
SAVE_RANGE = range(0x01406484, 0x01406684, 4)      # the compiler's save and restore helpers in the v1.02 program
SAVE_LINE = re.compile(r'(vm_write64\(ctx->gpr\[(1|12)\] \+ -?0x[0-9A-F]+, ctx->gpr\[\d+\]\);|'
                       r'ctx->gpr\[\d+\] = vm_read64\(ctx->gpr\[(1|12)\] \+ -?0x[0-9A-F]+\);|ctx->lr = ctx->gpr\[0\];|'
                       r'\{ uint64_t tmp; memcpy\(&tmp, &ctx->fpr\[\d+\], 8\); vm_write64\(ctx->gpr\[(1|12)\] \+ -?0x[0-9A-F]+, tmp\); \}|'
                       r'\{ uint64_t tmp = vm_read64\(ctx->gpr\[(1|12)\] \+ -?0x[0-9A-F]+\); memcpy\(&ctx->fpr\[\d+\], &tmp, 8\); \})$')


def save_bodies(segments):
    """The save/restore helpers (straight lines up to the first return), by address, as the lifter wrote them."""
    out = {}
    for name, ls in segments:
        if name is None or int(name, 16) not in SAVE_RANGE: continue
        b = []
        for l in ls[1:-1]:
            s = l.strip()
            if s in ('PPU_MM_SNAP', '/* nop */;', ''): continue
            if s == 'return;': break
            b.append(s)
        else: b = None
        if b and len(b) <= 24 and all(SAVE_LINE.match(x) for x in b):
            out[name] = b
    return out


# --- cheap: vectors ----------------------------------------------------------------------------------------------------
V = r'&ctx->vr\[(\d+)\]'
VEC = [
 (re.compile(r'\bvm_raw_ld16\('), 'VLD16('), (re.compile(r'\bvm_raw_st16\('), 'VST16('),
 (re.compile(r'\{ uint32_t\* d = \(uint32_t\*\)%s; uint32_t val = \(\(uint32_t\*\)%s\)\[(\d)\]; d\[0\] = d\[1\] = d\[2\] = d\[3\] = val; \}' % (V, V)), r'VSPLTW(\1, \2, \3);'),
 (re.compile(r'\{ uint32_t v\[4\]; for\(int i=0;i<4;i\+\+\) v\[i\]=\(uint32_t\)\(int32_t\)(-?\d+); ppu_vstu4\(%s,v\); \}' % V), r'VSPLTISW(\2, \1);'),
 (re.compile(r'\{ uint64_t\* d=\(uint64_t\*\)%s; uint64_t\* a=\(uint64_t\*\)%s; uint64_t\* b=\(uint64_t\*\)%s; uint64_t\* c=\(uint64_t\*\)%s; d\[0\]=\(a\[0\]&~c\[0\]\)\|\(b\[0\]&c\[0\]\); d\[1\]=\(a\[1\]&~c\[1\]\)\|\(b\[1\]&c\[1\]\); \}' % (V, V, V, V)), r'VSEL(\1, \2, \3, \4);'),
 (re.compile(r'\{ uint8_t tmp\[32\]; memcpy\(tmp, %s, 16\); memcpy\(tmp\+16, %s, 16\); memcpy\(%s, tmp \+ (\d+), 16\); \}' % (V, V, V)), r'VSLDOI(\3, \1, \2, \4);'),
 (re.compile(r'\{ uint32_t\* d=\(uint32_t\*\)%s; uint32_t\* a=\(uint32_t\*\)%s; uint32_t\* b=\(uint32_t\*\)%s; uint32_t t\[4\]; t\[0\]=a\[0\]; t\[1\]=b\[0\]; t\[2\]=a\[1\]; t\[3\]=b\[1\]; memcpy\(d, t, 16\); \}' % (V, V, V)), r'VBIN(\1, \2, \3, _mm_unpacklo_epi32(a, b));'),
 (re.compile(r'\{ uint32_t\* d=\(uint32_t\*\)%s; uint32_t\* a=\(uint32_t\*\)%s; uint32_t\* b=\(uint32_t\*\)%s; uint32_t t\[4\]; t\[0\]=a\[2\]; t\[1\]=b\[2\]; t\[2\]=a\[3\]; t\[3\]=b\[3\]; memcpy\(d, t, 16\); \}' % (V, V, V)), r'VBIN(\1, \2, \3, _mm_unpackhi_epi32(a, b));'),
 (re.compile(r'\{ uint64_t\* d=\(uint64_t\*\)%s; uint64_t\* a=\(uint64_t\*\)%s; uint64_t\* b=\(uint64_t\*\)%s; for\(int i=0;i<2;i\+\+\) d\[i\]=a\[i\]&b\[i\]; \}' % (V, V, V)), r'VBIN(\1, \2, \3, _mm_and_si128(a, b));'),
 (re.compile(r'\{ uint64_t\* d=\(uint64_t\*\)%s; uint64_t\* a=\(uint64_t\*\)%s; uint64_t\* b=\(uint64_t\*\)%s; d\[0\]=a\[0\]&~b\[0\]; d\[1\]=a\[1\]&~b\[1\]; \}' % (V, V, V)), r'VBIN(\1, \2, \3, _mm_andnot_si128(b, a));'),
 (re.compile(r'\{ uint64_t\* d = \(uint64_t\*\)%s; uint64_t\* a = \(uint64_t\*\)%s; uint64_t\* b = \(uint64_t\*\)%s; d\[0\] = a\[0\] \^ b\[0\]; d\[1\] = a\[1\] \^ b\[1\]; \}' % (V, V, V)), r'VBIN(\1, \2, \3, _mm_xor_si128(a, b));'),
 (re.compile(r'\{ uint64_t\* d = \(uint64_t\*\)%s; uint64_t\* a = \(uint64_t\*\)%s; uint64_t\* b = \(uint64_t\*\)%s; d\[0\] = a\[0\] \| b\[0\]; d\[1\] = a\[1\] \| b\[1\]; \}' % (V, V, V)), r'VBIN(\1, \2, \3, _mm_or_si128(a, b));'),
 (re.compile(r'\{ uint64_t\* d=\(uint64_t\*\)%s; uint64_t\* a=\(uint64_t\*\)%s; uint64_t\* b=\(uint64_t\*\)%s; d\[0\]=~\(a\[0\]\|b\[0\]\); d\[1\]=~\(a\[1\]\|b\[1\]\); \}' % (V, V, V)), r'VBIN(\1, \2, \3, _mm_xor_si128(_mm_or_si128(a, b), _mm_set1_epi32(-1)));'),
]
VEC_NAMES = ('16-byte load', '16-byte store', 'vspltw', 'vspltisw', 'vsel', 'vsldoi', 'vmrghw', 'vmrglw', 'vand', 'vandc', 'vxor', 'vor', 'vnor')
R_ARI = re.compile(r'\{ const uint8_t\* a=\(const uint8_t\*\)%s; const uint8_t\* b=\(const uint8_t\*\)%s; uint8_t d\[16\]; for\(int i=0;i<(\d+);i\+\+\)\{ uint(8|16|32)_t x=0,y=0; for\(int k=0;k<(\d);k\+\+\)\{ x=\(uint\4_t\)\(\(x<<8\)\|a\[i\*\5\+k\]\); y=\(uint\4_t\)\(\(y<<8\)\|b\[i\*\5\+k\]\); \} uint\4_t r=\(uint\4_t\)\(x([+-])y\); for\(int k=0;k<\5;k\+\+\) d\[i\*\5\+k\]=\(uint8_t\)\(r>>\(8\*\(\5-1-k\)\)\); \} memcpy\(%s, d, 16\); \}' % (V, V, V))
# VSCR. The lifter hands the float helpers ctx->vscr; cheap hands them a constant, so that the compiler can drop the
# tests. The constant is VSCR[NJ] set, 0x10000 (non-Java mode: a denormal float counts as zero): a PS3 thread starts
# with it (RPCS3, Emu/Cell/PPUThread.h: "bool nj = true", jm_mask 0x7f800000) and the lifted code never writes VSCR
# (rewrite() stops if a line uses ctx->vscr in another way). The first version passed 0: EA's "divide by a length,
# mask where the length is 0" then gave infinity and NaN for a length like 1e-40. NJ_OPS are the helpers that take the
# value in v1.02; another one stops the script, so that a new float helper is looked at before it gets the constant.
R_VSCR = re.compile(r'(\b((?:vmx|ppu)_v\w+)\([^;]*), ctx->vscr\)')
VSCR_NJ = '0x10000u'
NJ_OPS = ('vmx_vaddfp', 'vmx_vsubfp', 'vmx_vmaddfp', 'vmx_vnmsubfp', 'vmx_vrefp', 'vmx_vrsqrtefp', 'ppu_vrefp4', 'ppu_vrsqrtefp4',
          'vmx_vmaxfp', 'vmx_vminfp', 'vmx_vrfin', 'vmx_vrfiz', 'vmx_vrfip', 'vmx_vrfim')


def vectors(l, cnt, nj=True):
    for i, (rx, to) in enumerate(VEC):
        l, n = rx.subn(to, l)
        if n: cnt['cheap: vector, ' + VEC_NAMES[i]] += n; break
    def ari(m):
        need(int(m[3]) * int(m[5]) == 16 and int(m[4]) == 8 * int(m[5]), 'cheap: a vector add or subtract of an unknown shape: ' + m[0][:200])
        cnt['cheap: vector, add and subtract'] += 1
        return 'VARI%s(%s, %s, %s, %s);' % (m[4], m[7], m[1], m[2], {'+': 'add', '-': 'sub'}[m[6]])
    l = R_ARI.sub(ari, l)
    def vscr(m):
        need(m[2] in NJ_OPS, 'cheap: %s takes VSCR and is not known to the rewrite (NJ_OPS): %s' % (m[2], m[0][:200]))
        cnt['cheap: vector, VSCR read as %s' % ('non-Java, NJ set' if nj else '0')] += 1
        return '%s, %s)' % (m[1], VSCR_NJ if nj else '0u')
    return R_VSCR.sub(vscr, l)


# --- cheap: one function ------------------------------------------------------------------------------------------------
ENDS = re.compile(r'(return;( \})?|TAILCALL func_\w+\(ctx\); \}|goto \w+;)(\s*/\*.*\*/)?;?$')


def rewrite(name, lines, liveR, liveM, save, cnt, push=True, nj=True):
    nl = '\r\n' if lines[0].endswith('\r\n') else '\n'
    body = []; used = wr = 0; rdx = False
    for l in lines[1:-1]:
        t = l.rstrip('\r\n')
        if 'ctx->cr' in t or 'ctx->xer' in t:
            t, r, m, w = flags(t); used |= r | w; wr |= w; rdx |= '_xer' in t or '_so' in t or 'CMPI' in t or 'CMPR' in t
        body.append(t)
    snap = next((i for i, t in enumerate(body) if t.strip() == 'PPU_MM_SNAP'), None)
    need(snap is not None, 'cheap: func_%s has no PPU_MM_SNAP line' % name)
    fields = [f for f in range(8) if used & fld(f)]
    def wb(mask):
        """Statements that put the written bits of the mask's fields into memory."""
        fs = [f for f in fields if wr & fld(f) & mask]
        s = ''
        if fs:
            s = 'ctx->cr = (ctx->cr & ~0x%08Xu) | %s; ' % (sum(0xF0000000 >> 4 * f for f in fs), ' | '.join('CRF(%d)' % f for f in fs))
        if mask & CA and wr & CA: s += 'ctx->xer = _xer; '
        return s
    ret = wb(NV)
    allw = wb(0xFFFFFFFF | CA)
    out = []
    for i, t in enumerate(body):
        if i < snap:
            # Before the function's own first line stands only what a hotfix put there (the early return of the faces
            # hotfix). The flag variables do not exist yet, and nothing has changed a flag: leave it as it is.
            need(not re.search(r'_xer|_so\b|\bc\d[lges]\b|CMP[IFR]\(|@MFCR@|g_trampoline_fn|DRAIN_TRAMPOLINE|ps3_indirect_call|\bfunc_[0-9A-F]{8}\(', t),
                 'cheap: func_%s: a statement before PPU_MM_SNAP that the rewrite does not know: %s' % (name, t.strip()[:200]))
            out.append(t); continue
        if '@MFCR@' in t:
            if fields:
                t = t.replace('@MFCR@', '(ctx->cr & ~0x%08Xu) | %s' % (sum(0xF0000000 >> 4 * f for f in fields), ' | '.join('CRF(%d)' % f for f in fields)))
            else: t = t.replace('@MFCR@', 'ctx->cr')
        s = t.strip()
        m = TAIL.search(t)
        if m:
            x = m[1]
            if x in save:
                t = t[:m.start()] + '{ ' + ' '.join(save[x]) + ' ' + ret + 'return; }' + t[m.end():]; cnt['cheap: save helper pasted (jump)'] += 1
            else:
                t = t[:m.start()] + '{ ' + wb(liveM.get(x, 0) | NV) + 'TAILCALL func_%s(ctx); }' % x + t[m.end():]; cnt['cheap: tail call'] += 1
        elif CALL.search(t):
            x = CALL.search(t)[1]
            m = PLAIN_CALL.match(s)
            # After the call may stand what a hotfix added (ncaa_timer_left). It runs after the call as before; it must
            # not read a flag, because the analysis counts a statement's flags as read before its call.
            need(m and (m[2] == '' or (HOTFIX_MARK in m[2] and not re.search(r'_xer|_so\b|\bc\d[lges]\b|\bfunc_[0-9A-F]{8}\(|goto |return', m[2]))),
                 'cheap: func_%s: a call that is not written as expected: %s' % (name, s[:300]))
            lead = t[:len(t) - len(t.lstrip())]
            if x in save:
                t = lead + m[1] + ' '.join(save[x]) + m[2]; cnt['cheap: save helper pasted (call)'] += 1
            else:
                y = wb(liveR[x]) if liveR.get(x) else ''; cnt['cheap: call that writes flags to memory first'] += bool(y)
                t = lead + m[1] + y + 'func_%s(ctx);' % x + m[2]; cnt['cheap: call'] += 1
        elif 'ps3_indirect_call(ctx)' in t:
            need(t.count('ps3_indirect_call(ctx);') == 1, 'cheap: func_%s: an indirect call that is not written as expected: %s' % (name, s[:300]))
            if 'return' in t and allw: t = t.replace('ps3_indirect_call(ctx);', allw + 'ps3_indirect_call(ctx);')
            t = t.replace(' DRAIN_TRAMPOLINE(ctx);', '').replace('ps3_indirect_call(ctx);', 'ICALL(ctx);').replace('if (1) { ICALL(ctx); }', 'ICALL(ctx);')
            cnt['cheap: indirect call'] += 1
        elif ret and re.search(r'\breturn;', t):
            t = re.sub(r'\breturn;', '{ %sreturn; }' % ret, t, count=1); cnt['cheap: return that writes flags to memory'] += 1
        need('DRAIN_TRAMPOLINE' not in t and 'g_trampoline_fn' not in t, 'cheap: func_%s: a jump or call that is not known: %s' % (name, s[:300]))
        if 'ctx->vr[' in t: t = vectors(t, cnt, nj)
        need(t.count('ctx->vscr') == t.count('&ctx->vscr)'), 'cheap: func_%s: VSCR is used other than as the place of the saturation bit: %s' % (name, s[:300]))
        if push:
            t, n = R_STK.subn(r'vm_push64(\1, ', t); cnt['cheap: stack store without the bitmap test'] += n
        out.append(t)
    last = out[-1].strip() if out else ''
    conditional = last.startswith('if (') and not re.match(r'if \((/\*.*?\*/ )?1\)', last)
    if ret and (conditional or not ENDS.search(last)): out.append('        ' + ret)
    decl = ''
    if fields: decl += ' ' + ' '.join('CRDECL(%d)' % f for f in fields)
    if rdx: decl += ' XERDECL'
    out[snap] += decl
    cnt['cheap: flag fields declared'] += len(fields)
    return [lines[0]] + [t + nl for t in out] + [lines[-1]]


def preamble(t, has_fast):
    """The helper block at the top of every generated file."""
    def once(a, b):
        nonlocal t
        need(t.count(a) == 1, 'cheap: the helper block at the top of a file has changed: %d times %r' % (t.count(a), a[:120])); t = t.replace(a, b)
    nl = newline(t)
    t = t.replace('\r\n', '\n')
    once('    if (a != a) return ppu_fp_quiet(a);\n    if (b != b) return ppu_fp_quiet(b);\n    if (r != r) return ppu_fp_default_qnan();\n    return r;\n',
         '    if (__builtin_expect(r == r, 1)) return r;   /* ppu_rewrite.py, cheap: an operand that is a NaN makes the result one */\n    return ppu_fp_bin_nan(a, b);\n')
    once('#ifndef PPU_FAST_FP\nstatic inline double ppu_fp_bin(',
         'static __attribute__((noinline, cold, const)) double ppu_fp_bin_nan(double a, double b)\n{\n    if (a != a) return ppu_fp_quiet(a);\n    if (b != b) return ppu_fp_quiet(b);\n    return ppu_fp_default_qnan();\n}\n'
         'static __attribute__((noinline, cold, const)) double ppu_fmadd_nan(double a, double c, double b)\n{\n    if (a != a) return ppu_fp_quiet(a);\n    if (b != b) return ppu_fp_quiet(b);\n    if (c != c) return ppu_fp_quiet(c);\n    return ppu_fp_default_qnan();\n}\n'
         '#ifndef PPU_FAST_FP\nstatic inline double ppu_fp_bin(')
    once('    if (a != a) return ppu_fp_quiet(a);\n    if (b != b) return ppu_fp_quiet(b);\n    if (c != c) return ppu_fp_quiet(c);\n    double r = fma(a, c, neg_b ? -b : b);\n    if (r != r) return ppu_fp_default_qnan();\n',
         '    double r = fma(a, c, neg_b ? -b : b);\n    if (__builtin_expect(r != r, 0)) return ppu_fmadd_nan(a, c, b);\n')
    once('    if (b != b) {\n        double q = ppu_fp_quiet(b);', '    if (__builtin_expect(b != b, 0)) {\n        double q = ppu_fp_quiet(b);')
    inc = INC_FAST if has_fast else INC_VMX
    once(inc + '\n', inc + '\n#include "cheap_vmx.h"\n')
    once('#define PPU_MM_SNAP const ppu_mm _mm = ppu_mm_take(); (void)_mm;\n', '#define PPU_MM_SNAP const ppu_mm _mm = ppu_mm_take(); (void)_mm;\n#include "cheap_ops.h"\n')
    return t.replace('\n', nl)


KEEP = re.compile(r'^void func_(%s)\(' % '|'.join(NATIVE_REPLACED), re.M)


def keep(text, cnt):
    """The functions the program replaces with host code stay whole (see NATIVE_REPLACED). The last change to a file."""
    text, n = KEEP.subn(lambda m: '__attribute__((noinline)) ' + m[0], text); cnt['functions kept out of line for the program'] += n
    return text


def replaced_in_toolkit():
    """The guest addresses that ppu_loader.cpp hands to ncaa_native_replace, or None where its source is not at hand."""
    try:
        with open(LOADER, encoding='utf-8', errors='replace') as f: return sorted(x.upper() for x in re.findall(r'ncaa_native_replace\(0x([0-9A-Fa-f]{8})u', f.read()))
    except OSError:
        return None


def cheap(text, liveR, liveM, save, cnt, push=True, nj=True):
    out = []; first = True
    for name, ls in split(text):
        if name is None:
            t = ''.join(ls)
            if first and 'PPU_MM_SNAP' in t: t = preamble(t, INC_FAST in t)
            first = False; out.append(t)
        else:
            out += rewrite(name, ls, liveR, liveM, save, cnt, push, nj)
            cnt['cheap: functions'] += 1
    return keep(''.join(out), cnt)


# --- the generated header -----------------------------------------------------------------------------------------------
MM_FROM = 'typedef struct ppu_mm {'
MM_TO = '/* Outside a lifted function: a fresh copy per access. */'


def header(h, todo):
    """ppu_recomp.h for the steps in todo."""
    need(MARK not in h and 'PPU_CTX_SYNC' not in h and 'cheap_mm.h' not in h,
         'this tree is already rewritten: give ppu_rewrite.py the lift (after ppu_hotfix.py), not one of its own results')
    need('ppu_vec_st_watch' in h and 'reserve_ver' in h and 'resv_pad0' in h and h.count(RESV_VER) == 1,
         'tools/ppu_hotfix.py has not run on this tree: run it first (the rewrites read the text it leaves)')
    nl = newline(h); h = h.replace('\r\n', '\n')
    def once(a, b):
        nonlocal h
        need(h.count(a) == 1, 'ppu_recomp.h has changed: %d times %r' % (h.count(a), a)); h = h.replace(a, b)
    once('#pragma once\n', '#pragma once\n' + MARK + ', '.join(todo) + ' */\n')
    if 'restrict' in todo: once(RESV_VER + '\n', RESV_VER + '\n' + SYNC + '\n')
    if 'cheap' in todo:
        need(h.count(MM_FROM) == 1 and h.count(MM_TO) == 1 and h.index(MM_FROM) < h.index(MM_TO), 'ppu_recomp.h has changed: ppu_mm and its accessors are not where they were')
        h = h[:h.index(MM_FROM)] + ''.join('#define CHEAP_NO_%s 1\n' % p.upper() for p in PARTS if 'no-' + p in todo) + '#include "cheap_mm.h"\n' + h[h.index(MM_TO):]
        if 'simd' in todo: once('#include "cheap_mm.h"\n', '#include "ppu_simd.h"\n#include "cheap_mm.h"\n')
    elif 'simd' in todo: once(MM_FROM, '#include "ppu_simd.h"\n' + MM_FROM)
    return h.replace('\n', nl)


# --- running it ---------------------------------------------------------------------------------------------------------
def below_normal(*_):
    if os.name == 'nt': ctypes.windll.kernel32.SetPriorityClass(ctypes.windll.kernel32.GetCurrentProcess(), 0x4000)


def first_pass(job):
    """restrict, simd and vmx of one file, written to the output; for cheap, the control flow of its functions."""
    src, dst, todo = job
    try:
        s = read(src); cnt = collections.Counter(); funcs = saves = None
        cnt['hotfix marks'] = s.count(HOTFIX_MARK); cnt['faces'] = s.count('ncaa14-hotfix-faces: ')
        need(MARK not in s and '__restrict ctx) {' not in s and 'TAILCALL' not in s and '__attribute__((noinline)) void func_' not in s, 'already rewritten')
        if 'restrict' in todo: s = restrict(s, cnt)
        if 'simd' in todo: s = simd(s, cnt)
        if 'vmx' in todo: s = vmx(s, cnt)
        if 'cheap' in todo:
            seg = split(s); funcs = [(n, parse(ls)) for n, ls in seg if n]; saves = save_bodies(seg)
        else: s = keep(s, cnt)
        write(dst, s)
        return cnt, funcs, saves
    except Stop as e: raise Stop('%s: %s' % (os.path.basename(src), e)) from None


_G = {}


def second_init(liveR, liveM, save, push, nj):
    below_normal(); _G['r'], _G['m'], _G['s'], _G['push'], _G['nj'] = liveR, liveM, save, push, nj


def second_pass(path):
    """cheap, in place in the output."""
    try:
        cnt = collections.Counter()
        write(path, cheap(read(path), _G['r'], _G['m'], _G['s'], cnt, _G['push'], _G['nj']))
        return cnt
    except Stop as e: raise Stop('%s: %s' % (os.path.basename(path), e)) from None


def each(fn, jobs, items, init=None, initargs=(), progress=None):
    """fn over items, in this process or in `jobs` workers; results as they come."""
    done = 0
    if jobs <= 1:
        if init: init(*initargs)
        for x in items:
            yield fn(x); done += 1
            if progress: progress(done)
        return
    with mp.Pool(jobs, init or below_normal, initargs) as pool:
        for r in pool.imap_unordered(fn, items):
            yield r; done += 1
            if progress: progress(done)


def key(src, todo):
    """What the result depends on: this script, its headers, the steps, and the lift (names, sizes, times)."""
    h = hashlib.sha256()
    for p in [os.path.abspath(__file__)] + [os.path.join(HEADERS, f) for fs in STEP_HEADERS.values() for f in fs]:
        with open(p, 'rb') as f: h.update(f.read().replace(b'\r\n', b'\n') + b'\0')
    h.update(repr(todo).encode())
    for f in sorted(os.listdir(src)):
        if f.endswith(('.cpp', '.h')):
            st = os.stat(os.path.join(src, f)); h.update(('%s %d %d\0' % (f, st.st_size, st.st_mtime_ns)).encode())
    return h.hexdigest()[:24]


def stamp(out):
    """What a finished output folder was made with, or None."""
    try:
        with open(os.path.join(out, STAMP), encoding='utf-8') as f: return json.load(f)
    except (OSError, ValueError):
        return None


def run(src, out, todo, jobs=0, check=False, say=print, progress=False):
    """Rewrite src into out (a new folder; an older one is replaced when all steps have passed). Returns the counts."""
    src, out = os.path.abspath(src), os.path.abspath(out)
    need(todo, 'no step to run')
    need(os.path.normcase(src) != os.path.normcase(out), 'the output folder must not be the lift: the lift is never changed')
    need(os.path.isfile(os.path.join(src, 'ppu_recomp.h')), 'no lifted code in ' + src)
    files = sorted(glob.glob(os.path.join(src, 'ppu_recomp_*.cpp')))
    need(len(files) >= 2, 'no lifted code in ' + src)
    hdr = header(read(os.path.join(src, 'ppu_recomp.h')), todo)
    there = replaced_in_toolkit()
    need(there is None or there == sorted(NATIVE_REPLACED), 'the program replaces func_%s with host code (ncaa_native_replace in ppu_loader.cpp), '
         'but NATIVE_REPLACED in tools/ppu_rewrite.py names %s: make them the same' % (', func_'.join(there or ()), ', '.join(sorted(NATIVE_REPLACED))))
    for step in todo:
        for f in STEP_HEADERS.get(step, ()):
            need(os.path.isfile(os.path.join(HEADERS, f)), 'missing: ' + os.path.join(HEADERS, f))
    jobs = jobs or default_jobs()
    part = out + '.part'
    if os.path.isdir(part): shutil.rmtree(part)        # left by a stopped run
    os.makedirs(part)
    t0 = time.time(); total = collections.Counter(); funcs = {}; save = {}
    weight = 2 if 'cheap' in todo else 1
    tick = (lambda base: lambda n: print('@progress %d -1' % (1000 * (base + n) // (weight * len(files))), flush=True)) if progress else (lambda base: None)
    say('rewriting %d files (%s), %d at a time' % (len(files), ', '.join(todo), jobs))
    try:
        for cnt, fs, sv in each(first_pass, jobs, [(p, os.path.join(part, os.path.basename(p)), todo) for p in files], progress=tick(0)):
            total += cnt
            if fs is not None: funcs.update(fs); save.update(sv)
        need(total['hotfix marks'] > 0 and total['faces'] == 1,
             'tools/ppu_hotfix.py has not run on this tree, or not all of it (%d marks, the faces hotfix %d times): run it first' % (total['hotfix marks'], total['faces']))
        del total['hotfix marks'], total['faces']
        info = collections.OrderedDict()
        if 'cheap' in todo:
            need(save, 'cheap: none of the register save helpers at 0x%08X was found: is this another program?' % SAVE_RANGE[0])
            total['cheap: save helpers found'] = len(save)
            liveR, liveM, info = analyse(funcs)
            funcs = None
            push = 'no-push' not in todo
            if push: save = {k: [x.replace('vm_write64(', 'vm_push64(') for x in v] for k, v in save.items()}
            for cnt in each(second_pass, jobs, [os.path.join(part, os.path.basename(p)) for p in files], second_init,
                            (liveR, liveM, save, push, 'no-nj' not in todo), progress=tick(len(files))): total += cnt
            need(total['cheap: functions'] == info['cheap: functions analysed'], 'cheap: %d functions analysed, %d rewritten' % (info['cheap: functions analysed'], total['cheap: functions']))
        need(total['functions kept out of line for the program'] == len(NATIVE_REPLACED),
             '%d of the %d functions the program replaces were found' % (total['functions kept out of line for the program'], len(NATIVE_REPLACED)))
        counts = collections.OrderedDict(sorted(total.items())); counts.update(info)
        if check:
            shutil.rmtree(part); return counts
        write(os.path.join(part, 'ppu_recomp.h'), hdr)
        for step in todo:
            for f in STEP_HEADERS.get(step, ()): shutil.copyfile(os.path.join(HEADERS, f), os.path.join(part, f))
        n = len([f for f in os.listdir(part) if f.endswith('.cpp')])
        need(n == len([f for f in os.listdir(src) if f.endswith('.cpp')]), '%d source files in, %d out' % (len(files), n))
        with open(os.path.join(part, STAMP), 'w', encoding='utf-8') as f:
            json.dump({'key': key(src, todo), 'steps': list(todo), 'counts': counts, 'seconds': round(time.time() - t0)}, f, indent=1)
        if os.path.isdir(out): shutil.rmtree(out)
        os.rename(part, out)
        return counts
    except BaseException:
        shutil.rmtree(part, ignore_errors=True)
        raise


def ensure(src, out, todo, jobs=0, say=print):
    """The rewritten tree for these steps: made now unless it is there already. For tools/build_game_dll.py."""
    have = stamp(out)
    if have and have.get('key') == key(src, todo): return out
    try:
        counts = run(src, out, todo, jobs, say=say)
    except Stop as e:
        raise SystemExit('The rewrite of the generated code stopped: %s\nNothing was changed. NCAA_REWRITE=0 builds the library without it; '
                         'NCAA_REWRITE_SKIP=<step> leaves one step out.' % e) from None
    for k, v in counts.items(): say('%9d %s' % (v, k))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('src', help='the lifted PPU code (ppu_v102), after ppu_hotfix.py')
    ap.add_argument('out', help='folder for the rewritten code; replaced when all steps have passed')
    ap.add_argument('--jobs', type=int, default=int(os.environ.get('NCAA_JOBS') or 0))
    ap.add_argument('--check', action='store_true', help='every step and every count, but the output folder is not made')
    ap.add_argument('--progress', action='store_true', help='print @progress lines for the setup program')
    a = ap.parse_args()
    todo = steps()
    if not todo: return print('NCAA_REWRITE=0: nothing to do')
    have = stamp(a.out)
    if not a.check and have and have.get('key') == key(a.src, todo): return print('already rewritten: ' + a.out)
    t = time.time()
    try:
        counts = run(a.src, a.out, todo, a.jobs, a.check, progress=a.progress)
    except Stop as e:
        raise SystemExit('stopped: %s\nNothing was changed.' % e) from None
    for k, v in counts.items(): print('%9d %s' % (v, k))
    print('%s in %.0f s' % ('checked' if a.check else a.out, time.time() - t), flush=True)


if __name__ == '__main__':
    main()
