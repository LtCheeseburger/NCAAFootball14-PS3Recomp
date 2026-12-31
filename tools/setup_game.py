"""Make game.dll from the player's own copy of the game: every step, in order.

  python -I tools/setup_game.py --elf <decrypted v1.02 EBOOT.ELF> [--keep] [--jobs N]

NCAA14_DISC and NCAA14_GAME name the game folders, as for the other scripts. The
setup program (launcher/) runs this and reads the lines that start with "@":
  @step <what happens now>     @progress <0-1000> <seconds left, or -1>
  @done                        @failed <one line>
A stopped setup continues with the files that are already compiled. The working
files (about 3 GB) are deleted at the end, unless --keep is given.
"""
import argparse, ctypes, hashlib, os, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
WORK = os.path.join(ROOT, 'build', 'setup')
GEN = os.path.join(WORK, 'gen')
NEED_GB = 5          # the rewritten copy of the lift (0.5 GB) is paid for by its smaller object files


def say(text): print(text, flush=True)


def stop(text):
    say('@failed ' + text)
    sys.exit(1)


def recipe():
    """What game.dll depends on besides the game itself. A new release with the
    same recipe can keep the player's game.dll."""
    h = hashlib.sha256()
    tk = os.path.join(ROOT, 'external', 'ps3recomp')
    groups = [(HERE, ('lift_all.py', 'extract_spu_modules.py', 'lift_spu_modules.py', 'lift_spu_elf_segments.py',
                      'ppu_hotfix.py', 'native_vmx.py', 'spu_hotfix.py', 'ppu_rewrite.py', 'build_game_dll.py')),
              (os.path.join(tk, 'tools'), None), (os.path.join(tk, 'runtime', 'spu'), None),
              (os.path.join(tk, 'runtime', 'ppu'), None),
              (os.path.join(ROOT, 'game', 'dll'), None), (os.path.join(ROOT, 'game', 'dll', 'include'), None),
              (os.path.join(ROOT, 'game', 'dll', 'rewrite'), None)]
    for folder, names in groups:
        for n in sorted(names or os.listdir(folder)):
            p = os.path.join(folder, n)
            if os.path.isfile(p) and (names or n.endswith(('.py', '.h', '.def')) or n in ('game_dll.c', 'spu_dispatch_mt.c')):
                with open(p, 'rb') as f:
                    h.update(n.encode() + b'\0' + f.read().replace(b'\r\n', b'\n') + b'\0')
    return h.hexdigest()[:16]


def run(cmd, lo, hi, marks=0):
    """Run one step. Its @progress lines, or the "done in" lines of the lifter,
    move the bar from lo to hi. Returns the exit code and the last lines."""
    p = subprocess.Popen([str(c) for c in cmd], cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         text=True, encoding='utf-8', errors='replace', creationflags=0x4000)
    seen, tail = 0, []
    for line in p.stdout:
        line = line.rstrip()
        if line.startswith('@progress '):
            _, part, left = line.split()
            say(f'@progress {lo + (hi - lo) * int(part) // 1000} {left}')
            continue
        if marks and 'done in' in line:
            seen += 1
            say(f'@progress {lo + (hi - lo) * min(seen, marks) // marks} -1')
        say(line)
        tail = (tail + [line])[-12:]
    return p.wait(), tail


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--elf', default=os.environ.get('NCAA_ELF') or os.path.join(ROOT, 'inputs', 'EBOOT.ELF'))
    ap.add_argument('--out', default=ROOT)
    ap.add_argument('--jobs', type=int, default=0)
    ap.add_argument('--keep', action='store_true', help='keep the generated code and object files')
    ap.add_argument('--recipe', action='store_true', help='print what the build depends on and stop')
    a = ap.parse_args()
    if a.recipe:
        return print(recipe())
    os.environ['NCAA_ELF'] = os.path.abspath(a.elf)
    py = sys.executable

    say('@step Checking your game files')
    say('@progress 0 -1')
    code, _ = run([py, '-I', os.path.join(HERE, 'check_setup.py'), '--run'], 0, 10)
    if code: stop('A game file is missing or not the right one. The list below says which, and what to do.')
    free = shutil.disk_usage(ROOT).free / 1e9
    if free < NEED_GB:
        stop(f'{free:.0f} GB free on {os.path.splitdrive(ROOT)[0]}. Setup needs {NEED_GB} GB for a while.')
    if not ctypes.windll.kernel32.IsProcessorFeaturePresent(37):   # PF_SSE4_1
        stop('This processor has no SSE4.1. The game cannot run on it.')

    what = recipe()
    stamp = os.path.join(WORK, 'lifted.txt')
    try:
        with open(stamp) as f: lifted = f.read() == what
    except OSError:
        lifted = False
    if not lifted:
        say('@step Translating the game program')
        jobs = max(2, min(8, os.cpu_count() or 2))
        code, _ = run([py, '-I', os.path.join(HERE, 'lift_all.py'), '--elf', a.elf, '--out', GEN, '--patched',
                       '--analysis', os.path.join(WORK, 'analysis'), '--jobs', jobs], 10, 110, marks=6)
        if code: stop('Translating the game program failed. Please send the setup log.')
        for script, folder in (('ppu_hotfix.py', 'ppu_v102'), ('spu_hotfix.py', 'spu_all')):
            code, _ = run([py, '-I', os.path.join(HERE, script), os.path.join(GEN, folder)], 110, 110)
            if code: stop('Translating the game program failed. Please send the setup log.')
        with open(stamp, 'w') as f: f.write(what)

    # The rewritten copy of the translated program (tools/ppu_rewrite.py). The build below would make it as well; as a
    # step of its own it shows on the bar. Done already: it returns at once. NCAA_REWRITE=0: it does nothing.
    say('@step Making the translated program faster')
    cmd = [py, '-I', os.path.join(HERE, 'ppu_rewrite.py'), os.path.join(GEN, 'ppu_v102'), os.path.join(GEN, 'ppu_v102.rw'), '--progress']
    code, _ = run(cmd + (['--jobs', a.jobs] if a.jobs else []), 110, 150)
    if code: stop('Rewriting the translated program failed. Please send the setup log.')

    say('@step Compiling the game for this PC')
    cmd = [py, '-I', os.path.join(HERE, 'build_game_dll.py'), '--gen', GEN, '--work', os.path.join(WORK, 'obj'), '--out', a.out]
    code, _ = run(cmd + (['--jobs', a.jobs] if a.jobs else []), 150, 940)
    if code: stop('Compiling the game failed. Press the button to try again: it continues where it stopped.')
    sys.path.insert(0, HERE)
    import build_game_dll
    avx2 = build_game_dll.has_avx2(os.path.join(build_game_dll.find_llvm(), 'clang.exe'))
    # The launcher reads this: a library made for AVX2 does not count as ready on a processor without it.
    with open(os.path.join(a.out, 'game.dll.txt'), 'w') as f: f.write(what + (' avx2' if avx2 else ''))

    if os.environ.get('NCAA14_GAME') and not os.path.isdir(os.path.join(ROOT, 'run', 'dev_hdd0', 'game', 'BLUS31159', 'USRDIR')):
        say('@step Preparing the update folder')
        code, _ = run([py, '-I', os.path.join(HERE, 'make_hdd0_view.py'), '--progress'], 940, 995)
        if code: stop('Preparing the update folder failed.')
    if not a.keep:
        say('@step Deleting the working files')
        shutil.rmtree(WORK, ignore_errors=True)     # only files this script made
    say('@progress 1000 0')
    say('@done')


if __name__ == '__main__':
    main()
