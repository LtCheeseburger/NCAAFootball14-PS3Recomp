#!/usr/bin/env python3
"""Check the camera, sun and stadium shadow map that the renderer reads out of a frame (libs/video/rsx_light.h).

  set RSX_LIGHT_DUMP=folder        (or folder,first,every,count) and run rsx_replay or the game
  python tools/check_light.py folder/light_0000.bin [more ...] [--pictures folder]

World positions are rebuilt from the scene's depth. If the camera is right, the field is a flat plane at y = 0 and its
yard lines are 5 yards apart, whatever the camera does. If the sun is right, the stadium's shadow map laid on the field
matches the dark and light parts of the turf in the picture. Needs numpy; pictures need Pillow.
"""
import argparse, os, struct, sys
import numpy as np

LAMPS = 1024
LIGHT = struct.Struct('<2i16f4f3ff3f6fi')


def load(path):
    b = open(path, 'rb').read()
    magic, size, planes, scene = struct.unpack_from('<4I', b)
    if magic != 0x3154474C or size != LIGHT.size + LAMPS * 28:
        raise SystemExit(f'{path}: not a dump of this version')
    v = LIGHT.unpack_from(b, 16)
    d = dict(camera=v[0], has_sun=v[1], world=np.array(v[2:18]).reshape(4, 4), lens=v[18:22], sun=np.array(v[22:25]),
             night=v[25], color=np.array(v[26:29]), day=v[29], level=v[30], lamp_color=v[32:35], lamps=v[35], scene=scene)
    at = 16 + LIGHT.size
    f = np.frombuffer(b, '<f4', LAMPS * 7, at)
    d['lamp'] = f[:LAMPS * 4].reshape(-1, 4)[:d['lamps']]
    d['lamp_out'] = f[LAMPS * 4:].reshape(-1, 3)[:d['lamps']]
    at = 16 + size
    out = []
    for _ in range(planes):
        w, h, n = struct.unpack_from('<3I', b, at)
        at += 12
        out.append(np.frombuffer(b, {4: '<f4', 8: '<f2'}[n], w * h * n // (4 if n == 4 else 2), at).reshape(h, w, -1) if w else None)
        at += w * h * n
    d['depth'] = out[0][..., 0] if out[0] is not None else None
    d['color_'] = out[1][..., :3].astype(np.float32) if out[1] is not None else None
    d['map'] = np.frombuffer(out[2].tobytes(), np.uint8).reshape(512, 512, 4)[..., 0] / 255.0 if out[2] is not None else None
    return d


def positions(d):
    """World position of every pixel: along the camera's own axes, at the distance the depth stands for."""
    z = d['depth']
    h, w = z.shape
    k, c, lx, ly = d['lens']
    away = c / (k + 1 - 2 * z)
    y, x = np.mgrid[0:h, 0:w]
    nx, ny = (x + 0.5) / w * 2 - 1, 1 - (y + 0.5) / h * 2
    m = d['world']
    return ((nx / lx * away)[..., None] * m[0, :3] + (ny / ly * away)[..., None] * m[1, :3]
            - away[..., None] * m[2, :3] + m[3, :3])


def flat(d, p):
    """Of the pixels over the field, how many lie on it, and the plane through those."""
    on = (np.abs(p[..., 0]) < 26) & (np.abs(p[..., 2]) < 59) & (d['depth'] < 0.9999999) & (np.abs(p[..., 1]) < 1.0)
    n = int(on.sum())
    if n < 3000:
        return None
    q = p[on]
    near = np.abs(q[:, 1]) < 0.25
    if near.sum() < 3000:
        return None
    a = np.c_[q[near][:, 0], q[near][:, 2], np.ones(near.sum())]
    fit = np.linalg.lstsq(a, q[near][:, 1], rcond=None)[0]
    rms = float(np.sqrt(np.mean((a @ fit - q[near][:, 1]) ** 2)))
    return dict(pixels=n, share=float(near.mean()), tilt=float(np.degrees(np.arctan(np.hypot(fit[0], fit[1])))), height=float(fit[2]), rms=rms)


def lines(d, p):
    """The spacing of the bright lines across the field: turf brightness by place along it, folded."""
    lum = d['color_'] @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    away = np.linalg.norm(p - d['world'][3, :3], axis=-1)
    on = (np.abs(p[..., 0]) < 24) & (np.abs(p[..., 2]) < 49) & (np.abs(p[..., 1]) < 0.25) & (d['depth'] < 0.9999999) & (away < 130 * max(1.0, d['lens'][2]))
    if on.sum() < 3000:
        return None
    z, v, step = p[..., 2][on], lum[on], 0.1
    i = np.floor((z + 50) / step).astype(int)
    n = np.bincount(i, minlength=1000)
    # The middle value of each place, so that players and logos do not count
    order = np.lexsort((v, i))
    first = np.r_[0, np.cumsum(n)[:-1]]
    prof = np.full(1000, np.nan)
    ok = n >= 12
    prof[ok] = v[order][(first + n // 2)[ok]]
    x = np.arange(1000)
    have = np.isfinite(prof)
    if have.sum() < 150:
        return None
    full = np.interp(x, x[have], prof[have])
    base = np.array([np.median(full[max(0, k - 20):k + 21]) for k in x])
    r = np.where(have, np.clip(full / np.maximum(base, 1e-6) - 1, 0, 0.6), 0)
    pos = x * step - 50 + step / 2
    span = pos[have].max() - pos[have].min()
    if span < 30:       # a few lines do not give a spacing
        return None
    best = max(((abs(np.sum(r * np.exp(2j * np.pi * pos / q))), q) for q in np.arange(3.5, 6.5, 0.002)))
    s = np.sum(r * np.exp(2j * np.pi * pos / 5))
    return dict(period=float(best[1]), offset=float((np.angle(s) / (2 * np.pi) * 5)), strength=float(best[0] / max(r.sum(), 1e-9)), span=float(span))


def ground_light(d, p):
    """The stadium's shadow map at each position: along the sun's light down to the field."""
    s = -d['sun'][[0, 2]] / d['sun'][1]
    g = p[..., [0, 2]] + p[..., 1:2] * s
    u, v = g[..., 0] / 100 + 0.5, g[..., 1] / 200 + 0.5
    inside = (u > 0) & (u < 1) & (v > 0) & (v < 1)
    m = d['map']
    return np.where(inside, m[np.clip((v * 512).astype(int), 0, 511), np.clip((u * 512).astype(int), 0, 511)], np.nan)


def shadow(d, p):
    """Turf brightness where the map says sunlit and where it says shaded."""
    if d['map'] is None or not d['has_sun']:
        return None
    g = ground_light(d, p)
    lum = d['color_'] @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    on = (np.abs(p[..., 0]) < 26) & (np.abs(p[..., 2]) < 59) & (np.abs(p[..., 1]) < 0.25)
    lit, dark = on & (g > 0.95), on & (g < 0.05)
    if lit.sum() < 500 or dark.sum() < 500:
        return dict(lit=int(lit.sum()), dark=int(dark.sum()))
    a, b = np.median(lum[lit]), np.median(lum[dark])
    cut = np.sqrt(a * b)
    agree = (np.sum(lum[lit] > cut) + np.sum(lum[dark] <= cut)) / (lit.sum() + dark.sum())
    return dict(lit=int(lit.sum()), dark=int(dark.sum()), ratio=float(a / b), agree=float(agree))


def pictures(d, p, name):
    from PIL import Image
    col = np.clip(d['color_'] / max(np.percentile(d['color_'], 98), 1e-6), 0, 1) ** (1 / 2.2)
    grid = np.zeros((1240, 560, 3), np.float32)
    on = (np.abs(p[..., 1]) < 0.3) & (np.abs(p[..., 0]) < 28) & (np.abs(p[..., 2]) < 62)
    grid[((p[..., 2][on] + 62) * 10).astype(int), ((p[..., 0][on] + 28) * 10).astype(int)] = col[on]
    both = [grid]
    if d['map'] is not None:
        z, x = np.mgrid[0:1240, 0:560]
        q = np.stack([x / 10 - 28, 0 * x, z / 10 - 62], -1)
        both.append(np.repeat(np.nan_to_num(ground_light(d, q))[..., None], 3, -1).astype(np.float32))
    im = np.concatenate([np.rot90(a) for a in both], 0)
    Image.fromarray((im * 255).astype(np.uint8)).save(name)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('dump', nargs='+')
    ap.add_argument('--pictures')
    a = ap.parse_args()
    for path in a.dump:
        d = load(path)
        print(f"{path}\n  scene {d['scene']}: camera {'found' if d['camera'] else 'NOT found'}"
              f" at {np.round(d['world'][3, :3], 2)}, lens {d['lens'][2]:.3f}; sun {np.round(d['sun'], 3) if d['has_sun'] else 'NOT found'},"
              f" night {d['night']:.3f}, sun left {d['day']:.2f}; {d['lamps']} lamps at {d['level']:.2f}; shadow map {'read' if d['map'] is not None else 'not read'}")
        if not d['camera'] or d['depth'] is None:
            continue
        p = positions(d)
        for what, r in (('field', flat(d, p)), ('lines', lines(d, p)), ('shadow', shadow(d, p))):
            print(f'  {what:6}', ', '.join(f'{k} {v:.4g}' if isinstance(v, float) else f'{k} {v}' for k, v in r.items()) if r else 'too little of it in view')
        if a.pictures:
            pictures(d, p, os.path.join(a.pictures, os.path.basename(os.path.dirname(path)) + '_' + os.path.basename(path)[:-4] + '.png'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
