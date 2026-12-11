"""Lift an SPU ELF with function bounds restricted to its real (file-backed) segments.

Why: build_spu_workloads.py / spu_lifter --auto-functions treat the whole span from
the lowest to the highest PT_LOAD as text. EA's job kernel (job_util_job_memcpy.elf)
has code at 0x80-0x230 and 0x3EF80-0x40000 with nothing in between, but its code
branches into that gap (job code it DMAs in at run time). Auto-detection seeds a
function at each such target and lifts the ELF's zero bytes there as `stop 0x0`,
so every call into a loaded job ran a lifted STOP instead of the job. Restricting
bounds to the real segments leaves those addresses unlifted for this image, so the
dispatcher falls through to the job overlay (signature match) or the interpreter.

Usage: python tools/lift_spu_elf_segments.py <spu.elf> <out_dir> --symbol-prefix P [--merge-chunks]
"""
import argparse, json, os, struct, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.join(HERE, '..', 'external', 'ps3recomp', 'tools')
sys.path.insert(0, TOOLS)
from find_spu_functions import detect_functions  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument('elf'); ap.add_argument('out_dir')
ap.add_argument('--symbol-prefix', required=True)
ap.add_argument('--merge-chunks', action='store_true')
ap.add_argument('--drop-lookup', default='',
                help='LO:HI (hex): remove dispatch-table registrations in [LO,HI) after lifting. '
                     'For code that runs once and is then overlaid by run-time-loaded jobs (EA kernel boot '
                     'code at 0x80-0x230): stale base-image entries there would shadow the job.')
ap.add_argument('--keep', default='', help='comma-separated hex addresses to keep despite --drop-lookup')
ap.add_argument('--return-entries', action='store_true',
                help='make every call-return site an entry: code loaded at run time (jobs) '
                     'returns into the middle of kernel functions via bi $r0')
a = ap.parse_args()

b = open(a.elf, 'rb').read()
assert b[:4] == b'\x7fELF' and b[18:20] == b'\x00\x17', 'not an SPU ELF'
phoff, = struct.unpack('>I', b[28:32]); phnum, = struct.unpack('>H', b[44:46])
ls = bytearray(0x40000)
segs = []
for k in range(phnum):
    t, off, va, pa, fs, ms, fl, al = struct.unpack('>8I', b[phoff + k * 32: phoff + k * 32 + 32])
    if t != 1 or not fs:
        continue
    ls[va:va + fs] = b[off:off + fs]
    if fl & 1:                                   # PF_X: executable
        segs.append((va, va + fs))
print('executable segments:', [(hex(s), hex(e)) for s, e in segs])

funcs, _ = detect_functions(b)
def seg_of(addr):
    for s, e in segs:
        if s <= addr < e:
            return (s, e)
    return None

kept, dropped = [], []
for (s, e) in sorted(funcs):
    sg = seg_of(s)
    if not sg:
        dropped.append(s); continue
    kept.append({'start': hex(s), 'end': hex(min(e, sg[1]))})
print(f'functions: {len(funcs)} detected, {len(kept)} kept, {len(dropped)} dropped (outside real code):',
      ' '.join(hex(x) for x in dropped))

tmp = tempfile.mkdtemp()
img = os.path.join(tmp, 'ls.bin'); open(img, 'wb').write(bytes(ls))
fl = os.path.join(tmp, 'funcs.json'); json.dump(kept, open(fl, 'w'))
cmd = [sys.executable, os.path.join(TOOLS, 'spu_lifter.py'), img, '--base', '0', '--functions', fl,
       '--symbol-prefix', a.symbol_prefix, '-o', a.out_dir,
       '--source-name', 'spu_recomp.c', '--header-name', 'spu_recomp.h']
if a.merge_chunks:
    cmd.append('--merge-chunks')
if a.return_entries:
    cmd.append('--return-entries')
r = subprocess.run(cmd, capture_output=True, text=True)
sys.stdout.write(r.stdout[-1500:]); sys.stderr.write(r.stderr[-1500:])
if r.returncode == 0 and a.drop_lookup:
    import re
    lo, hi = (int(x, 16) for x in a.drop_lookup.split(':'))
    keep = {int(x, 16) for x in a.keep.split(',') if x}
    src = os.path.join(a.out_dir, 'spu_recomp.c')
    lines = open(src).read().split('\n'); out = []; dropped = 0
    for ln in lines:
        m = re.match(r'\s*\{ 0x([0-9A-Fa-f]+)u, \w+, "\w+" \},', ln)
        if m and lo <= int(m.group(1), 16) < hi and int(m.group(1), 16) not in keep:
            dropped += 1; continue
        out.append(ln)
    open(src, 'w').write('\n'.join(out))
    print(f'dropped {dropped} lookup entries in [{lo:#x},{hi:#x}) (kept {sorted(hex(k) for k in keep)})')
sys.exit(r.returncode)
