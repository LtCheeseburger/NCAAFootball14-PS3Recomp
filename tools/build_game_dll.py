"""Compile the lifted code into game.dll with clang and lld alone.

The program ncaa14.exe holds only code written for this project. game.dll holds
the recompiled game and is made on each player's computer from their own copy
(docs/setup-program.md). Neither Visual Studio nor the Windows SDK is needed.

  python -I tools/build_game_dll.py --host-lib <ncaa14.lib> [--out <folder>]

A stopped build continues where it was: a file is compiled again only when it
or its command changed. Lines that start with "@" are for the setup program:
  @progress <0-1000> <seconds left, or -1>

Everything is compiled for AVX2 and FMA when this computer's processor has them:
SPU arithmetic then runs about three times as fast, and the game's own fused
multiply-adds are one instruction in place of a library call, with the same results
to the last bit. Set NCAA_CPU=sse41 for a library that runs on every processor.

The generated PPU code is first rewritten into a second folder, <gen>/ppu_v102.rw (or --rewritten), and
that one is compiled (tools/ppu_rewrite.py, docs/game-code-rewrites.md); the lift itself
is never changed. NCAA_REWRITE=0 compiles the lift as before, NCAA_REWRITE_SKIP=<steps>
leaves steps out. The object files of both kinds can stay in one work folder.

For trials only, and not part of what a release is tested with:
  NCAA_DLL_OPT=-O3                     in place of -O2
  NCAA_DLL_EXTRA=-march=x86-64-v3      more compiler flags; refused when the library is for SSE4.1
"""
import argparse, ctypes, hashlib, os, subprocess, sys, threading, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ppu_rewrite

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TK = os.path.join(ROOT, 'external', 'ps3recomp')
DLL = os.path.join(ROOT, 'game', 'dll')

COMMON = ['--target=x86_64-pc-windows-msvc', '-nostdlibinc', '-isystem', os.path.join(DLL, 'include'),
          '-include', os.path.join(DLL, 'game_dll.h'), '-DNCAA_GAME_DLL', '-O2',
          # The same rules as the one-program build (game/CMakeLists.txt): signed
          # arithmetic wraps, and a multiply and an add are never fused.
          '-fno-strict-aliasing', '-fwrapv', '-ffp-contract=off', '-msse4.1', '-fno-math-errno',
          '-fno-stack-protector', '-w', '-Wno-error']
BELOW_NORMAL = 0x4000


def memory_gb():
    class M(ctypes.Structure):
        _fields_ = [('n', ctypes.c_ulong), ('load', ctypes.c_ulong)] + [(k, ctypes.c_ulonglong) for k in 'abcdefg']
    m = M(); m.n = ctypes.sizeof(M)
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
    return m.a / 2**30, m.b / 2**30       # installed, free now


def default_jobs(cores=None, memory=None):
    """One job per logical processor, but no more than the free memory carries.
    A job takes 0.6 to 0.9 GB. 1.5 GB stay free for everything else."""
    _, free = memory or memory_gb()
    return max(1, min(cores or os.cpu_count() or 4, int((free - 1.5) / 0.9)))


def find_llvm():
    for d in (os.environ.get('NCAA_LLVM'), os.path.join(ROOT, 'llvm', 'bin'), os.path.join(ROOT, 'llvm'),
              r'C:\Program Files\LLVM\bin'):
        if d and os.path.exists(os.path.join(d, 'clang.exe')) and os.path.exists(os.path.join(d, 'lld-link.exe')):
            return d
    raise SystemExit('clang.exe and lld-link.exe not found. Install LLVM, or set NCAA_LLVM to its bin folder.')


def has_avx2(clang):
    """Whether this computer can run AVX2 and FMA, as clang sees it."""
    if os.environ.get('NCAA_CPU', '').lower() == 'sse41': return False
    r = subprocess.run([clang, '--target=x86_64-pc-windows-msvc', '-march=native', '-E', '-dM', '-x', 'c', 'NUL' if os.name == 'nt' else '/dev/null'],
                       capture_output=True, text=True, errors='replace')
    return r.returncode == 0 and '#define __AVX2__ 1' in r.stdout and '#define __FMA__ 1' in r.stdout


def options(native, env=None):
    """(optimisation level, more flags) from NCAA_DLL_OPT and NCAA_DLL_EXTRA. -O2 and nothing by default."""
    env = os.environ if env is None else env
    opt = env.get('NCAA_DLL_OPT', '').strip() or '-O2'
    if opt not in ('-O1', '-O2', '-O3', '-Os'): raise SystemExit(f'NCAA_DLL_OPT={opt}: -O1, -O2, -O3 or -Os')
    extra = env.get('NCAA_DLL_EXTRA', '').split()
    wide = [f for f in extra if f.startswith(('-march=', '-mavx', '-mfma', '-mbmi', '-mlzcnt', '-mmovbe', '-mf16c'))]
    if wide and not native:
        raise SystemExit(f'NCAA_DLL_EXTRA asks for {" ".join(wide)}, but this library is for processors without AVX2 and FMA.')
    return opt, extra


