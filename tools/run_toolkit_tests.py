"""Build and run the C tests that come with external/ps3recomp, our patches included. Needs no game files.

Usage: python -I tools/run_toolkit_tests.py [--jobs N] [--sdk DIR] [name-substring ...]

Every test names its build command in the comment at its top ("gcc ... test_x.c ../y.c -o test_x"), written for its own
folder or the toolkit's root. The output goes to a temporary folder. Compiler: CC, else MSYS2 ucrt64 gcc, else gcc on
PATH (most need GNU ld, which drops the unused functions with their references). Tests without such a command, and ones
that need another system, are listed as not run.
Many of the toolkit's tests are written for macOS or Linux and do not build here; those are listed apart. Compare with
an unpatched copy (--sdk) to tell our failures from the toolkit's own.
Exit code = number of tests that failed.
"""
import argparse, concurrent.futures, glob, os, re, shlex, shutil, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SDK = os.path.join(ROOT, 'external', 'ps3recomp')


# The tests are written on macOS. On Windows cellGcmSys.c also calls the D3D12 backend, the capture writer and the SPU
# watch, which they do not provide. One object each in a library, so the linker takes only what a test lacks.
STAND_INS = [
    'int g_spu_ls_watch_n;', 'void spu_ls_watch_slow() {}', 'int rsx_d3d12_blit_rt() { return 0; }',
    'void rsx_d3d12_guest_read() {}', 'void rsx_draw_engine_set_display_buffer() {}',
    'void rsx_live_draw_set_display_buffer() {}', 'int rsx_rrc_enabled() { return 0; }', 'void rsx_rrc_word() {}',
    'int spu_taskset_round_busy() { return 0; }', 'void rsx_draw_engine_note_flip() {}', 'int rsx_process_vp_run() { return 0; }',
    'void rsx_draw_engine_guest_read() {}', 'void rsx_draw_engine_guest_wrote() {}', 'void* rsx_get_backend() { return 0; }',
    'int rsx_draw_engine_enabled() { return 0; }', 'void rsx_draw_engine_method() {}',
    '_Thread_local void* g_active_ctx;', 'unsigned g_rsx_last_reference;', 'void (*g_spu_put_hook)(unsigned, unsigned);',
    'void ppu_dump_bctrl_ring() {}', 'void ppu_dump_guest_stack() {}', 'int rsx_live_draw_blit() { return 0; }',
    'int rsx_live_draw_enabled() { return 0; }', 'void rsx_live_draw_method() {}', 'void rsx_live_draw_note_resolve() {}',
    'int rsx_live_draw_resolve_blit() { return 0; }', 'int rsx_process_method() { return 0; }', 'void rsx_raise_user_cmd() {}',
    'void rsx_state_init() {}',
    '#include <stdlib.h>\nint setenv(const char* k, const char* v, int o) { return !o && getenv(k) ? 0 : _putenv_s(k, v); }',
    '#include <stdlib.h>\nint unsetenv(const char* k) { return _putenv_s(k, ""); }']


def compiler():
    for c in (os.environ.get('CC'), r'C:\msys64\ucrt64\bin\gcc.exe', shutil.which('gcc')):
        if c and os.path.exists(c): return c
    sys.exit('no gcc found: set CC')


def command(path):
    """The first build command in the test's opening comment, as arguments, or None."""
    head = open(path, encoding='utf-8', errors='replace').read(12000).split('*/')[0]
    lines = [re.sub(r'^\s*(/\*|\*|//)?\s*', '', l).strip() for l in head.splitlines()]
    part = lambda t: t[0] == '-' or '/' in t or t in ('\\', '^') or re.search(r'\.(c|cpp|h|exe|o)$', t)
    for i, l in enumerate(lines):
        m = re.match(r'(?:Build[^:]*:\s*)?(?:\$\s*)?((?:clang|gcc|cc)(?:\.exe)?\s+-.*)', l)
        if not m: continue
        text = m.group(1)
        # Some go on with a backslash, some just go on.
        while i + 1 < len(lines) and '&&' not in text and (text[-1] in '\\^' or (lines[i + 1] and all(map(part, lines[i + 1].split('&&')[0].split())))):
            i += 1; text = text.rstrip('\\^') + ' ' + lines[i]
        text = re.split(r'&&|;|\s\|\s|\s\(', text)[0]
        try: args = shlex.split(text)
        except ValueError: return None
        if os.path.basename(path) in ' '.join(args): return args[1:]
    return None


