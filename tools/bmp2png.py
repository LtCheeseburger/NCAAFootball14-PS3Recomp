"""Convert 24-bit BMP frame dumps to PNG (no third-party deps) and print simple stats.
Usage: python -I tools/bmp2png.py <dir> [--png]"""
import sys, os, struct, zlib, glob

def read_bmp(p):
    b = open(p, 'rb').read()
    off, = struct.unpack('<I', b[10:14]); w, h = struct.unpack('<ii', b[18:26]); bpp, = struct.unpack('<H', b[28:30])
    assert bpp == 24, bpp
    pad = (w * 3 + 3) & ~3; rows = []
    for y in range(abs(h)):
        r = b[off + y * pad: off + y * pad + w * 3]
        rows.append(bytes(r[i + 2 - (i % 3) * 2 + (i % 3) - (i % 3)] for i in range(0)) or r)  # placeholder, replaced below
    if h > 0: rows.reverse()
    return w, abs(h), rows

def to_rgb(row):
    a = bytearray(row)
    a[0::3], a[2::3] = row[2::3], row[0::3]   # BGR -> RGB
    return bytes(a)

def write_png(p, w, h, rows):
    raw = b''.join(b'\x00' + to_rgb(r) for r in rows)
    def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    open(p, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
                        + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))

d = sys.argv[1]; png = '--png' in sys.argv
for p in sorted(glob.glob(os.path.join(d, '*.bmp'))):
    w, h, rows = read_bmp(p)
    flat = b''.join(rows); n = w * h
    nonblack = sum(1 for i in range(0, len(flat), 3 * 97) if flat[i] | flat[i + 1] | flat[i + 2]) * 97 / n
    mean = [sum(flat[c::3 * 97]) / (n / 97) for c in (2, 1, 0)]
    print(f'{os.path.basename(p)} {w}x{h} nonblack~{nonblack:.2%} meanRGB=({mean[0]:.0f},{mean[1]:.0f},{mean[2]:.0f})')
    if png:
        write_png(p[:-4] + '.png', w, h, rows)
