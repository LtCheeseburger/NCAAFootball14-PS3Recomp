#!/usr/bin/env python3
"""Lay the ray traced shadows (tools/raytest) over the game's own in one recorded frame.

  python tools/raytest/compare.py light_0000.bin mask.bin out.png

light_0000.bin comes from RSX_LIGHT_DUMP, mask.bin from raytest: 0 the stadium blocks the sun, 1 something that moves does,
2 sky, 3 lit. Prints how often the two agree on the field, for the stadium's shadow and for the players', and writes a picture:
the game's frame, the rays' shadows, and the difference."""
import os, sys
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import check_light as light


def main():
    d = light.load(sys.argv[1]); p = light.positions(d)
    with open(sys.argv[2], 'rb') as f:
        w, h = np.fromfile(f, '<u4', 2); mask = np.fromfile(f, 'u1').reshape(h, w)
    assert p.shape[:2] == mask.shape, (p.shape, mask.shape)
    field = (np.abs(p[..., 1]) < 0.1) & (np.abs(p[..., 0]) < 26.6) & (np.abs(p[..., 2]) < 60) & (mask != 2)
    out = {'field pixels': int(field.sum())}
    if d['map'] is not None:
        own = light.ground_light(d, p); sure = field & (mask != 1) & ((own < 0.1) | (own > 0.9)); dark = own < 0.5
        ray = mask == 0; both = sure & dark & ray; either = sure & (dark | ray)
        out['stadium'] = {'compared': int(sure.sum()), 'game dark': int((sure & dark).sum()), 'rays dark': int((sure & ray).sum()),
                          'agree %': round(100 * float((dark == ray)[sure].mean()), 2), 'overlap %': round(100 * both.sum() / max(1, either.sum()), 2)}
    rgb = np.clip(d['color_'], 0, None); lum = rgb @ np.array([0.2126, 0.7152, 0.0722])
    out['moving, share of the field'] = round(float((field & (mask == 1)).sum() / max(1, field.sum())), 4)
    # Players' shadows: the turf just inside against just outside the rays' edge, and where that contrast is greatest when the
    # rays' shadow is slid about. A shadow that lines up has its greatest contrast at no shift.
    m = field & (mask == 1); lit = field & (mask == 3)
    if m.sum() > 500:
        best = []; l = np.log(np.maximum(lum, 1e-4))
        for dy in range(-12, 13, 2):
            for dx in range(-12, 13, 2):
                s = np.roll(m, (dy, dx), (0, 1)) & field; o = np.roll(m, (dy * 1 + 16, dx), (0, 1)) | np.roll(m, (dy - 16, dx), (0, 1)) | np.roll(m, (dy, dx + 16), (0, 1)) | np.roll(m, (dy, dx - 16), (0, 1))
                o &= field & ~s & (mask != 0); best.append((float(l[s].mean() - l[o].mean()), dx, dy))
        best.sort(); here = [b for b in best if b[1] == 0 and b[2] == 0][0]
        out['players'] = {'turf in their rays, brightness': round(float(np.exp(here[0])), 3), 'greatest contrast at shift (pixels)': best[0][1:], 'there': round(float(np.exp(best[0][0])), 3)}
    print(out)
    a = np.clip(rgb / (rgb + 0.35 * np.median(lum[lum > 0]) + 1e-6) * 1.15, 0, 1) ** (1 / 1.6)
    b = a.copy(); b[mask == 0] = b[mask == 0] * 0.25 + np.array([0.1, 0.25, 0.75]) * 0.75; b[mask == 1] = b[mask == 1] * 0.25 + np.array([0.9, 0.35, 0.1]) * 0.75
    Image.fromarray((np.concatenate([a, b], 0) * 255).astype('u1')).save(sys.argv[3])


main()
