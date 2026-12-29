"""lwarx/stwcx. of the real ppu_loader.cpp with eight threads (tools/reservation_test.cpp).

  python -I tools/test_reservation.py [folder with ppu_recomp.h]

Runs with the versions, with the old scan as well (NCAA_RESV_SCAN=1) and without the short call path (PPU_ICALL_FAST=0). The
last run, with a plain compare-and-swap (PPU_RESV_OFF=1), must fail: it shows that the test can see a lost reservation."""
import os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KIT = os.path.join(ROOT, 'external', 'ps3recomp')
ARGS = [a for a in sys.argv[1:] if a != '-v']
GEN = ARGS[0] if ARGS else os.path.join(ROOT, 'build', 'gen', 'ppu_v102')
LLVM = os.environ.get('NCAA_LLVM') or r'C:\Program Files\LLVM\bin'
if not os.path.exists(os.path.join(GEN, 'ppu_recomp.h')): sys.exit(f'no ppu_recomp.h in {GEN}')
env = {k: v for k, v in os.environ.items() if not k.startswith(('PPU_', 'PS3_', 'SPU_', 'NCAA_', 'RESV_', 'BCTRL_'))}
bad = 0
with tempfile.TemporaryDirectory() as d:
    exe = os.path.join(d, 'reservation.exe')
    # The loader names the whole runtime. What this test never calls stays unresolved.
    r = subprocess.run([os.path.join(LLVM, 'clang.exe'), '-O2', '-w', '-msse4.1', '-mcx16', '-D_CRT_SECURE_NO_WARNINGS', '-I', GEN, '-I', os.path.join(KIT, 'include'),
                        '-I', os.path.join(KIT, 'runtime', 'ppu'), os.path.join(ROOT, 'tools', 'reservation_test.cpp'), os.path.join(KIT, 'runtime', 'ppu', 'ppu_loader.cpp'),
                        os.path.join(KIT, 'runtime', 'spu', 'spu_coherency.c'), '-I', os.path.join(KIT, 'runtime', 'spu'), '-I', os.path.join(KIT, 'runtime', 'platform'),
                        '-fuse-ld=lld', '-Wl,/force:unresolved', '-luser32', '-o', exe], capture_output=True, text=True, errors='replace')
    if not os.path.exists(exe): sys.exit(r.stdout[-2000:] + r.stderr[-6000:])
    for name, more, want in (('versions', {}, 0), ('and the old scan', {'NCAA_RESV_SCAN': '1'}, 0), ('lines that an SPU reserved', {'TEST_MARKED': '1'}, 0), ('full call path', {'PPU_ICALL_FAST': '0'}, 0), ('no reservations', {'PPU_RESV_OFF': '1'}, 1)):
        r = subprocess.run([exe], capture_output=True, text=True, env={**env, **more}, timeout=90)
        ok = r.returncode == want
        print(name + ':', 'ok' if ok else 'FAILED (code %d)' % r.returncode, r.stdout.strip().split('\n')[-1])
        if not ok or '-v' in sys.argv: print(r.stdout + r.stderr[-1500:])
        bad += not ok
sys.exit(bad)
