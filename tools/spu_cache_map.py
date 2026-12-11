"""Parse RPCS3 SPU cache files (spu-*-v1-*.dat) and locate each cached SPU block
in a PPU ELF (or any blob). Read-only.

Record format (RPCS3 spu_cache): be32 size_words, be32 ls_addr, then size_words
big-endian instruction words.

Usage: python -I tools/spu_cache_map.py <out.json> <haystack> <cache.dat> [cache.dat ...]
"""
import sys, struct, json, hashlib, collections

def parse(path):
    b = open(path, 'rb').read(); i = 0; recs = []
    while i + 8 <= len(b):
        n, addr = struct.unpack('>II', b[i:i + 8])
        if n == 0 or i + 8 + n * 4 > len(b) or addr >= 0x40000:
            raise ValueError(f'{path}: bad record at {i:#x} (n={n}, addr={addr:#x})')
        recs.append((addr, b[i + 8:i + 8 + n * 4])); i += 8 + n * 4
    return recs

out_p, hay_p, caches = sys.argv[1], sys.argv[2], sys.argv[3:]
hay = open(hay_p, 'rb').read()
blocks = {}
for c in caches:
    for addr, data in parse(c):
        blocks.setdefault(hashlib.sha1(data).hexdigest(), (addr, data, c))

found, missing = [], []
for h, (addr, data, src) in blocks.items():
    # search with a 32-byte probe from the block (whole block may straddle relocated words)
    probe = data[:32] if len(data) >= 32 else data
    off = hay.find(probe)   # first match; blocks < 8 words can false-match, filter downstream
    rec = {'ls_addr': addr, 'words': len(data) // 4, 'sha1': h}
    if off >= 0:
        rec['file_off'] = off
        rec['image_base_guess'] = off - addr   # file offset where LS address 0 would sit
        found.append(rec)
    else:
        missing.append(rec)

bases = collections.Counter(r['image_base_guess'] for r in found)
json.dump({'blocks': len(blocks), 'found': found, 'missing': missing,
           'bases': bases.most_common()}, open(out_p, 'w'), indent=1)
tw = sum(len(d) // 4 for _, d, _ in blocks.values())
fw = sum(r['words'] for r in found)
print(f'unique blocks {len(blocks)} ({tw} words); found in haystack {len(found)} ({fw} words); missing {len(missing)}')
print('LS-0 base guesses (file offset: blocks):')
for base, n in bases.most_common(15):
    print(f'  {base:#010x}: {n}')
ls = collections.Counter((r['ls_addr'] >> 12) for r in missing)
print('missing blocks by LS 4K page:', sorted(ls.items())[:40])
