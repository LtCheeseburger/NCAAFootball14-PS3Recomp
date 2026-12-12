"""Compare an rsxcap frame (ours) with an extracted RenderDoc capture of RPCS3.

    python tools/rpcs3ref/diff_passes.py <rsxcap frame dir> <rdc _x dir> [out dir]

<rsxcap frame dir> is one batch folder (holding manifest.txt; an F12 capture's
frame_NNN/frame_KK). Both sides are reduced to passes: runs of draws to one
colour target. The pass sequences are aligned on (target size, draw count) and
then on the draws' index/vertex counts, which the two renderers share because
both replay the same guest command stream. Reported per aligned pass: draw
counts and the first draw whose count differs. Images: each of our render
targets is saved once per batch (its final state), so it is compared with the
RPCS3 image of the LAST aligned pass that wrote it, and the backbuffer with
RPCS3's last pass. Writes side_by_side_*.png (ours | RPCS3 | |diff| x4) and
report.txt, sorted worst image first.
"""
import difflib, glob, json, os, re, sys
import numpy as np
from PIL import Image

def our_passes(frame_dir):
    passes, cur = [], None
    for line in open(os.path.join(frame_dir, 'manifest.txt')):
        m = re.match(r'op(\d+) DRAW\s+rt=0x([0-9A-F]+).*? vp=\d+,\d+,(\d+)x(\d+).*? n=(\d+)', line)
        if not m: continue
        rt = int(m.group(2), 16); n = int(m.group(5))
        if cur is None or cur['rt'] != rt:
            cur = {'rt': rt, 'w': int(m.group(3)), 'h': int(m.group(4)), 'n': []}
            passes.append(cur)
        cur['n'].append(n)
    return passes

def their_passes(x_dir):
    d = json.load(open(os.path.join(x_dir, 'passes.json')))
    out = []
    for p in d['passes']:
        out.append({'rt': p['rt'], 'w': p['w'], 'h': p['h'], 'png': p.get('png'),
                    'n': [d['draws'][i]['n'] for i in p['draws']]})
    return out

def load(path, size=None):
    im = Image.open(path).convert('RGB')
    if size and im.size != size: im = im.resize(size, Image.BILINEAR)
    return np.asarray(im, np.float32)

def main():
    ours_dir, x_dir = sys.argv[1], sys.argv[2]
    out = sys.argv[3] if len(sys.argv) > 3 else os.path.join(ours_dir, 'vs_rpcs3')
    os.makedirs(out, exist_ok=True)
    A, B = our_passes(ours_dir), their_passes(x_dir)
    sig = lambda p: (len(p['n']) > 0, tuple(p['n'][:8]))
    sm = difflib.SequenceMatcher(None, [sig(p) for p in A], [sig(p) for p in B], autojunk=False)
    rep = ['ours: %d passes / %d draws   rpcs3: %d passes / %d draws' %
           (len(A), sum(len(p['n']) for p in A), len(B), sum(len(p['n']) for p in B)), '']
    pair = {}
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        rep.append('%-7s ours[%d:%d] rpcs3[%d:%d]' % (tag, i1, i2, j1, j2))
        if tag in ('equal', 'replace'):
            for k in range(min(i2 - i1, j2 - j1)):
                a, b = A[i1 + k], B[j1 + k]; pair[i1 + k] = j1 + k
                first = next((q for q, (x, y) in enumerate(zip(a['n'], b['n'])) if x != y), None)
                if first is not None or len(a['n']) != len(b['n']):
                    rep.append('   pass %d (rt 0x%08X %dx%d, %d draws) ~ rpcs3 pass %d (%dx%d, %d draws): first differing draw %s'
                               % (i1 + k, a['rt'], a['w'], a['h'], len(a['n']), j1 + k, b['w'], b['h'], len(b['n']), first))
    # last pass per our RT
    last = {}
    for i, p in enumerate(A): last[p['rt']] = i
    results = []
    for rt, i in last.items():
        j = pair.get(i)
        f = os.path.join(ours_dir, 'rt_%08X.bmp' % rt)
        if rt == 0:
            f = os.path.join(ours_dir, 'backbuffer.bmp'); j = len(B) - 1
        if j is None or not os.path.exists(f) or not B[j].get('png'): continue
        bpath = os.path.join(x_dir, B[j]['png'])
        a = load(f); b = load(bpath, (a.shape[1], a.shape[0]))
        d = np.abs(a - b); score = float(d.mean())
        sbs = np.concatenate([a, b, np.clip(d * 4, 0, 255)], 1).astype(np.uint8)
        name = 'side_by_side_%s.png' % ('backbuffer' if rt == 0 else '%08X' % rt)
        Image.fromarray(sbs).save(os.path.join(out, name))
        results.append((score, rt, i, j, name))
    rep.append('')
    rep.append('image differences (mean |ours - rpcs3| per channel, 0..255), worst first:')
    for score, rt, i, j, name in sorted(results, reverse=True):
        rep.append('  %6.2f  rt 0x%08X  ours pass %d vs rpcs3 pass %d  %s' % (score, rt, i, j, name))
    open(os.path.join(out, 'report.txt'), 'w').write('\n'.join(rep) + '\n')
    print('\n'.join(rep))

if __name__ == '__main__':
    main()
