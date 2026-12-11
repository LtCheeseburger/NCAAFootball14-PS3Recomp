"""Run every tools/test_*.py and report pass/fail. Needs no game files.

Usage: python -I tools/run_tests.py [name-substring ...]
Compiler: CC env var, else MSYS2 ucrt64 gcc, else gcc on PATH.
Exit code = number of failed tests.
"""
import glob, os, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
tests = sorted(glob.glob(os.path.join(HERE, 'test_*.py')))
if sys.argv[1:]:
    tests = [t for t in tests if any(a in os.path.basename(t) for a in sys.argv[1:])]

failed = []
for t in tests:
    name = os.path.basename(t)
    t0 = time.time()
    r = subprocess.run([sys.executable, '-I', t], cwd=ROOT, capture_output=True, text=True)
    ok = r.returncode == 0
    print(f"{'PASS' if ok else 'FAIL'}  {name}  ({time.time() - t0:.1f}s)", flush=True)
    if not ok:
        failed.append(name)
        print('\n'.join((r.stdout + r.stderr).strip().splitlines()[-20:]))
print(f'\n{len(tests) - len(failed)}/{len(tests)} passed')
sys.exit(len(failed))
