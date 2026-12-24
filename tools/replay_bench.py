"""Time the renderer on recorded frames, without the game.

  python -I tools/replay_bench.py --build <build dir> capture.rrc [more.rrc ...]
  python -I tools/replay_bench.py --exe new.exe --against old.exe capture.rrc

Builds the rsx_replay target of the build folder (or takes --exe), plays each capture a few times and prints the
time per frame. With --against the two programs take turns, so a busy PC slows both alike. --set NAME=VALUE gives
the first program a setting (compare settings with --against and the same program). --pictures also compares every
whole frame the two draw.

Captures come from the game: RSX_CAP_RRC=1 and F12. They hold game data; keep them out of the repository. A replay
repeats the same frame, so whatever is kept from one frame to the next is at its best here.
"""
import argparse, collections, hashlib, json, os, pathlib, subprocess, sys, tempfile

BASE = {'D3D12_VSYNC': '0', 'NCAA_DISPLAY_CMASK': '1', 'PS3_VERBOSE': '0', 'PS3_STDIO_UNBUFFERED': '0'}


def play(exe, capture, frames, warmup, extra, folder):
    env = {**os.environ, **BASE, **extra}
    env.setdefault('RSX_FP_CACHE_DIR', str(pathlib.Path(tempfile.gettempdir()) / 'rsx_replay_shaders'))
    os.makedirs(env['RSX_FP_CACHE_DIR'], exist_ok=True)
    r = subprocess.run([str(exe), '--frames', str(frames), '--warmup', str(warmup), str(capture)], cwd=folder, env=env,
                       capture_output=True, text=True, errors='replace', timeout=120)
    line = next((l for l in reversed(r.stdout.splitlines()) if l.startswith('{')), None)
    if r.returncode or not line:
        sys.exit(f'{exe} failed on {capture} (exit {r.returncode}):\n' + '\n'.join(r.stderr.splitlines()[-8:]))
    return json.loads(line)


def pictures(exe, capture, extra):
    """Hashes of the whole frames, in order. Batches drawn without a new display picture repeat one image."""
    with tempfile.TemporaryDirectory() as d:
        play(exe, capture, 8, 0, {**extra, 'CELLMARK_DUMP': '40', 'CELLMARK_DUMP_SKIP': '0'}, d)
        h = [hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(pathlib.Path(d).glob('frame_*.bmp'))]
    repeated = {k for k, n in collections.Counter(h).items() if n > 1}
    return [x for x in h if x not in repeated]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('captures', nargs='+', type=pathlib.Path)
    ap.add_argument('--build', type=pathlib.Path)
    ap.add_argument('--exe', type=pathlib.Path)
    ap.add_argument('--against', type=pathlib.Path)
    ap.add_argument('--set', action='append', default=[], metavar='NAME=VALUE')
    ap.add_argument('--runs', type=int, default=3)
    ap.add_argument('--frames', type=int, default=40)
    ap.add_argument('--warmup', type=int, default=10)
    ap.add_argument('--pictures', action='store_true')
    a = ap.parse_args()
    if a.build:
        # build_game.bat sets up Visual Studio's environment. It builds only the player here.
        root = pathlib.Path(__file__).resolve().parent.parent; a.build = a.build.resolve()
        cmd = pathlib.Path(os.environ['SystemRoot'], 'System32', 'cmd.exe')
        subprocess.run([str(cmd), '/d', '/c', r'tools\build_game.bat', '--target', 'rsx_replay'], cwd=root, check=True,
                       env=dict(os.environ, NCAA_BUILD=str(a.build)))
        a.exe = a.exe or a.build / 'replay' / 'rsx_replay.exe'
    if not a.exe or not a.exe.is_file(): ap.error('give --build or an existing --exe')
    extra = dict(s.split('=', 1) for s in a.set)
    sides = [('new', a.exe.resolve(), extra)] + ([('old', a.against.resolve(), {})] if a.against else [])
    bad = 0
    for cap in a.captures:
        cap = cap.resolve(); got = {n: [] for n, _, _ in sides}
        with tempfile.TemporaryDirectory() as d:
            for _ in range(a.runs):
                for n, exe, x in reversed(sides): got[n].append(play(exe, cap, a.frames, a.warmup, x, d))
        print(f'{cap.parent.name}/{cap.name}')
        for n, runs in got.items():
            means = [r['mean_ms'] for r in runs]
            print(f'  {n}: {sum(means) / len(means):6.2f} ms per frame (runs {min(means):.2f} to {max(means):.2f}), '
                  f'slowest 1% {max(r["p99_ms"] for r in runs):.2f} ms')
        if a.pictures and a.against:
            p, q = (pictures(exe, cap, x) for _, exe, x in sides)
            same = sum(x == y for x, y in zip(p, q)); ok = len(p) == len(q) and same == len(p) and p
            bad += not ok
            print(f'  pictures: {same} of {max(len(p), len(q))} whole frames identical')
    sys.exit(1 if bad else 0)


if __name__ == '__main__': main()
