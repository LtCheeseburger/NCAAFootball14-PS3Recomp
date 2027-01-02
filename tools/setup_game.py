"""Make game.dll from the player's own copy of the game: every step, in order.

  python -I tools/setup_game.py --elf <decrypted v1.02 EBOOT.ELF> [--keep] [--jobs N]

NCAA14_DISC and NCAA14_GAME name the game folders, as for the other scripts. The
setup program (launcher/) runs this and reads the lines that start with "@":
  @step <what happens now>     @progress <0-1000> <seconds left for the whole setup, or -1>
  @done                        @failed <one line>
  @folder <disc, update or elf> <where that is now>
The game files are copied into the folder `game` first (copy_game.py); --copy-only does nothing else. --cfbr names the file of
College Football Revamped (cfbr-v21.cfbrmod), which the launcher asks for after setup: it goes over that copy (install_cfbr.py).
A stopped setup continues with the files that are already compiled. The working
files (about 3 GB) are deleted at the end, unless --keep is given.
"""
import argparse, ctypes, hashlib, math, os, re, shutil, subprocess, sys, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path: sys.path.insert(0, HERE)      # python -I leaves the script's folder out
import build_game_dll, copy_game, install_cfbr, ppu_rewrite
ROOT = os.path.dirname(HERE)
WORK = os.path.join(ROOT, 'build', 'setup')
GEN = os.path.join(WORK, 'gen')
NEED_GB = 5          # the rewritten copy of the lift (0.5 GB) is paid for by its smaller object files


# What the parts of a whole setup took on a Ryzen 9 9900X (12 cores, 24 threads), in seconds, on December 31: 6 min 41 s
# together. The translation: the six parts of lift_all.py and the hotfixes; its second part ran in 8 processes.
REF_LIFT = (3, 51, 1, 3, 2, 90, 2)
REF_REWRITE, REF_COMPILE, REF_VIEW, REF_DELETE = (12, 24), (141, 14), 88, 5     # seconds, and how many ran at a time
REF_LOOP = 0.024                                                                 # seconds for loop() there
COPY_RATE = 120e6                # bytes a second, from one hard drive to another or to itself: a guess until the copy has begun
DISK = ('copy', 'mod', 'view', 'delete')       # steps that wait for the drive, not for the processor
SAID = threading.Lock()


def say(text):
    with SAID:                             # the clock below speaks from a second thread
        sys.stdout.write(text + '\n'); sys.stdout.flush()


def cores(jobs, threads=None):
    """How many cores' work `jobs` processes get done at a time. A core's second thread adds about a third."""
    real = max(1., (threads or os.cpu_count() or 4) / 2)
    return min(jobs, real) + 0.3 * max(0., min(jobs, 2 * real) - real)


def planned(ref, jobs):
    """Seconds for a step that took ref[0] seconds with ref[1] processes on the reference PC, with `jobs` here."""
    return ref[0] * cores(ref[1], 24) / cores(jobs)


def loop():
    """A little work for one core: against REF_LOOP it says how fast this PC is before any step has been timed."""
    best = 9.
    for _ in range(3):
        t, x = time.perf_counter(), 0
        for i in range(600000): x += i * i % 7
        best = min(best, time.perf_counter() - t)
    return best


