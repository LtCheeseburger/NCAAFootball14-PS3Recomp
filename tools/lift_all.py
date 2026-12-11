"""Lift everything the build needs from inputs/EBOOT.ELF alone (no RPCS3 data).

Usage: python -I tools/lift_all.py [--elf inputs/EBOOT.ELF] [--out build/gen]
                                   [--analysis build/analysis] [--skip-ppu] [--skip-spu]

Writes:
  <analysis>/EBOOT/*.json        ppu_loader.py output (functions, imports)
  <analysis>/spu_modules/        EA SPU modules extracted from the EBOOT
  <out>/ppu_v102/                lifted PPU code (build_game.bat's NCAA_GEN default)
  <out>/spu_all/                 lifted SPU kernel, jobs and PIC plugins + registration

Applies patches/ps3recomp first: patch 0018 changes the SPU lifter's output.
The PPU lift needs a lot of RAM and takes a long time; ppu_hotfix.py runs later,
in build_game.bat.
"""
import argparse, os, shutil, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
UP = os.path.join(ROOT, 'external', 'ps3recomp', 'tools')

ap = argparse.ArgumentParser()
ap.add_argument('--elf', default=os.path.join(ROOT, 'inputs', 'EBOOT.ELF'))
ap.add_argument('--out', default=os.path.join(ROOT, 'build', 'gen'))
ap.add_argument('--analysis', default=os.path.join(ROOT, 'build', 'analysis'))
ap.add_argument('--skip-ppu', action='store_true')
ap.add_argument('--skip-spu', action='store_true')
a = ap.parse_args()

if not os.path.isfile(a.elf):
    sys.exit(f'[lift] missing {a.elf}: decrypt the v1.02 EBOOT first (docs/inputs.md)')


def run(*cmd):
    print('[lift] $', ' '.join(str(c) for c in cmd), flush=True)
    t0 = time.time()
    subprocess.run([str(c) for c in cmd], check=True, cwd=ROOT)
    print(f'[lift]   done in {time.time() - t0:.0f}s', flush=True)


py = sys.executable
run(py, '-I', os.path.join(HERE, 'apply_patches.py'))

eboot = os.path.join(a.analysis, 'EBOOT')
if not a.skip_ppu:
    run(py, os.path.join(UP, 'ppu_loader.py'), a.elf, '-o', eboot)
    ppu_out = os.path.join(a.out, 'ppu_v102')
    if os.path.isdir(ppu_out):
        shutil.rmtree(ppu_out)            # stale chunks would be globbed into the build
    run(py, os.path.join(UP, 'ppu_lifter.py'), a.elf, '-o', ppu_out,
        '--functions', os.path.join(eboot, 'EBOOT.functions.json'),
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
