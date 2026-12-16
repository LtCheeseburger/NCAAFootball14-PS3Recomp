"""Frame-time statistics from a FRAME_LOG csv (patches 0051, 0053).

  python tools/frame_stats.py frames.csv [--marks marks.csv] [--json out.json]

marks.csv holds `time_ms,name` lines on the same clock (QueryPerformanceCounter);
each mark starts a section that runs to the next one. 1% and 0.1% lows are the
mean FPS of the slowest 1% / 0.1% of frames.
"""
import argparse, csv, json, statistics as st

p = argparse.ArgumentParser(); p.add_argument('csv'); p.add_argument('--marks'); p.add_argument('--json')
p.add_argument('--group', action='store_true', help='merge marks that differ only in a trailing number')
a = p.parse_args()
rows = [{k: float(v) for k, v in r.items()} for r in csv.DictReader(open(a.csv)) if r['compile_ms'] not in (None, '')]
marks = [(float(t), n.strip()) for t, n in csv.reader(open(a.marks))] if a.marks else []

def stats(f):
    """f: list of (frame time ms, row)"""
    d = sorted((x[0] for x in f), reverse=True); n = len(d)
    low = lambda q: 1000 / st.mean(d[:max(1, int(n * q))])
    pct = lambda q: d[min(n - 1, int(n * (1 - q)))]
    m = lambda k: st.mean(x[1][k] for x in f)
    return {'frames': n, 'seconds': round(sum(d) / 1e3, 1), 'avg_fps': round(1000 * n / sum(d), 1), 'median_fps': round(1000 / st.median(d), 1),
            'low1': round(low(.01), 1), 'low01': round(low(.001), 1), 'p50_ms': round(pct(.5), 1), 'p95_ms': round(pct(.95), 1), 'p99_ms': round(pct(.99), 1), 'max_ms': round(d[0], 1),
            'render_ms': round(m('render'), 2), 'gpuwait_ms': round(m('gpuwait') + m('nextwait'), 2), 'present_ms': round(m('present'), 2), **{k + '_ms': round(m(k), 2) for k in ('gpu', 'draw', 'vtx') if k in f[0][1]},
            'draws': round(m('draws')), 'batches': round(m('batches'), 1), 'compiles': int(sum(x[1]['compiles'] for x in f)), 'compile_ms': round(sum(x[1]['compile_ms'] for x in f), 1)}

fr = [(b['t'] - c['t'], b) for c, b in zip(rows, rows[1:])]
out = {'all': stats(fr)}; groups = {}
for i, (t, n) in enumerate(marks):
    end = marks[i + 1][0] if i + 1 < len(marks) else float('inf')
    groups.setdefault(n.rstrip('0123456789') if a.group else n, []).extend(x for x in fr if t <= x[1]['t'] < end)
out.update({n: stats(f) for n, f in groups.items() if len(f) > 5})
cols = list(out['all']); print('%-22s' % 'section', ' '.join('%9s' % c[:9] for c in cols))
for n, s in out.items(): print('%-22s' % n, ' '.join('%9s' % s[c] for c in cols))
if a.json: json.dump(out, open(a.json, 'w'), indent=1)
