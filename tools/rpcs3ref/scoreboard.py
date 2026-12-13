"""Summarize a scoreboard run and compare it with the baseline.

    python scoreboard.py <run dir> [baseline summary.json]

<run dir> holds one folder per scene (S1_main_menu, ...) with diff/report.txt from
diff_passes.py and, optionally, draws/report.txt from diff_draws.py. Writes
<run dir>/summary.md and summary.json. The backbuffer number is the image diff of
the last aligned pass (the composite to the display). With a baseline, prints and
records every scene whose backbuffer diff rose by more than 0.25.
"""
import json, os, re, sys

BAR_MEAN = 2.0


def scene_result(d):
    r = {'scene': os.path.basename(d), 'backbuffer': None, 'worst_passes': [], 'worst_draws': [], 'status': 'missing'}
    rep = os.path.join(d, 'diff', 'report.txt')
    if not os.path.exists(rep):
        note = os.path.join(d, 'status.txt')
        if os.path.exists(note): r['status'] = open(note).read().strip()
        return r
    rows = []
    for line in open(rep):
        m = re.match(r'\s+([\d.]+)\s+ours pass (\d+) \((\d+)x(\d+)', line)
        if m: rows.append((float(m.group(1)), int(m.group(2)), '%sx%s' % (m.group(3), m.group(4))))
        m = re.match(r'\s+([\d.]+)\s+rt 0x([0-9A-F]+)\s+ours pass (\d+)', line)  # rsxcap-form report
        if m:
            rows.append((float(m.group(1)), int(m.group(3)), 'rt %s' % m.group(2)))
            if int(m.group(2), 16) == 0: r['backbuffer'] = float(m.group(1))
    if rows:
        if r['backbuffer'] is None: r['backbuffer'] = max(rows, key=lambda x: x[1])[0]
        r['worst_passes'] = sorted(rows, reverse=True)[:5]
    dr = os.path.join(d, 'draws', 'report.txt')
    if os.path.exists(dr):
        for line in open(dr):
            m = re.match(r'\s+(\d+)\s+([\d.]+)\s+(\d+)\s+(\d+)', line)
            if m: r['worst_draws'].append((int(m.group(1)), float(m.group(2)), int(m.group(3)), int(m.group(4))))
        r['worst_draws'] = r['worst_draws'][:5]
    bad_draw = any(e > 20 and max(a, b) > 500 for _, e, a, b in r['worst_draws'])
    r['status'] = 'pass' if r['backbuffer'] is not None and r['backbuffer'] <= BAR_MEAN and not bad_draw else 'fail'
    return r


def main():
    run = sys.argv[1]
    base = json.load(open(sys.argv[2])) if len(sys.argv) > 2 and os.path.exists(sys.argv[2]) else None
    res = [scene_result(os.path.join(run, s)) for s in sorted(os.listdir(run)) if re.match(r'S\d_', s) and os.path.isdir(os.path.join(run, s))]
    bmap = {x['scene']: x for x in (base or {}).get('scenes', [])}
    regress = []
    md = ['# Scoreboard %s' % os.path.basename(run.rstrip('/\\')), '',
          'Bar: backbuffer mean diff <= %.1f and no draw with error > 20 over > 500 px.' % BAR_MEAN, '',
          '| Scene | Backbuffer | Baseline | Status | Worst passes (diff, pass, size) | Worst draws (draw, err, ours px, rpcs3 px) |',
          '|---|---|---|---|---|---|']
    for r in res:
        b = bmap.get(r['scene'], {}).get('backbuffer')
        if r['backbuffer'] is not None and b is not None and r['backbuffer'] > b + 0.25:
            regress.append('%s: %.2f -> %.2f' % (r['scene'], b, r['backbuffer']))
        fmt = lambda v: '-' if v is None else '%.2f' % v
        md.append('| %s | %s | %s | %s | %s | %s |' % (
            r['scene'], fmt(r['backbuffer']), fmt(b), r['status'],
            '; '.join('%.2f p%d %s' % w for w in r['worst_passes']) or '-',
            '; '.join('d%d %.1f %d/%d' % w for w in r['worst_draws']) or '-'))
    md += ['', '## Regressions vs baseline', ''] + (['- ' + x for x in regress] or ['none'])
    open(os.path.join(run, 'summary.md'), 'w').write('\n'.join(md) + '\n')
    json.dump({'scenes': res, 'regressions': regress}, open(os.path.join(run, 'summary.json'), 'w'), indent=1)
    print('\n'.join(md))
    return 1 if regress else 0


if __name__ == '__main__':
    sys.exit(main())
