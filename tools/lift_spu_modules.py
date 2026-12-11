"""Lift extracted EA SPU modules (tools/extract_spu_modules.py output) to C with
ps3recomp's spu_lifter, via lift_jobmods.lift_module (same header shape: entry
offset at +0x10, 16-byte signature first).

Fixed modules are lifted at LS 0x80. Position-independent ones are lifted at the
LS address RPCS3 loaded them at when known, else 0x80. (TODO: lift PIC modules
with --reloc so one lift serves every load address.)

With --register FILE, also writes a registration TU (lift_jobmods.emit_register):
each module's functions under its own image id plus its 16-byte signature, so the
runtime switches to the lifted code when the job kernel DMAs that module in.
The runtime's signature check only fires for DMAs >= 512 bytes, so smaller
modules are skipped from registration (reported).

Usage: python tools/lift_spu_modules.py <modules_dir> <out_dir> [--kinds fixed,pic]
                                        [--register out_dir/jobmods_register.c] [name ...]
"""
import sys, os, json, tempfile, argparse

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'external', 'ps3recomp', 'tools'))
import lift_jobmods  # noqa: E402

# Every call-return site must be a lifted entry: jobs call run-time-loaded PIC
# plugins that run in the interpreter, and their `bi $r0` returns land mid-function
# (Sound SPU faulted at LS 0x2078 after a plugin returned to 0x2074).
# lift_module() has no option for it, so add --return-entries to its lifter calls.
_orig_run = lift_jobmods.subprocess.run
RELOC = [False]
def _run_with_return_entries(cmd, *args, **kw):
    if isinstance(cmd, list) and any(str(c).endswith('spu_lifter.py') for c in cmd):
        if '--return-entries' not in cmd:
            cmd = cmd + ['--return-entries']
        if RELOC[0] and '--reloc' not in cmd:
            cmd = cmd + ['--reloc']
    return _orig_run(cmd, *args, **kw)
lift_jobmods.subprocess.run = _run_with_return_entries

# PIC plugins (AudioCore graph nodes) export functions the host job reaches only
# through pointers (speex job: `bisl $r0,$r2`), so --auto-functions misses them and
# those calls fell to the interpreter (booltrigger +0x3090, copy +0x768 in boot #50,
# both right after a `bi $r0`). Seed every address that follows a `bi $r0` (skipping
# nop/lnop padding) as an entry for PIC modules.
_orig_seeds = lift_jobmods.module_seeds
def _seeds_after_return(raw, base=lift_jobmods.BASE):
    seeds = _orig_seeds(raw, base)
    if RELOC[0]:
        import struct as _st
        n = len(raw) // 4
        for k in range(12, n - 1):                       # first code word is at +0x30
            w = _st.unpack_from('>I', raw, 4 * k)[0]
            # `bi $r0`, or an unconditional `br` (op 0x064; controllersupervisor's
            # +0x4940 follows a tail `br`): the next live word starts a new block.
            if w != 0x35000000 and (w >> 23) != 0x064:
                continue
            j = k + 1
            # skip nop/lnop padding (any rt), but seed at the padding start too
            if j < n and (_st.unpack_from('>I', raw, 4 * j)[0] >> 21) in (0x201, 0x001):
                seeds.append(hex(base + 4 * j))
            while j < n and (_st.unpack_from('>I', raw, 4 * j)[0] >> 21) in (0x201, 0x001):
                j += 1
            if j < n and _st.unpack_from('>I', raw, 4 * j)[0] != 0:
                seeds.append(hex(base + 4 * j))
    return seeds
lift_jobmods.module_seeds = _seeds_after_return

ap = argparse.ArgumentParser()
ap.add_argument('mods_dir'); ap.add_argument('out_dir'); ap.add_argument('names', nargs='*')
ap.add_argument('--kinds', default='fixed,pic'); ap.add_argument('--register')
ap.add_argument('--pic-families', default='Audio',
                help='substring filter on tools/spu_modules.py families for PIC modules to lift (relocatable)')
ap.add_argument('--families-json', default=os.path.join(HERE, '..', 'build', 'analysis', 'spu_modules.json'))
a = ap.parse_args()
FAM = {}
if os.path.exists(a.families_json):
    FAM = {r['name']: r['family'] for r in json.load(open(a.families_json))}
kinds = set(a.kinds.split(','))
manifest = [m for m in json.load(open(os.path.join(a.mods_dir, 'manifest.json')))
            if m['status'] == 'ok' and m['kind'] in kinds]
