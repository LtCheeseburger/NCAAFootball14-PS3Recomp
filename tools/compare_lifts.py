"""Compare two PPU lifts function by function, whatever file each function landed in.

Usage: python -I tools/compare_lifts.py <old ppu dir> <new ppu dir> [--end 0x16D9F00]

Only functions below --end count. Lines added by tools/ppu_hotfix.py are ignored on both
sides. Exit code 0: every function present in one lift is present and equal in the other.
"""
import argparse, glob, hashlib, os, re, sys, time
from concurrent.futures import ProcessPoolExecutor

HEAD = re.compile(rb'^(?:__attribute__\(\(\w+\)\) )?void (func_([0-9A-F]{8})\w*)\(ppu_context\* ctx\) \{')


def scan(job):
    path, end = job
    found, name, h, hot = {}, None, None, False
    with open(path, 'rb') as f:
        for line in f:
            if name is None:
                m = HEAD.match(line)
                if m and int(m.group(2), 16) < end:
                    name, h, hot = m.group(1).decode(), hashlib.blake2b(digest_size=16), False
            if name is not None:
                if b'ncaa14-hotfix' in line:
                    hot = True
                h.update(line.rstrip(b'\r\n') + b'\n')
                if line.startswith(b'}'):
                    found[name] = (h.hexdigest(), hot)
                    name = None
    return found


def load(folder, end, pool):
    files = sorted(glob.glob(os.path.join(folder, 'ppu_recomp*.cpp')))
    if not files:
        sys.exit(f'no lifted sources in {folder}')
    out = {}
    for part in pool.map(scan, [(p, end) for p in files]):
        out.update(part)
    return out, sum(os.path.getsize(p) for p in files), len(files)


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('old'); ap.add_argument('new')
    ap.add_argument('--end', type=lambda x: int(x, 0), default=0x16D9F00)
    a = ap.parse_args()
    t0 = time.time()
    with ProcessPoolExecutor(8) as pool:
        old, old_size, old_files = load(a.old, a.end, pool)
        new, new_size, new_files = load(a.new, a.end, pool)
    hot = {n for n in old.keys() & new.keys() if old[n][1] or new[n][1]}
    differ = sorted(n for n in old.keys() & new.keys() if old[n][0] != new[n][0] and n not in hot)
    gone, added = sorted(old.keys() - new.keys()), sorted(new.keys() - old.keys())
    print(f'old: {len(old):,} functions below {a.end:08X}, {old_size / 1e9:.2f} GB in {old_files} files')
    print(f'new: {len(new):,} functions below {a.end:08X}, {new_size / 1e9:.2f} GB in {new_files} files')
    print(f'equal {len(old.keys() & new.keys()) - len(differ) - len(hot):,}, different {len(differ)}, '
          f'missing {len(gone)}, added {len(added)}, hotfixed and skipped {len(hot)}  ({time.time() - t0:.0f} s)')
    for label, names in (('different', differ), ('missing', gone), ('added', added)):
        if names:
            print(f'{label}:', ' '.join(names[:40]))
    sys.exit(1 if differ or gone or added else 0)
