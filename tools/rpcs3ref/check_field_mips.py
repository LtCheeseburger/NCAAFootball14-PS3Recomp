"""Check every mip of the field texture in .rrc captures against the level above it.

    python tools/rpcs3ref/check_field_mips.py [--png <dir>] <capture.rrc> ...

NCAA 14 renders its 1024x2048 field as a render-target mip chain, reads the
levels back in 256-row tiles and BC1-encodes them on the SPUs. A tile read from
the wrong surface leaves one band of one level unrelated to its neighbours, so
each 16-row slice of level k is compared with the 2x2 box average of level k-1.
Exits 1 if a slice of levels 1-3 is off by more than 16/255. Levels 4 and 5 are
printed only: there a 4x4 BC1 block spans whole yard lines and logos, and the
encoder alone reaches 22.
"""
import argparse, os, sys
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rrc

SIZE, W, H, LIMIT, JUDGED = 1398016, 1024, 2048, 16.0, 3

def level(b, k):
    off = sum((W >> i) * (H >> i) // 2 for i in range(k))
    n = (W >> k) * (H >> k) // 2
    return np.asarray(Image.frombytes('RGBA', (W >> k, H >> k), b[off:off + n], 'bcn', 1).convert('RGB')).astype(float)

ap = argparse.ArgumentParser(); ap.add_argument('--png'); ap.add_argument('captures', nargs='+')
a = ap.parse_args(); bad = seen = 0
for path in a.captures:
    for j, (b, _) in enumerate(rrc.load(path)['data']):
        if len(b) != SIZE: continue
        seen += 1; lv = [level(b, k) for k in range(6)]; worst = []
        for k in range(1, 6):
            p = lv[k - 1]; box = (p[::2, ::2] + p[1::2, ::2] + p[::2, 1::2] + p[1::2, 1::2]) / 4
            s = 16 >> (k - 1) or 1
            err = np.abs(box - lv[k]).mean((1, 2)).reshape(-1, s).mean(1)
            worst.append(err.max()); rows = np.flatnonzero(err > LIMIT)
            if len(rows) and k <= JUDGED: print(f'  level {k}: rows {rows[0]*s}-{(rows[-1]+1)*s-1} do not match level {k-1}')
        ok = max(worst[:JUDGED]) <= LIMIT; bad += not ok
        print(('ok  ' if ok else 'BAD ') + path, 'worst slice error per level', ' '.join(f'{w:.1f}' for w in worst))
        if a.png:
            os.makedirs(a.png, exist_ok=True); im = Image.new('RGB', (1536, 1024))
            for k in range(3): im.paste(Image.fromarray(lv[k].astype('uint8')).resize((512, 1024)), (512 * k, 0))
            im.save(os.path.join(a.png, f'field_{seen:03d}.png'))
if not seen: sys.exit('no field texture in these captures')
sys.exit(bool(bad))