os.makedirs(a.out_dir, exist_ok=True)
tmp = os.path.join(tempfile.mkdtemp(), 'mod.elf')
results, fails, small = [], [], []
for m in manifest:
    if a.names and m['name'] not in a.names:
        continue
    if m['kind'] == 'pic' and a.pic_families and a.pic_families not in FAM.get(m['name'], ''):
        continue
    raw = open(os.path.join(a.mods_dir, m['file']), 'rb').read()
    # PIC modules: lift once at a canonical base with --reloc; the runtime offsets
    # pc-derived addresses by (load LS - canon) wherever the host program places them.
    base = 0x80
    RELOC[0] = (m['kind'] == 'pic')
    cname = m['file'].replace('.bin', '').replace('-', '_').replace('.', '_')
    if cname[0].isdigit():          # C identifiers can't start with a digit (e.g. 0railtracks_*)
        cname = 'm_' + cname
    r = lift_jobmods.lift_module(raw, cname, a.out_dir, tmp, merge_chunks=True, base=base)
    if r is None:
        fails.append(m['name']); continue
    r.update(kind=m['kind'], ea=m['ea'], module=m['name'])
    results.append(r)
    if m['size'] < 512:
        small.append(m['name'])
# ELF-wrapped jobs (EAExpressionSPU.elf): the job kernel DMAs them into LS 0x80 like any
# fixed job, over the base image's own boot/memcpy code there. Unless they are
# registered as signature overlays too, the dispatcher keeps running the base image's
# stale lifted code at those addresses (EAExpression's CRT ctor loop then calls a
# garbage pointer). Lift them over their real segments and register them like the rest.
if 'fixed' in kinds:
    import struct, subprocess
    for m in json.load(open(os.path.join(a.mods_dir, 'manifest.json'))):
        if m.get('kind') != 'elf' or m['name'].startswith('job_util'):
            continue          # job_util_job_memcpy is the base image (the kernel itself)
        if a.names and m['name'] not in a.names:
            continue
        elf = open(os.path.join(a.mods_dir, m['file']), 'rb').read()
        phoff, = struct.unpack('>I', elf[28:32])
        _, off, va, _, fs, _, _, _ = struct.unpack('>8I', elf[phoff:phoff + 32])
        if va != 0x80:
            print(f'skip ELF job {m["name"]}: first segment at LS {va:#x}, not 0x80'); continue
        cname = 'ovl_' + m['name'].replace('.elf', '').replace('-', '_').replace('.', '_')
        prefix = cname + '_'
        r = subprocess.run([sys.executable, os.path.join(HERE, 'lift_spu_elf_segments.py'),
                            os.path.join(a.mods_dir, m['file']), os.path.join(a.out_dir, cname),
                            '--symbol-prefix', prefix, '--return-entries'], capture_output=True, text=True)
        if r.returncode:
            fails.append(m['name']); print(r.stdout[-800:], r.stderr[-800:]); continue
        entry, = struct.unpack('>I', elf[24:28])
        results.append({'name': cname, 'prefix': prefix, 'base': 0x80, 'entry': entry, 'entry_off': entry - 0x80,
                        'sig': elf[off:off + 16].hex(), 'size': fs, 'funcs': 0, 'unsupported': 0,
                        'kind': 'elf-job', 'ea': m['ea'], 'module': m['name']})
        print(f'  {cname:40} ELF job overlay at LS 0x80, entry {entry:#x}, sig {elf[off:off+16].hex()}')
json.dump(results, open(os.path.join(a.out_dir, 'lift_manifest.json'), 'w'), indent=1)
print(f'lifted {len(results)}, failed {len(fails)}; functions {sum(r["funcs"] for r in results)}, '
      f'unsupported insns {sum(r["unsupported"] for r in results)}')
if fails:
    print('failed:', ', '.join(fails))
if a.register:
    reg = [r for r in results if r['module'] not in small and r.get('kind') != 'pic']
    lift_jobmods.emit_register(reg, a.register, 'ncaa14')
    pics = [r for r in results if r.get('kind') == 'pic']
    if pics:
        L = ['', '/* PIC modules (AudioCore / SndPlayer plugins): lifted once at LS 0x80 with --reloc and',
             ' * registered by source EA; the runtime applies (load LS - 0x80) wherever the host loads them. */',
             'extern void spu_overlay_register_region_reloc(uint32_t content_ea, uint32_t span, uint32_t canon, int image_id);']
        L += [f'extern void {r["prefix"]}spu_recomp_register(void);' for r in pics]
        L += ['', 'void ncaa14_pic_register_all(void)', '{']
        for i, r in enumerate(pics):
            L.append(f'    spu_begin_image({300 + i}); {r["prefix"]}spu_recomp_register();')
            L.append(f'    spu_overlay_register_region_reloc(0x{r["ea"]:08X}u, 0x{r["size"]:X}u, 0x80u, {300 + i});   /* {r["module"]} */')
        L += ['    spu_begin_image(0);', '}', '',
              '__attribute__((constructor)) static void ncaa14_pic_register_ctor(void) { ncaa14_pic_register_all(); }', '']
        open(a.register, 'a').write('\n'.join(L))
        print(f'registered {len(pics)} PIC modules as relocatable overlays (image ids 300..{299 + len(pics)})')
    if small:
        print('not registered (< 512 bytes, signature path will not fire):', ', '.join(small))
