"""When does each camera cut of the show before the match come? A test that a change left the game's speed alone.

    python tools/scene_times.py <run folder>...

A run folder holds frames.csv (FRAME_LOG=<file>). The show is the same in every scripted match, and its cuts are seen as jumps in the number of
draws. Seconds count from the first 30 FPS scene after the stadium has loaded. A cut that one run lists and another does not is only a jump
near the limit; compare the ones they share. Results: docs/in-between-pictures.md."""
import csv, os, sys
from statistics import median

AFTER_FLIP = 6300        # the stadium is loaded in the scripted match


def rows(folder):
    with open(os.path.join(folder, 'frames.csv')) as f:
        for r in csv.DictReader(f):
            try:
                t, flips, draws = float(r['t']), float(r['flips']), float(r['draws'])
            except (TypeError, ValueError):
                continue         # the last line of a stopped run
            if flips > AFTER_FLIP and draws > 50:
                yield t, flips, draws


def cuts(folder, seconds=60):
    r = list(rows(folder))
    gap = [b[0] - a[0] for a, b in zip(r, r[1:])]
    first = next((i for i in range(len(gap) - 20) if median(gap[i:i + 15]) > 25 and r[i][2] > 300), None)
    if first is None:
        return []
    t0, out = r[first][0], []
    for i in range(first + 4, len(r) - 4):
        t = (r[i][0] - t0) / 1e3
        if t > seconds:
            break
        before, after = median(x[2] for x in r[i - 4:i]), median(x[2] for x in r[i:i + 4])
        if abs(after - before) > 250 and abs(r[i][2] - r[i - 1][2]) > 200 and (not out or t - out[-1] > 0.5):
            out.append(t)
    return out


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    for run in sys.argv[1:]:
        print('%-12s' % os.path.basename(os.path.normpath(run)), ' '.join('%6.2f' % t for t in cuts(run)))
