"""Rank the draws of one pass by how much each one disagrees with RPCS3.

    python diff_draws.py <ours _x dir> <rpcs3 _x dir> <pass> <out dir> [top] [rpcs3 pass]

<rpcs3 pass> defaults to <pass>; give it when diff_passes.py aligned our pass with a
different RPCS3 pass index (one side has an extra pass before it).

Both sides come from extract_rdc.py with RDREF_DRAWS=<pass>: pass_NNN/dDDDD.png is
the colour target after each draw. Draw k is judged only where draw k changed
pixels on either side, so error from earlier draws doesn't count against it:
  err[k]  mean |ours_k - rpcs3_k| over the pixels draw k touched (0..255)
  cover   how many pixels it touched on each side (a draw that touches nothing on
          one side is missing or culled there).
RPCS3's images are box-filtered down to our size (its replay may run at a
resolution scale). Writes report.txt and, for the worst draws, dDDDD.png:
ours | rpcs3 | |diff| | ours-touched | rpcs3-touched.
"""
import json, os, sys
import numpy as np
from PIL import Image

ours_x, ref_x, pidx, out = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]
top = int(sys.argv[5]) if len(sys.argv) > 5 else 15
ridx = int(sys.argv[6]) if len(sys.argv) > 6 else pidx
os.makedirs(out, exist_ok=True)
od, rd_ = os.path.join(ours_x, 'pass_%03d' % pidx), os.path.join(ref_x, 'pass_%03d' % ridx)
names = sorted(f for f in os.listdir(od) if f.endswith('.png'))
rnames = sorted(f for f in os.listdir(rd_) if f.endswith('.png'))
n = min(len(names), len(rnames))
draws_o = json.load(open(os.path.join(ours_x, 'passes.json')))
draws_r = json.load(open(os.path.join(ref_x, 'passes.json')))


def meta(d, k, i=None):
    p = d['passes'][pidx if i is None else i]; r = d['draws'][p['draws'][k]]
    return 'eid %d n %d' % (r['eid'], r['n'])


def load(path, size=None):
    im = Image.open(path).convert('RGB')
    if size and im.size != size:
        im = im.resize(size, Image.BOX)
    return np.asarray(im, dtype=np.int16)


size = Image.open(os.path.join(od, names[0])).size
prev_o = prev_r = None
rows = []
for k in range(n):
    o = load(os.path.join(od, names[k]))
    r = load(os.path.join(rd_, rnames[k]), size)
    if prev_o is None:
        prev_o, prev_r = np.zeros_like(o), np.zeros_like(r)
    to = np.abs(o - prev_o).max(axis=2) > 4
    tr = np.abs(r - prev_r).max(axis=2) > 4
    m = to | tr
    d = np.abs(o - r).mean(axis=2)
    err = float(d[m].mean()) if m.any() else 0.0
    rows.append((k, err, int(to.sum()), int(tr.sum()), float(d.mean())))
    if k < 2 or err > 0:
        pass
    prev_o, prev_r = o, r
    rows[-1] += ((o, r, d, to, tr),) if False else ()

with open(os.path.join(out, 'report.txt'), 'w') as f:
    f.write('pass %d: %d draws compared (ours %d, rpcs3 %d)\n' % (pidx, n, len(names), len(rnames)))
    f.write('draw  err  ours_px  rpcs3_px  whole-image  | ours / rpcs3\n')
    for k, err, co, cr, whole in rows:
        f.write('%4d %6.1f %8d %9d %8.2f   | %s / %s\n' % (k, err, co, cr, whole, meta(draws_o, k), meta(draws_r, k, ridx)))

# weight by area so a 3-pixel sliver doesn't outrank a jersey
worst = sorted(rows, key=lambda r: -r[1] * min(1.0, max(r[2], r[3]) / 2000.0))[:top]
for k, err, co, cr, whole in worst:
    o = load(os.path.join(od, names[k])); r = load(os.path.join(rd_, rnames[k]), size)
    po = load(os.path.join(od, names[k - 1])) if k else np.zeros_like(o)
    pr = load(os.path.join(rd_, rnames[k - 1]), size) if k else np.zeros_like(r)
    to = (np.abs(o - po).max(axis=2) > 4)[..., None] * 255
    tr = (np.abs(r - pr).max(axis=2) > 4)[..., None] * 255
    d = np.clip(np.abs(o - r) * 4, 0, 255)
    strip = np.concatenate([o, r, d, np.repeat(to, 3, 2), np.repeat(tr, 3, 2)], axis=1).astype(np.uint8)
    Image.fromarray(strip).save(os.path.join(out, 'd%04d.png' % k))
print(open(os.path.join(out, 'report.txt')).read().split('\n')[0])
print('worst (draw, err, ours_px, rpcs3_px):')
for k, err, co, cr, whole in worst:
    print('  %4d %6.1f %8d %8d   %s / %s' % (k, err, co, cr, meta(draws_o, k), meta(draws_r, k, ridx)))
