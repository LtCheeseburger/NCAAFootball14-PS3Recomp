"""Lift everything the build needs from inputs/EBOOT.ELF alone (no RPCS3 data).

Usage: python -I tools/lift_all.py [--elf inputs/EBOOT.ELF] [--out build/gen]
                                   [--analysis build/analysis] [--skip-ppu] [--skip-spu]

Writes:
  <analysis>/EBOOT/*.json        ppu_loader.py output (functions, imports)
  <analysis>/spu_modules/        EA SPU modules extracted from the EBOOT
  <out>/ppu_v102/                lifted PPU code (build_game.bat's NCAA_GEN default)
  <out>/spu_all/                 lifted SPU kernel, jobs and PIC plugins + registration

Applies patches/ps3recomp first: patch 0018 changes the SPU lifter's output.
The PPU lift takes about a minute and writes 0.6 GB; ppu_hotfix.py runs later, in
build_game.bat.
"""
import argparse, json, os, shutil, struct, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
UP = os.path.join(ROOT, 'external', 'ps3recomp', 'tools')

ap = argparse.ArgumentParser()
ap.add_argument('--elf', default=os.path.join(ROOT, 'inputs', 'EBOOT.ELF'))
ap.add_argument('--out', default=os.path.join(ROOT, 'build', 'gen'))
ap.add_argument('--analysis', default=os.path.join(ROOT, 'build', 'analysis'))
ap.add_argument('--jobs', type=int, default=8, help='lifter processes (each holds a copy of the code)')
ap.add_argument('--whole-segment', action='store_true', help='also lift the read-only data after the code, as before')
ap.add_argument('--skip-ppu', action='store_true')
ap.add_argument('--skip-spu', action='store_true')
ap.add_argument('--patched', action='store_true', help='the toolkit is already patched (a release package has no Git)')
a = ap.parse_args()

if not os.path.isfile(a.elf):
    sys.exit(f'[lift] missing {a.elf}: decrypt the v1.02 EBOOT first (docs/inputs.md)')


def run(*cmd):
    print('[lift] $', ' '.join(str(c) for c in cmd), flush=True)
    t0 = time.time()
    subprocess.run([str(c) for c in cmd], check=True, cwd=ROOT)
    print(f'[lift]   done in {time.time() - t0:.0f}s', flush=True)


def code_end(elf):
    """End of the last executable section. The code segment goes on with read-only data
    (text, tables, SPU programs), which lifted as code was 88% of the generated C++."""
    with open(elf, 'rb') as f:
        d = f.read()
    off, = struct.unpack_from('>Q', d, 0x28)
    size, count = struct.unpack_from('>HH', d, 0x3A)
    ends = [addr + n for flags, addr, n in
            (struct.unpack_from('>Q', d, off + i * size + 8) + struct.unpack_from('>Q', d, off + i * size + 16)
             + struct.unpack_from('>Q', d, off + i * size + 32) for i in range(count)) if flags & 4]
    return max(ends) if ends else None


def clip_functions(path, end):
    """The loader ends the last function at the end of the segment. End it with the code."""
    with open(path) as f:
        funcs = json.load(f)
    kept = [dict(e, end=hex(min(int(e['end'], 0), end))) for e in funcs if int(e['start'], 0) < end]
    print(f'[lift] code ends at {end:08X}: {len(kept)} of {len(funcs)} functions kept, '
          f"{sum(int(e['end'], 0) > end for e in funcs)} shortened", flush=True)
    out = path.replace('.json', '.clipped.json')
    with open(out, 'w') as f:
        json.dump(kept, f)
    return out


py = sys.executable
if not a.patched:
    run(py, '-I', os.path.join(HERE, 'apply_patches.py'))

eboot = os.path.join(a.analysis, 'EBOOT')
if not a.skip_ppu:
    run(py, os.path.join(UP, 'ppu_loader.py'), a.elf, '-o', eboot)
    ppu_out = os.path.join(a.out, 'ppu_v102')
    if os.path.isdir(ppu_out):
        shutil.rmtree(ppu_out)            # stale chunks would be globbed into the build
    functions = os.path.join(eboot, 'EBOOT.functions.json')
    end = None if a.whole_segment else code_end(a.elf)
    if end:
        # No --code-end: the lifter takes both ends of the code from this list. The option sets only
        # the upper one, and branches in stray data then became functions below the first real one.
        functions = clip_functions(functions, end)
    # 64 files of about 10 MB. A compiler's memory grows with the file: 45 MB files needed 14 GB each.
    run(py, os.path.join(UP, 'ppu_lifter.py'), a.elf, '-o', ppu_out, '--jobs', a.jobs, '--chunks', 64,
        '--functions', functions,
        '--hle-stubs', os.path.join(eboot, 'EBOOT.imports.json'))

if not a.skip_spu:
    mods = os.path.join(a.analysis, 'spu_modules')
    run(py, '-I', os.path.join(HERE, 'extract_spu_modules.py'), a.elf, mods)
    spu = os.path.join(a.out, 'spu_all')
    if os.path.isdir(spu):
        shutil.rmtree(spu)
    # The two whole SPU ELFs (job kernel + EAExpression) go through the SPURS workload
    # registry, keyed by image fingerprint.
    elf_in = os.path.join(a.out, 'spu_elf_in')
    os.makedirs(elf_in, exist_ok=True)
    for n in ('job_util_job_memcpy.elf', 'EAExpressionSPU.elf'):
        shutil.copyfile(os.path.join(mods, n), os.path.join(elf_in, n))
    run(py, os.path.join(UP, 'build_spu_workloads.py'), '--images', elf_in, '--lifted', spu,
        '--out', os.path.join(spu, 'spu_workloads.c'), '--constructor')
    # Re-lift the kernel over its real segments only (whole-span lift turns the zero gap
    # into STOP functions at job entry points; docs/progress.md 2026-11-20). Boot code at
    # 0x80-0x230 runs once and is then overlaid by jobs: drop its lookups (except the
    # entry 0x90) so stale kernel code never shadows a loaded job (phase2-analysis.md).
    kern = os.path.join(spu, 'job_util_job_memcpy')
    shutil.rmtree(kern)
    run(py, '-I', os.path.join(HERE, 'lift_spu_elf_segments.py'),
        os.path.join(mods, 'job_util_job_memcpy.elf'), kern,
        '--symbol-prefix', 'job_util_job_memcpy_', '--return-entries',
        '--drop-lookup', '80:234', '--keep', '90')
    # Fixed jobs, the ELF job overlay and every PIC plugin (relocatable), plus registration.
    run(py, '-I', os.path.join(HERE, 'lift_spu_modules.py'), mods, spu,
        '--pic-families', '', '--register', os.path.join(spu, 'jobmods_register.c'))

print('[lift] all done. Next: tools\\build_game.bat')
