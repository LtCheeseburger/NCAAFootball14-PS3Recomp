"""The release package's safety check, and the build script's bookkeeping. Needs no game files."""
import os, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import build_game_dll as b, make_release as m, setup_game as s


def refused(files, base):
    for i, (name, data) in enumerate(files):
        d = os.path.join(base, f'p{i}'); p = os.path.join(d, name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        open(os.path.join(d, 'ncaa14.exe'), 'wb').write(b'MZ')
        open(p, 'wb').write(data)
        try: m.check(d)
        except SystemExit as e: assert name.replace('/', os.sep).split(os.sep)[-1] in str(e), e
        else: raise AssertionError(f'{name} was let through')


def main():
    home = os.path.expanduser('~')
    with tempfile.TemporaryDirectory() as t:
        refused([('game.dll', b'MZ'), ('inputs/EBOOT.ELF', b'\x7fELF'), ('x/data.txt', b'SCE\0abc'), ('a.pdb', b'x'),
                 ('gen/a.cpp', b'void func_00010200(ppu_context* ctx) {\n'), ('gen/b.c', b'void Job_spu_func_000000B0(spu_context* ctx) {\n'),
                 ('log.txt', b'from ' + home.encode() + b'\\x'), ('wide.dat', home.encode('utf-16le')),
                 ('root.txt', m.ROOT.replace('\\', '/').encode()), ('ncaa14.exe', b'\0' * 21_000_000)], t)
        good = os.path.join(t, 'good', 'game', 'dll'); os.makedirs(good)
        open(os.path.join(t, 'good', 'ncaa14.exe'), 'wb').write(b'MZ')
        open(os.path.join(good, 'game_dll.h'), 'w').write('void func(void);')
        m.check(os.path.join(t, 'good'))
        open(os.path.join(good, 'note.txt'), 'w').write('from X:/Work/Out/launcher-build')
        try: m.check(os.path.join(t, 'good'), ['X:\\work\\out'])
        except SystemExit as e: assert 'note.txt' in str(e)
        else: raise AssertionError('a build folder was let through')

        # A file is compiled again when it, a header or its command changed, and not otherwise.
        src = os.path.join(t, 'a.c'); open(src, 'w').write('int x;')
        w = b.Build('clang', os.path.join(t, 'obj'), 1, {'.c': 0, '.cpp': 0}); os.makedirs(w.objdir)
        assert not w.current(src, [])
        open(w.obj(src), 'w').write('o'); open(w.obj(src) + '.cmd', 'w').write(' '.join(w.command(src, [])))
        assert w.current(src, []) and not w.current(src, ['-O1'])
        w.headers['.cpp'] = os.path.getmtime(w.obj(src)) + 5
        assert w.current(src, [])                       # a header that only PPU files read
        w.headers['.c'] = w.headers['.cpp']
        assert not w.current(src, [])
    clang = os.path.join(b.find_llvm(), 'clang.exe')
    os.environ['NCAA_CPU'] = 'sse41'; assert not b.has_avx2(clang); del os.environ['NCAA_CPU']
    assert b.has_avx2(clang) in (True, False)
    assert [b.default_jobs(c, (0, f)) for c, f in ((24, 14), (12, 26), (8, 4), (4, 1))] == [13, 12, 2, 1]
    assert b.default_jobs() >= 1 and len(s.recipe()) == 16 and s.recipe() == s.recipe()
    # A script of the package that imports another one of ours finds it there.
    ours = {f[:-3] for f in os.listdir(HERE) if f.endswith('.py')}
    for f in m.SCRIPTS:
        for l in open(os.path.join(HERE, f)) if f.endswith('.py') else ():
            g = re.match(r'\s*(?:import|from)\s+([\w, ]+)', l)
            for n in re.findall(r'\w+', g[1].split(' import ')[0]) if g else ():
                assert n not in ours or n + '.py' in m.SCRIPTS, '%s imports %s.py, which the package leaves out' % (f, n)
    # The two lists name what they should: every import of the library is an export of the program.
    names = [l.strip() for l in open(os.path.join(b.DLL, 'host.def')) if l.startswith('    ')]
    assert 'spu_indirect_branch' in names and 'ps3_indirect_call' in names and len(names) == len(set(names))
    # The time left that setup shows, on a PC like the reference one and on one with a processor three times as slow
    # (the update folder waits for the drive): the bar never goes back, and from a fifth of the way on the estimate is
    # within a fifth of the whole setup.
    for slow in (1, 3):
        now, said = [0.], []
        e = s.Estimate(lambda: now[0], said.append)
        plan = [('lift', s.REF_LIFT), ('compile', [s.REF_COMPILE[0]]), ('view', [s.REF_VIEW])]
        lift, comp = slow * sum(s.REF_LIFT), slow * s.REF_COMPILE[0]
        whole = lift + comp + s.REF_VIEW
        ends = [slow * sum(s.REF_LIFT[:i + 1]) for i in range(len(s.REF_LIFT) - 1)]
        e.start('lift', plan); at = 'lift'
        while now[0] < whole:
            t = now[0]
            while t < lift and ends and ends[0] <= t: e.mark(); del ends[0]
            if t >= lift:
                step, f = ('compile', (t - lift) / comp) if t < lift + comp else ('view', (t - lift - comp) / s.REF_VIEW)
                if step != at: e.start(step); at = step
                # The compilers have nothing to show for the first tenth of their time, as in a real setup.
                e.report(max(0., f - .1) / .9 if step == 'compile' else f)
            e.tell()
            assert t < whole / 5 or abs(e.left - (whole - t)) < whole / 5, (slow, t, e.left, whole - t)
            now[0] += 1
        bars = [int(l.split()[1]) for l in said if l.startswith('@progress ')]
        assert len(bars) == len(said) and bars == sorted(bars) and bars[0] <= 20 and bars[-1] >= 980, said[-3:]
    assert s.cores(8, 24) == 8 and abs(s.cores(4, 4) - 2.6) < 1e-9 and s.cores(24, 24) > s.cores(14, 24) > 12
    r = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'setup_game.py'), '--elf', 'none.elf'], capture_output=True, text=True,
                       env={k: v for k, v in os.environ.items() if not k.startswith('NCAA')})
    assert r.returncode == 1 and '@failed ' in r.stdout and 'Fix: ' in r.stdout, r.stdout + r.stderr
    print('release tools: ok')


if __name__ == '__main__':
    main()