NATIVE = ['-mavx2', '-mfma']
# SPU_FLOAT_NATIVE: runtime/spu/spu_helpers.h. The program sets the processor's
# rounding mode for this code (game_host.cpp); -frounding-math tells the compiler.
NATIVE_SPU = NATIVE + ['-DSPU_FLOAT_NATIVE', '-frounding-math']


def sources(gen_ppu, gen_spu, native=False, rewrite=()):
    """(source, extra flags) of every file of the library. rewrite: the steps of tools/ppu_rewrite.py that gen_ppu
    went through; the library's own file must know of them (game/dll/game_dll.c)."""
    inc = lambda *p: [x for d in p for x in ('-I', d)]
    rt = lambda *p: os.path.join(TK, 'runtime', *p)
    ppu = inc(gen_ppu, rt('ppu'), os.path.join(TK, 'include')) + ['-std=c++20'] + (NATIVE if native else [])
    spu = inc(rt('spu'), os.path.join(TK, 'include')) + ['-std=gnu17', '-DSPU_USE_DISPATCH_MT', '-DSPU_LS_NO_DIAG'] + (NATIVE_SPU if native else [])
    out = [(os.path.join(gen_ppu, f), ppu) for f in sorted(os.listdir(gen_ppu)) if f.endswith('.cpp')]
    if len(out) < 2:
        raise SystemExit(f'no lifted PPU files in {gen_ppu}: run tools/lift_all.py first')
    n = 0
    for d in sorted(os.listdir(gen_spu)):
        p = os.path.join(gen_spu, d)
        if d.endswith('.c'):
            out.append((p, spu))
        elif os.path.exists(os.path.join(p, 'spu_recomp.c')):
            out.append((os.path.join(p, 'spu_recomp.c'), spu)); n += 1
    if not n:
        raise SystemExit(f'no lifted SPU files in {gen_spu}: run tools/lift_all.py first')
    # Its two thread-locals only serve a diagnostic (PS3_SPU_PCWATCH).
    out.append((rt('spu', 'spu_dispatch_mt.c'), spu + ['-D_Thread_local=']))
    glue = (['-DNCAA_NATIVE=1'] if native else []) + (['-DNCAA_REWRITE_CHEAP=1'] if 'cheap' in rewrite else [])
    if rewrite: glue.append('-DNCAA_REWRITE_STEPS="%s"' % ' '.join(rewrite))
    out.append((os.path.join(DLL, 'game_dll.c'), ['-std=gnu17', '-fno-builtin'] + glue))
    return out


def newest_header(gen_ppu):
    """When a header last changed that PPU files (.cpp) read, and one that SPU files (.c) read."""
    def newest(*folders):
        return max(os.path.getmtime(os.path.join(d, f)) for d in folders for f in os.listdir(d) if f.endswith('.h'))
    both = newest(DLL, os.path.join(DLL, 'include'))
    return {'.cpp': max(both, newest(os.path.join(TK, 'runtime', 'ppu')), newest(gen_ppu)),
            '.c': max(both, newest(os.path.join(TK, 'runtime', 'spu')))}


class Build:
    def __init__(self, clang, objdir, jobs, headers, opt='-O2', extra=()):
        self.clang, self.objdir, self.jobs, self.headers = clang, objdir, jobs, headers
        self.common = [opt if f == '-O2' else f for f in COMMON] + list(extra)
        self.lock = threading.Lock(); self.failed = None; self.done = self.total = 0.0; self.t0 = time.time()

    def obj(self, src):
        try: path = os.path.relpath(src, ROOT)
        except ValueError: path = src               # on another drive
        tag = hashlib.sha1(path.lower().encode()).hexdigest()[:8]
        name = os.path.basename(src) if 'spu_recomp' not in src else os.path.basename(os.path.dirname(src))
        return os.path.join(self.objdir, f'{name}.{tag}.obj')

    def command(self, src, flags):
        return [self.clang] + self.common + flags + ['-c', src, '-o', self.obj(src)]

    def current(self, src, flags):
        o = self.obj(src)
        try:
            with open(o + '.cmd', encoding='utf-8') as f:
                if f.read() != ' '.join(self.command(src, flags)): return False
            return os.path.getmtime(o) >= max(os.path.getmtime(src), self.headers[os.path.splitext(src)[1]])
        except OSError:
            return False

    def report(self):
        gone = time.time() - self.t0
        left = gone * (self.total - self.done) / self.done if self.done > self.total * 0.02 else -1
        print(f'@progress {int(1000 * self.done / max(self.total, 1))} {int(left)}', flush=True)

    def worker(self, todo):
        while True:
            with self.lock:
                if self.failed or not todo: return
                src, flags, weight = todo.pop(0)
            cmd, o = self.command(src, flags), self.obj(src)
            tmp = o + '.part'
            r = subprocess.run(cmd[:-1] + [tmp], capture_output=True, text=True, errors='replace', creationflags=BELOW_NORMAL)
            with self.lock:
                if r.returncode:
                    self.failed = self.failed or (src, r.returncode, r.stderr[-3000:]); return
                os.replace(tmp, o)
                with open(o + '.cmd', 'w', encoding='utf-8') as f: f.write(' '.join(cmd))
                self.done += weight
                self.report()

    def run(self, files):
        os.makedirs(self.objdir, exist_ok=True)
        # Time follows size; an SPU line costs about four times a PPU line.
        # Longest first, so that no long file is left to run alone at the end.
        todo = [(s, f, os.path.getsize(s) * (4 if s.endswith('.c') else 1)) for s, f in files if not self.current(s, f)]
        todo.sort(key=lambda t: -t[2])
        self.total = float(sum(t[2] for t in todo))
        print(f'{len(todo)} of {len(files)} files to compile, {self.jobs} at a time', flush=True)
        threads = [threading.Thread(target=self.worker, args=(todo,)) for _ in range(min(self.jobs, max(1, len(todo))))]
        for t in threads: t.start()
        for t in threads: t.join()
        if self.failed:
            src, code, text = self.failed
            hint = '' if text.strip() else ' It ended without a message: most often too little memory. Try fewer jobs (--jobs).'
            raise SystemExit(f'{text}\nclang failed on {src} (code {code}).{hint}')
        return [self.obj(s) for s, _ in files]


