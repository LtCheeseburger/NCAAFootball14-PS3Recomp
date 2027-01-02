"""A system call's answer must survive the SPUs' atomic writes to the same 128-byte line.

tools/syscall_store_test.c stores ids through the helper of the system calls (lv2_guest_store.h) while four SPU threads count in
the same line. None may be lost. With LV2_STORE_COH=0, the way it was before, some are: that shows that the test sees the fault."""
import os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KIT = os.path.join(ROOT, 'external', 'ps3recomp'); SPU = os.path.join(KIT, 'runtime', 'spu')
LLVM = os.environ.get('NCAA_LLVM') or r'C:\Program Files\LLVM\bin'
PARTS = ['spu_drain.c', 'spu_lockstep.c', 'spu_coherency.c', 'spu_workload.c', 'spurs_policy.c', 'spurs_job.c', 'spu_tsp_weak.c', 'spu_vm_pagemap.c',
         'spurs_policy_blob_weak.c', 'spu_interp.c']
env = {k: v for k, v in os.environ.items() if not k.startswith(('SPU_', 'SPURS_', 'YDKJ_', 'LBP_', 'GH3_', 'PPU_', 'PS3_', 'NCAA_', 'LV2_'))}
bad = 0
with tempfile.TemporaryDirectory() as d:
    exe = os.path.join(d, 'store.exe')
    r = subprocess.run([os.path.join(LLVM, 'clang.exe'), '-std=gnu17', '-O2', '-w', '-msse4.1', '-D_CRT_SECURE_NO_WARNINGS', '-I', SPU, '-I', os.path.join(KIT, 'include'),
                        '-I', os.path.join(KIT, 'runtime', 'platform'), os.path.join(ROOT, 'tools', 'syscall_store_test.c'), *[os.path.join(SPU, c) for c in PARTS],
                        '-fuse-ld=lld', '-Wl,/force:unresolved', '-o', exe], capture_output=True, text=True, errors='replace')
    if not os.path.exists(exe): sys.exit(r.stdout[-2000:] + r.stderr[-6000:])
    for name, more in (('as it is', {}), ('LV2_STORE_COH=0', {'LV2_STORE_COH': '0'})):
        r = subprocess.run([exe] + sys.argv[1:], capture_output=True, text=True, errors='replace', env={**env, **more}, timeout=100)
        if r.returncode or not r.stdout.strip(): sys.exit(f'code {r.returncode}\n{r.stderr[-3000:]}')
        stores, lost, wrong, counts = map(int, r.stdout.split())
        print(f'{name}: {stores} ids stored, {lost} lost; {counts} counts by the SPU threads, {wrong} of their totals wrong')
        if more: bad += lost == 0       # a test that cannot see the fault proves nothing
        else: bad += lost != 0 or wrong != 0 or stores < 1000 or counts < 1000
print('ok' if not bad else 'FAILED')
sys.exit(bool(bad))
