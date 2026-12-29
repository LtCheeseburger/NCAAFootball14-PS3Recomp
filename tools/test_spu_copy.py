"""The short path for plain SPU transfers (patch 0096) against the full one: tools/spu_copy_test.c sends the same random
commands through both. The last run also goes without the map of loaded code (SPU_DISPATCH_CACHE=0). Local store, memory, tags, lost reservations and the list of loaded code must come out the same."""
import os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KIT = os.path.join(ROOT, 'external', 'ps3recomp'); SPU = os.path.join(KIT, 'runtime', 'spu')
LLVM = os.environ.get('NCAA_LLVM') or r'C:\Program Files\LLVM\bin'
COMMON = ['spu_drain.c', 'spu_lockstep.c', 'spu_coherency.c', 'spu_workload.c', 'spurs_policy.c', 'spurs_job.c', 'spu_tsp_weak.c', 'spu_vm_pagemap.c',
          'spurs_policy_blob_weak.c', 'spu_interp.c']
env = {k: v for k, v in os.environ.items() if not k.startswith(('SPU_', 'SPURS_', 'YDKJ_', 'LBP_', 'GH3_', 'PPU_', 'PS3_', 'NCAA_'))}
with tempfile.TemporaryDirectory() as d:
    exe = os.path.join(d, 'copy.exe')
    r = subprocess.run([os.path.join(LLVM, 'clang.exe'), '-std=gnu17', '-O2', '-w', '-msse4.1', '-D_CRT_SECURE_NO_WARNINGS', '-I', SPU, '-I', os.path.join(KIT, 'include'), '-I', os.path.join(KIT, 'runtime', 'platform'),
                        os.path.join(ROOT, 'tools', 'spu_copy_test.c'), *[os.path.join(SPU, c) for c in COMMON],
                        '-fuse-ld=lld', '-Wl,/force:unresolved', '-o', exe], capture_output=True, text=True, errors='replace')
    if not os.path.exists(exe): sys.exit(r.stdout[-2000:] + r.stderr[-6000:])
    out = {}
    for name, more in (('short', {}), ('full', {'SPU_DMA_FAST': '0'}), ('full, no caches', {'SPU_DMA_FAST': '0', 'SPU_MFC_LOOKUP_CACHE': '0', 'SPU_DISPATCH_CACHE': '0'})):
        r = subprocess.run([exe] + sys.argv[1:], capture_output=True, text=True, errors='replace', env={**env, **more}, timeout=100)
        time = [l for l in r.stderr.splitlines() if l.startswith('@time')]
        out[name] = r.stdout.strip(); print(f'{name}: {out[name]} {time[0][6:] if time else ""}')
        if r.returncode or not out[name]: sys.exit(f'code {r.returncode}\n{r.stderr[-3000:]}')
print('ok' if len(set(out.values())) == 1 else 'FAILED: they differ')
sys.exit(len(set(out.values())) != 1)
