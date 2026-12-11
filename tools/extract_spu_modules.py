"""Extract EA's embedded SPU modules from the NCAA 14 EBOOT (v1.02). Read-only on inputs.

Module layout in rodata (0x1933C80-0x1BB2680), found by decoding against RPCS3's SPU cache:

    "BuiltElfName\\0" record ... "<path>/<name>.elf\\0"   (name, zero padded)
    +0x00  16-byte GUID                      <- image start ("g"), 16-aligned
    +0x10  u32 entry/function offset (from g)
    +0x14  u32 image size (from g)
    +0x18  u32 bss size
    +0x1C  u32 flags: 0x80000080 = fixed load, image start at LS 0x80
                      0x80000000 = position independent (loaded anywhere)
    +0x30  code ...

Usage: python -I tools/extract_spu_modules.py <EBOOT.ELF> <outdir> [--cache-map build/analysis/spu_cache_map.json]
Writes <outdir>/<name>.bin (exactly `image size` bytes from g) and <outdir>/manifest.json.
"""
import sys, os, re, json, struct, bisect, collections, argparse

LO, HI = 0x1933C80, 0x1BB2680
TEXT_VADDR_MINUS_OFF = 0x10000          # text segment: file offset 0 -> vaddr 0x10000
FIXED, PIC = 0x80000080, 0x80000000

ap = argparse.ArgumentParser()
ap.add_argument('elf'); ap.add_argument('outdir'); ap.add_argument('--cache-map')
a = ap.parse_args()
b = open(a.elf, 'rb').read()
os.makedirs(a.outdir, exist_ok=True)

names = [(m.start() + LO, m.end() + LO) for m in re.finditer(rb'[\w\-\.\\/:]{3,200}\.elf\x00', b[LO:HI])]
# the section opens with one unnamed fixed job (no name record before it); give it a synthetic name entry
names.insert(0, (LO, LO))
blocks, keys = [], []
if a.cache_map:
    blocks = sorted((r for r in json.load(open(a.cache_map))['found'] if r['words'] >= 8), key=lambda r: r['file_off'])
    keys = [r['file_off'] for r in blocks]

mods, seen = [], collections.Counter()
for i, (s, e) in enumerate(names):
    nxt = names[i + 1][0] if i + 1 < len(names) else HI
    path = b[s:e - 1].decode(errors='replace') if e > s else '<unnamed@section-start>'
    name = re.split(r'[\\/]', path)[-1] if e > s else 'unnamed_job_0.elf'
    # scan forward (16-aligned) for a valid header; some modules carry extra records
    # (e.g. StadiumSPUVert's .ScopeTagData) between the name and the GUID
    g = (e + 15) & ~15
    found = None
    while g + 32 <= nxt:
        if b[g:g + 4] == b'\x7fELF' and b[g + 18:g + 20] == b'\x00\x17':
            found = 'elf'; break
        entry, size, bss, flags = struct.unpack('>4I', b[g + 16:g + 32])
        if flags in (FIXED, PIC) and 0x30 <= size <= nxt - g + 0x100 and entry < size:
            found = 'hdr'; break
        g += 16
    if found is None:
        g = (e + 15) & ~15
        entry = size = bss = flags = 0
    m = {'name': name, 'path': path, 'file_off': g, 'ea': g + TEXT_VADDR_MINUS_OFF}
    if found == 'elf':
        # a real SPU ELF: size = furthest segment/section end
        phoff, = struct.unpack('>I', b[g + 28:g + 32]); phnum, = struct.unpack('>H', b[g + 44:g + 46])
        shoff, = struct.unpack('>I', b[g + 32:g + 36]); shnum, = struct.unpack('>H', b[g + 48:g + 50])
        end = max([shoff + shnum * 40] + [struct.unpack('>I', b[g + phoff + k * 32 + 4:g + phoff + k * 32 + 8])[0]
                   + struct.unpack('>I', b[g + phoff + k * 32 + 16:g + phoff + k * 32 + 20])[0] for k in range(phnum)])
        m.update(kind='elf', size=end, status='ok', entry=f'{struct.unpack(">I", b[g + 24:g + 28])[0]:#x}')
        seen[name] += 1
        fn = (name if seen[name] == 1 else f'{name}.{seen[name]}')
        open(os.path.join(a.outdir, fn), 'wb').write(b[g:g + end]); m['file'] = fn
        found = 'done'
    if found == 'done':
        pass
    elif found is None:
        m['status'] = 'no-code (string-table entry)'
    else:
        m.update(guid=b[g:g + 16].hex(), entry_off=entry, size=size, bss=bss, flags=f'{flags:#010x}')
        m['kind'] = 'fixed' if flags == FIXED else 'pic'
        m['ls_base'] = 0x80 if flags == FIXED else None
        m['code_start_off'] = 0x30
        m['status'] = 'ok'
        seen[name] += 1
        fn = name if seen[name] == 1 else f'{name}.{seen[name]}'
        open(os.path.join(a.outdir, fn.replace('.elf', '.bin')), 'wb').write(b[g:g + size])
        m['file'] = fn.replace('.elf', '.bin')
    # cross-check with RPCS3: every executed block must lie inside [g, g+size); fixed images must sit at LS 0x80
    if blocks:
        lo_i, hi_i = bisect.bisect_left(keys, g), bisect.bisect_left(keys, nxt)
        exe = blocks[lo_i:hi_i]
        if exe:
            lsg = collections.Counter(g - (r['file_off'] - r['ls_addr']) for r in exe)
            m['rpcs3_blocks'] = len(exe)
            m['rpcs3_inside'] = sum(1 for r in exe if r['file_off'] + r['words'] * 4 <= g + m.get('size', 0))
            m['rpcs3_ls_dominant'] = lsg.most_common(1)[0][0]   # LS address of image start, by vote
    mods.append(m)

json.dump(mods, open(os.path.join(a.outdir, 'manifest.json'), 'w'), indent=1)
st = collections.Counter(m['status'] for m in mods); kinds = collections.Counter(m.get('kind') for m in mods)
print(f'{len(mods)} modules: {dict(st)}; kinds {dict(kinds)}; bytes {sum(m["size"] for m in mods if m["status"]=="ok"):,}')
if blocks:
    ran = [m for m in mods if 'rpcs3_blocks' in m]
    fixed_ok = [m for m in ran if m.get('kind') == 'fixed' and m['rpcs3_ls_dominant'] == 0x80]
    fixed_bad = [m for m in ran if m.get('kind') == 'fixed' and m['rpcs3_ls_dominant'] != 0x80]
    outside = [m for m in ran if m['status'] == 'ok' and m['rpcs3_inside'] != m['rpcs3_blocks']]
    nocode_ran = [m for m in ran if m['status'] != 'ok']
    print(f'ran in RPCS3: {len(ran)}; fixed@0x80 confirmed {len(fixed_ok)}, fixed mismatch {len(fixed_bad)}; '
          f'blocks past image end in {len(outside)} modules; no-code entries that ran: {len(nocode_ran)}')
    for m in fixed_bad + outside + nocode_ran:
        print('  check:', m['name'], m.get('kind'), hex(m['rpcs3_ls_dominant']), m.get('rpcs3_inside'), '/', m.get('rpcs3_blocks'))
print('no-code entries:', sum(1 for m in mods if m['status'] != 'ok'))