def run(path, cc, tmp, sdk, extra):
    env = dict(os.environ, PATH=os.path.dirname(cc) + os.pathsep + os.environ['PATH'])
    name = os.path.relpath(path, sdk).replace('\\', '/')
    args = command(path)
    if args is None: return name, 'not run', 'no build command in its header'
    out = os.path.join(tmp, re.sub(r'\W', '_', name) + '.exe')
    keep, skip = [], False
    for a in args:
        if skip: skip = False; continue
        if a == '-o': skip = True; continue
        if a in ('-ldl', '-lrt'): continue                  # part of the C library on Windows
        if a == '-Wl,-dead_strip': keep += ['-ffunction-sections', '-fdata-sections']; a = '-Wl,--gc-sections'   # the macOS spelling
        keep.append(a)
    here = os.path.dirname(path)
    # The command is meant for the test's folder; some are written for the toolkit's root.
    cwd = here if os.path.basename(path) in keep else sdk
    b = subprocess.run([cc, '-w', '-Wno-implicit-function-declaration', *keep, *extra, '-o', out], cwd=cwd, env=env, capture_output=True, text=True, errors='replace')
    if b.returncode:
        first = next((l for l in b.stderr.splitlines() if 'error' in l or 'undefined' in l), b.stderr[:200])
        other = re.search(r"(sys/mman|dlfcn|sys/wait|sys/socket|objc/|Metal/)\S*: No such file", b.stderr)
        return name, 'not run' if other else 'NO BUILD', first.strip()[:200]
    try: r = subprocess.run([out], cwd=tmp, env=env, capture_output=True, text=True, errors='replace', timeout=50)
    except OSError as e: return name, 'not run', f'its command does not make a program: {e}'[:200]
    except subprocess.TimeoutExpired: return name, 'FAIL', 'no end after 50 s'
    tail = ' | '.join((r.stdout + r.stderr).strip().splitlines()[-2:])
    if r.returncode and tail.lower().startswith('usage'): return name, 'not run', tail[:200]
    return name, 'pass' if r.returncode == 0 else 'FAIL', tail[:200]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('names', nargs='*'); ap.add_argument('--jobs', type=int, default=6)
    ap.add_argument('--sdk', default=SDK, help='another copy of the toolkit')
    a = ap.parse_args()
    cc = compiler(); t = time.time(); sdk = os.path.abspath(a.sdk)
    tests = sorted(p for d in ('libs', 'runtime', 'tests') for p in glob.glob(os.path.join(sdk, d, '**', 'test_*.c*'), recursive=True))
    if a.names: tests = [p for p in tests if any(n in p for n in a.names)]
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp, concurrent.futures.ThreadPoolExecutor(a.jobs) as ex:
        extra = []
        if os.name == 'nt':
            env = dict(os.environ, PATH=os.path.dirname(cc) + os.pathsep + os.environ['PATH'])
            for k, text in enumerate(STAND_INS): open(os.path.join(tmp, f's{k}.c'), 'w').write(text + '\n')
            subprocess.run([cc, '-std=gnu11', '-w', '-c'] + [f's{k}.c' for k in range(len(STAND_INS))], cwd=tmp, env=env, check=True)
            subprocess.run([os.path.join(os.path.dirname(cc), 'ar'), 'rcs', 'stand_ins.a'] + [f's{k}.o' for k in range(len(STAND_INS))],
                           cwd=tmp, env=env, check=True)
            extra = [os.path.join(tmp, 'stand_ins.a')]
        got = list(ex.map(lambda p: run(p, cc, tmp, sdk, extra if p.endswith('.c') else []), tests))
    for kind in ('pass', 'not run', 'NO BUILD', 'FAIL'):
        for name, k, text in got:
            if k == kind and (kind != 'pass' or a.names): print(f'{k:9} {name}: {text}')
    n = {k: sum(g[1] == k for g in got) for k in ('pass', 'FAIL', 'NO BUILD', 'not run')}
    print(f"{n['pass']} passed, {n['FAIL']} failed, {n['NO BUILD']} did not build, {n['not run']} not run, {time.time() - t:.0f} s")
    sys.exit(n['FAIL'])


if __name__ == '__main__': main()