def link(llvm, objs, host_lib, out):
    work = os.path.dirname(objs[0])
    ucrt = os.path.join(work, 'ucrt.lib')
    lld = os.path.join(llvm, 'lld-link.exe')
    # lld-link makes the import library for ucrtbase.dll from a list of names.
    subprocess.run([lld, '/lib', '/nologo', '/machine:x64', '/def:' + os.path.join(DLL, 'ucrt.def'), '/out:' + ucrt], check=True)
    rsp = os.path.join(work, 'link.rsp')
    with open(rsp, 'w', encoding='utf-8') as f:
        f.write('\n'.join('"%s"' % o for o in objs))
    r = subprocess.run([lld, '/nologo', '/dll', '/nodefaultlib', '/entry:game_dll_entry', '/subsystem:windows', '/machine:x64',
                        '/opt:ref', '/opt:noicf', '/debug:none', '/out:' + out + '.part', '/implib:' + os.path.join(work, 'game.lib'),
                        '@' + rsp, host_lib, ucrt], capture_output=True, text=True, errors='replace')
    if r.returncode:
        raise SystemExit(f'{r.stdout[-3000:]}{r.stderr[-3000:]}\nlinking game.dll failed (code {r.returncode})')
    os.replace(out + '.part', out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--gen', default=os.path.join(ROOT, 'build', 'gen'), help='folder with ppu_v102 and spu_all')
    ap.add_argument('--host-lib', default=os.path.join(ROOT, 'ncaa14.lib'), help='import library of ncaa14.exe')
    ap.add_argument('--out', default=ROOT, help='folder for game.dll')
    ap.add_argument('--work', help='folder for object files (default: <gen>/../dll)')
    ap.add_argument('--rewritten', help='folder for the rewritten PPU code (default: <gen>/ppu_v102.rw)')
    ap.add_argument('--jobs', type=int, default=int(os.environ.get('NCAA_JOBS') or 0))
    a = ap.parse_args()
    t = time.time()
    if not os.path.exists(a.host_lib): raise SystemExit(f'not found: {a.host_lib}')
    llvm = find_llvm()
    ppu, spu = os.path.join(a.gen, 'ppu_v102'), os.path.join(a.gen, 'spu_all')
    native = has_avx2(os.path.join(llvm, 'clang.exe'))
    opt, extra = options(native)
    print('Compiling for ' + ('AVX2 and FMA' if native else 'SSE4.1') + ('' if (opt, extra) == ('-O2', []) else ' with ' + ' '.join([opt] + extra)), flush=True)
    todo = ppu_rewrite.steps()
    if todo: ppu = ppu_rewrite.ensure(ppu, os.path.abspath(a.rewritten or os.path.join(a.gen, 'ppu_v102.rw')), todo, a.jobs)
    print('Generated PPU code: ' + ('rewritten (%s)' % ', '.join(todo) if todo else 'as lifted'), flush=True)
    files = sources(ppu, spu, native, todo)
    b = Build(os.path.join(llvm, 'clang.exe'), os.path.abspath(a.work or os.path.join(a.gen, '..', 'dll')),
              a.jobs or default_jobs(), newest_header(ppu), opt, extra)
    objs = b.run(files)
    print(f'compiled in {time.time() - t:.0f} s, linking', flush=True)
    out = os.path.join(a.out, 'game.dll')
    link(llvm, objs, os.path.abspath(a.host_lib), out)
    print(f'{out}: {os.path.getsize(out) / 1e6:.0f} MB, {time.time() - t:.0f} s in total', flush=True)


if __name__ == '__main__':
    main()