class Estimate:
    """Where the bar stands and how long the whole setup still takes. A step is planned from the times above and the
    cores of this PC. What this PC needed for the work behind it scales the work ahead; the running step counts by
    the pace of its own progress once a quarter of it is done."""

    def __init__(self, clock=time.monotonic, out=say, guess=1.5):
        self.clock, self.out, self.guess, self.lock = clock, out, guess, threading.Lock()
        self.plan, self.now = [], None      # [step, the seconds planned for each of its parts]; the running step
        self.took = self.meant = 0.         # seconds measured here, and the seconds planned for the same work
        self.bar, self.left, self.told = 0, None, None

    def slow(self):
        """This PC against the plan: the guess (main() measures one) counts as 20 seconds of work, then the steps do."""
        return min(8., max(.4, (self.guess * 20 + self.took) / (20 + self.meant)))

    def start(self, step, plan=None):
        """The next step begins. With `plan`: this step and all that follow, as (name, seconds of its parts)."""
        with self.lock:
            self._learn()
            if plan: self.plan = [(n, tuple(float(x) for x in parts)) for n, parts in plan]
            self.now = [n for n, _ in self.plan].index(step)
            self.part, self.frac, self.first = 0, 0., None
            self.t0 = self.since = self.clock()
        self.tell()

    def _learn(self):
        """The part that just ended. One that was done already (a setup that continues) says nothing about this PC."""
        if self.now is None: return
        parts = self.plan[self.now][1]
        took, meant = self.clock() - self.since, parts[self.part] if self.part < len(parts) else 0
        if meant >= 2 and took >= meant / 4 and self.plan[self.now][0] not in DISK: self.took += took; self.meant += meant

    def mark(self):
        """One part of a step with several parts has ended."""
        with self.lock:
            self._learn()
            self.part += 1; self.since = self.clock()
        self.tell()

    def report(self, frac):
        """The running step's own progress, 0 to 1."""
        with self.lock:
            if self.now is None: return
            self.frac = min(1., max(0., frac))
            if self.first is None and frac > 0: self.first = (self.clock(), self.frac)
        self.tell()

    def replan(self, seconds):
        """The running step has said how much it has to do and with how many processes."""
        with self.lock: self.plan[self.now] = (self.plan[self.now][0], (float(seconds),))
        self.tell()

    def finish(self):
        with self.lock: self.now = None

    def state(self):
        t, slow, (step, parts) = self.clock(), self.slow(), self.plan[self.now]
        total = sum(parts)
        if len(parts) > 1:                  # its parts say only when they end: in between, the clock moves the bar
            part = parts[self.part] if self.part < len(parts) else 0.
            # A part that is late shows a slower PC before it ends.
            if part >= 2: slow = max(slow, min(8., (self.guess * 20 + self.took + t - self.since) / (20 + self.meant + part)))
            done = sum(parts[:self.part]) + part * min(.9, (t - self.since) / max(part * slow, .001))
            frac, rest = done / total, (total - done) * slow
        else:
            frac = self.frac
            rest = total * (1 if step in DISK else slow) * (1 - frac)
            if self.first and frac > self.first[1]:
                # Its pace since its first report. Counted from the step's start it would be far too slow at first:
                # the compilers that are still at work have nothing to show yet.
                seen = (t - self.first[0]) * (1 - frac) / (frac - self.first[1])
                near = min(1., 4 * (frac - self.first[1]))
                rest = (1 - near) * rest + near * seen
        behind = sum(sum(p) for _, p in self.plan[:self.now])
        ahead = sum(sum(p) for _, p in self.plan[self.now + 1:])
        rest += sum(sum(p) * (1 if n in DISK else slow) for n, p in self.plan[self.now + 1:])
        return 10 + int(990 * (behind + frac * total) / (behind + total + ahead)), rest

    def tell(self):
        with self.lock:
            if self.now is None: return
            bar, left = self.state()
            t = self.clock()
            if self.left is None: self.left = left
            else:                           # count down with the clock, and move towards a new estimate within seconds
                was = max(0., self.left - (t - self.when))
                self.left = was + (left - was) * (1 - math.exp(-(t - self.when) / 6.))
            self.when, self.bar = t, max(self.bar, bar)
            told = (self.bar, int(self.left) // 10)
            if told == self.told: return
            self.told = told
            self.out(f'@progress {self.bar} {int(self.left)}')


EST = Estimate()


def clock():
    while True:
        time.sleep(2)
        EST.tell()


def step(name, text, plan=None):
    say('@step ' + text)
    EST.start(name, plan)


def stop(text):
    EST.finish()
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


def run(cmd, marks=False, ref=None):
    """Run one step. Its @progress lines, or with `marks` the "done in" lines of the lifter,
    go to the estimate; with `ref`, also how many processes it says it runs, and how many of
    its files are still to do. Returns the exit code and the last lines."""
    p = subprocess.Popen([str(c) for c in cmd], cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         text=True, encoding='utf-8', errors='replace', creationflags=0x4000)
    tail = []
    for line in p.stdout:
        line = line.rstrip()
        if line.startswith('@progress '):
            EST.report(int(line.split()[1]) / 1000)
            continue
        if marks and 'done in' in line: EST.mark()
        # The free memory decides how many run at a time, and it may have changed since the plan was made.
        m = ref and re.search(r'(?:^(\d+) of (\d+) files to compile|^rewriting \d+ files .*), (\d+) at a time$', line)
        if m: EST.replan(planned(ref, int(m[3])) * (int(m[1]) / max(int(m[2]), 1) if m[1] else 1))
        say(line)
        tail = (tail + [line])[-12:]
    return p.wait(), tail


def copy_files(copy, mod, plan):
    """The game files go into the folder game, and everything after this takes them from there. College Football Revamped goes over
    them; without it, and with the player's own folders chosen again, they are the original game again."""
    back = not mod and os.path.isdir(install_cfbr.folder(ROOT)) and {'disc', 'update'} <= set(copy.parts)
    if back:                                    # a stop on the way leaves it marked as unfinished
        try: os.remove(os.path.join(install_cfbr.folder(ROOT), 'mod.json'))
        except OSError: pass
    try:
        if copy.need: step('copy', 'Copying your game files', plan); plan = None
        now = copy.run(EST.report, say)
        if mod:
            if mod.need: step('mod', f'Installing {mod.title} over the copy', plan)
            mod.run(EST.report, say, copy.of_the_game)
        elif back: install_cfbr.take_out(ROOT, copy.of_the_game(), say)
    except install_cfbr.Bad as e: stop(str(e))
    except OSError as e: stop(f'The game files could not be copied: {e}')
    if not copy.parts and not mod: return
    os.environ.update({v: now[k] for k, v in (('disc', 'NCAA14_DISC'), ('update', 'NCAA14_GAME'), ('elf', 'NCAA_ELF')) if now[k]})
    os.environ.pop('NCAA_CFBR', None)
    code, _ = run([sys.executable, '-I', os.path.join(HERE, 'check_setup.py'), '--run'])
    if code: stop('The copy of the game files is not right. The list below says which file. Press the button to try again.')
    for kind, path in now.items():
        if path: say(f'@folder {kind} {path}')


def choose_files(copying):
    """What has to be copied, and what College Football Revamped brings."""
    disc, update, elf = (os.environ.get(v) for v in ('NCAA14_DISC', 'NCAA14_GAME', 'NCAA_ELF'))
    file, mod, leave = os.environ.get('NCAA_CFBR'), None, ()
    here = all(p and copy_game.inside(p, os.path.join(ROOT, 'game')) for p in (disc, update))
    if file:
        # Only over the copy: the player's own files stay as they are.
        if not copying and not here: stop(f'{install_cfbr.NAME} goes over the copy of your game files. Let setup make that copy first (--copy-only).')
        try: mod = install_cfbr.Install(file, ROOT)
        except install_cfbr.Bad as e: stop(str(e))
        leave = mod.leave()
    elif os.path.isdir(install_cfbr.folder(ROOT)):
        outside = [p for p in (disc, update) if p and not copy_game.inside(p, ROOT)]
        # Both folders chosen again: back to the original game. Only one of them: that half would not fit the other.
        if len(outside) < 2: leave = {install_cfbr.key(install_cfbr.at(ROOT, n)) for n in install_cfbr.installed(ROOT)}
    return copy_game.Copy(disc, update, elf, ROOT, leave) if copying or mod else None, mod


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--elf', default=os.environ.get('NCAA_ELF') or os.path.join(ROOT, 'inputs', 'EBOOT.ELF'))
    ap.add_argument('--out', default=ROOT)
    ap.add_argument('--jobs', type=int, default=0)
    ap.add_argument('--keep', action='store_true', help='keep the generated code and object files')
    ap.add_argument('--copy-only', action='store_true', help='copy the game files into the folder game and stop')
    ap.add_argument('--cfbr', metavar='FILE', default=os.environ.get('NCAA_CFBR'), help='put College Football Revamped over that copy')
    ap.add_argument('--recipe', action='store_true', help='print what the build depends on and stop')
    a = ap.parse_args()
    if a.recipe:
        return print(recipe())
    os.environ['NCAA_ELF'] = os.path.abspath(a.elf)
    if a.cfbr: os.environ['NCAA_CFBR'] = a.cfbr          # check_setup.py goes by it too
    py = sys.executable

    say('@step Checking your game files')
    say('@progress 0 -1')
    code, _ = run([py, '-I', os.path.join(HERE, 'check_setup.py'), '--run'])
    if code: stop('A game file is missing or not the right one. The list below says which, and what to do.')
    copy, mod = choose_files(copy_game.wanted() or a.copy_only)
    free, files, theirs = shutil.disk_usage(ROOT).free / 1e9, copy.need / 1e9 if copy else 0, mod.need / 1e9 if mod else 0
    room = files + (mod.room / 1e9 if mod else 0)
    need = room + (1 if a.copy_only else NEED_GB)
    if free < need:
        stop(f'{free:.0f} GB free on {os.path.splitdrive(ROOT)[0]}. Setup needs {need:.0f} GB' + (f', {room:.0f} of them for the game files.' if room >= 1 else ' for a while.'))
    put = [('copy', [max(1., files * 1e9 / COPY_RATE)])] * (files > 0) + [('mod', [max(1., theirs * 1e9 / COPY_RATE)])] * (theirs > 0)
    if a.copy_only:
        copy_files(copy, mod, put)
        EST.finish()
        say('@progress 1000 0')
        return say('@done')
    if not ctypes.windll.kernel32.IsProcessorFeaturePresent(37):   # PF_SSE4_1
        stop('This processor has no SSE4.1. The game cannot run on it.')

    what = recipe()
    stamp = os.path.join(WORK, 'lifted.txt')
    try:
        with open(stamp) as f: lifted = f.read() == what
    except OSError:
        lifted = False
    # The steps ahead, and what each would take on a PC as fast as the reference one with this PC's cores.
    jobs = max(2, min(8, os.cpu_count() or 2))
    given = a.jobs or int(os.environ.get('NCAA_JOBS') or 0)
    # A copy in the folder game is the game's to write in: no working copy of it is needed.
    own = copy_game.places(ROOT)['update']
    ours = bool(copy and 'update' in copy.parts) or os.path.normcase(os.path.abspath(os.environ.get('NCAA14_GAME') or '.')) == os.path.normcase(own)
    view = bool(os.environ.get('NCAA14_GAME')) and not ours and not os.path.isdir(os.path.join(ROOT, 'run', 'dev_hdd0', 'game', 'BLUS31159', 'USRDIR'))
    lift = [x * 8 / cores(jobs) if i == 1 else x for i, x in enumerate(REF_LIFT)]
    plan = put + [('lift', lift)] * (not lifted) + [('rewrite', [planned(REF_REWRITE, given or ppu_rewrite.default_jobs())]),
            ('compile', [planned(REF_COMPILE, given or build_game_dll.default_jobs())])] + [('view', [REF_VIEW])] * view + [('delete', [REF_DELETE])] * (not a.keep)
    EST.guess = loop() / REF_LOOP
    threading.Thread(target=clock, daemon=True).start()
    if copy:
        copy_files(copy, mod, plan)
        a.elf = os.environ['NCAA_ELF']
    if not lifted:
        step('lift', 'Translating the game program', plan)
        code, _ = run([py, '-I', os.path.join(HERE, 'lift_all.py'), '--elf', a.elf, '--out', GEN, '--patched',
                       '--analysis', os.path.join(WORK, 'analysis'), '--jobs', jobs], marks=True)
        if code: stop('Translating the game program failed. Please send the setup log.')
        for script, folder in (('ppu_hotfix.py', 'ppu_v102'), ('spu_hotfix.py', 'spu_all')):
            code, _ = run([py, '-I', os.path.join(HERE, script), os.path.join(GEN, folder)])
            if code: stop('Translating the game program failed. Please send the setup log.')
        with open(stamp, 'w') as f: f.write(what)

    # The rewritten copy of the translated program (tools/ppu_rewrite.py). The build below would make it as well; as a
    # step of its own it shows on the bar. Done already: it returns at once. NCAA_REWRITE=0: it does nothing.
    step('rewrite', 'Making the translated program faster', plan)
    cmd = [py, '-I', os.path.join(HERE, 'ppu_rewrite.py'), os.path.join(GEN, 'ppu_v102'), os.path.join(GEN, 'ppu_v102.rw'), '--progress']
    code, _ = run(cmd + (['--jobs', a.jobs] if a.jobs else []), ref=REF_REWRITE)
    if code: stop('Rewriting the translated program failed. Please send the setup log.')

    step('compile', 'Compiling the game for this PC')
    cmd = [py, '-I', os.path.join(HERE, 'build_game_dll.py'), '--gen', GEN, '--work', os.path.join(WORK, 'obj'), '--out', a.out]
    code, _ = run(cmd + (['--jobs', a.jobs] if a.jobs else []), ref=REF_COMPILE)
    if code: stop('Compiling the game failed. Press the button to try again: it continues where it stopped.')
    avx2 = build_game_dll.has_avx2(os.path.join(build_game_dll.find_llvm(), 'clang.exe'))
    # The launcher reads this: a library made for AVX2 does not count as ready on a processor without it.
    with open(os.path.join(a.out, 'game.dll.txt'), 'w') as f: f.write(what + (' avx2' if avx2 else ''))

    if view:
        step('view', 'Preparing the update folder')
        code, _ = run([py, '-I', os.path.join(HERE, 'make_hdd0_view.py'), '--progress'])
        if code: stop('Preparing the update folder failed.')
    if not a.keep:
        step('delete', 'Deleting the working files')
        shutil.rmtree(WORK, ignore_errors=True)     # only files this script made
    EST.finish()
    say('@progress 1000 0')
    say('@done')


if __name__ == '__main__':
    main()
