"""Compare performance logs (run/perf/perf-*.txt, see docs/perf-test.md).

    python -I tools/perf_report.py <log or folder>...      a line per scene of each log
    python -I tools/perf_report.py --detail <log>          also the slow frames, busy threads and sound gaps
"""
import re
import sys
from pathlib import Path

PAIR = re.compile(r'(?:"([^"]+)"|([\w]+))=(\S+)')


def parse(text):
    log = {'about': {}, 'gpus': [], 'total': {}, 'frames': [], 'slow': [], 'system': [], 'threads': [], 'clock': [], 'events': []}
    for line in text.splitlines():
        kind, _, rest = line.partition(' ')
        if kind in ('total', 'frames', 'slow', 'system', 'threads', 'clock'):
            row = {}
            for quoted, plain, value in PAIR.findall(rest):
                try:
                    row[quoted or plain] = float(value.rstrip('%'))
                except ValueError:
                    row[quoted or plain] = value
            if kind == 'total':
                log['total'][row.get('scene')] = row
            else:
                log[kind].append(row)
        elif kind == 'event':
            log['events'].append(rest)
        elif line.startswith('gpu'):
            log['gpus'].append(line)
        elif ': ' in line:
            key, _, value = line.partition(': ')
            log['about'].setdefault(key, value)
    if not log['total']:            # stopped within the first minute
        for row in log['frames']:
            log['total'][row.get('scene')] = row
    return log


def limit(row, target):
    """What the average frame waits for. Only a hint: read the slow frames too."""
    budget = 1000 / target
    if row['fps'] >= target * 0.97:
        return 'reaches its rate'
    if row.get('gpu', 0) > budget * 0.85:
        return 'graphics card'
    if row['render'] - row['gpuwait'] - row['present'] > budget * 0.7:
        return 'graphics thread (one CPU core)'
    return 'game threads (CPU)'


def clocks(log):
    """GPU time per frame when the card's memory clock is low and when it is high, over the seconds with a match on screen:
    (seconds, MHz, ms, ms waited) for each clock, or nothing when the log has no clocks. The same picture takes a card
    longer at a lower clock, and a card lowers its clock when a game keeps it lightly busy."""
    by = {}
    for row in log['clock']:
        lists = [[float(x) for x in str(row.get(k, '')).split(',') if x] for k in ('memory', 'gpu', 'gpuwait')]
        for mhz, ms, wait in zip(*lists):
            if mhz and ms > 2:              # menus draw next to nothing
                by.setdefault(round(mhz), []).append((ms, wait))
    middle = lambda v: sorted(v)[len(v) // 2]
    return [(len(v), mhz, middle([x[0] for x in v]), middle([x[1] for x in v])) for mhz, v in sorted(by.items()) if len(v) >= 3]


def gpu_name(log):
    used = [g for g in log['gpus'] if g.startswith('gpu in use')] or log['gpus'] or ['gpu: ?']
    return used[0].partition(': ')[2].split(',')[0]


def show(name, log, detail):
    a = log['about']
    print(f"{name}\n  {a.get('build', '?')} | {a.get('cpu', '?')}\n  {gpu_name(log)} | {a.get('memory', '?')} | files on {a.get('game files on', '?')}")
    for scene in ('play', 'cutscene', 'menu'):
        r = log['total'].get(scene)
        if r:
            print(f"  {scene:8} {r['frames']:7.0f} frames  {r['fps']:5.1f} FPS  slowest 1% {r['low1']:5.1f}  over 38 ms {r['over38']:4.0f}  "
                  f"worst {r['worst']:4.0f} ms  render {r['render']:4.1f}  gpu {r['gpu']:4.1f}  {limit(r, 30 if scene == 'cutscene' else 60)}")
    s = log['system']
    if s:
        mean = lambda k: sum(x.get(k, 0) for x in s) / len(s)
        print(f"  cores busy {mean('cores_busy'):.1f}, CPU {mean('cpu_mhz'):.0f} MHz, sound gaps {sum(x.get('sound_gaps', 0) for x in s):.0f}, "
              f"least memory free {min(x.get('memory_free', 0) for x in s):.0f} MB")
        if 'disk_ms' in s[0]:
            print(f"  files: {sum(x['disk_mb'] for x in s):.0f} MB in {sum(x['disk_reads'] for x in s):.0f} reads, {sum(x['disk_ms'] for x in s) / 1000:.1f} s waited, "
                  f"slowest read {max(x['disk_worst'] for x in s):.0f} ms")
    c = clocks(log)
    if c:
        print('  card memory clock: ' + ', '.join(f'{mhz} MHz for {n} s ({ms:.1f} ms a frame, {wait:.1f} waited)' for n, mhz, ms, wait in c))
    for e in log['events']:
        print('  event:', e)
    if detail:
        for r in sorted(log['slow'], key=lambda r: -r['ms'])[:15]:
            other = r['ms'] - r['render'] - r['hold']
            print(f"  slow at {r['at']:7.1f} s {r['scene']:8} {r['ms']:4.0f} ms: render {r['render']:.0f} (gpu wait {r['gpuwait']:.0f}), "
                  f"shaders {r['shaders']:.0f} in {r['shader_ms']:.0f} ms, elsewhere {max(0, other):.0f}, files {r.get('disk_ms', 0):.0f}")
        for t in log['threads'][-1:]:
            print('  threads:', ', '.join(f'{k} {v:.0f}%' for k, v in t.items() if k not in ('at', 'count')))


def main():
    args = [a for a in sys.argv[1:] if a != '--detail']
    if not args:
        sys.exit(__doc__)
    for a in args:
        p = Path(a)
        for f in sorted(p.glob('perf-*.txt')) if p.is_dir() else [p]:
            show(f.name, parse(f.read_text(encoding='utf-8', errors='replace')), '--detail' in sys.argv)


if __name__ == '__main__':
    main()
