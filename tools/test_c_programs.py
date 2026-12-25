"""Compile and run the tests written in C: tools/test_*.c. Each prints PASS or FAILED."""
import glob, os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
MSYS = r'C:\msys64\ucrt64\bin'
cc = os.environ.get('CC') or (os.path.join(MSYS, 'gcc.exe') if os.path.exists(os.path.join(MSYS, 'gcc.exe')) else shutil.which('gcc'))
if not cc: sys.exit('no C compiler found')
env = dict(os.environ, PATH=os.path.dirname(cc) + os.pathsep + os.environ.get('PATH', ''))
bad = []
with tempfile.TemporaryDirectory() as d:
    for src in sorted(glob.glob(os.path.join(HERE, 'test_*.c'))):
        name = os.path.basename(src); exe = os.path.join(d, name[:-2] + '.exe')
        libs = ['-lsynchronization', '-lwinmm'] if os.name == 'nt' else ['-lm']
        r = subprocess.run([cc, '-O2', '-w', '-ffp-contract=off', src, '-o', exe] + libs, capture_output=True, text=True, env=env)
        if r.returncode == 0: r = subprocess.run([exe], capture_output=True, text=True, env=env)
        print(name, 'ok' if r.returncode == 0 else 'FAILED')
        if r.returncode: bad.append(name); print(r.stdout + r.stderr)
sys.exit(len(bad))
