"""Compile and run the tests written in C: tools/test_*.c, and the toolkit's tests of runs of graphics commands, of the picture options and
of the renderer's helper threads.
Each prints PASS or FAILED."""
import glob, os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
MSYS = r'C:\msys64\ucrt64\bin'
cc = os.environ.get('CC') or (os.path.join(MSYS, 'gcc.exe') if os.path.exists(os.path.join(MSYS, 'gcc.exe')) else shutil.which('gcc'))
if not cc: sys.exit('no C compiler found')
env = dict(os.environ, PATH=os.path.dirname(cc) + os.pathsep + os.environ.get('PATH', ''))
bad = []
KIT = os.path.join(os.path.dirname(HERE), 'external', 'ps3recomp')
VIDEO = os.path.join(KIT, 'libs', 'video')
KIT_TEST = os.path.join(VIDEO, 'tests', 'test_rsx_vp_run.c')      # patch 0079 copies such runs in one go
ENHANCE_TEST = os.path.join(VIDEO, 'tests', 'test_enhance.c')     # patches 0083 and 0085
JOBS_TEST = os.path.join(VIDEO, 'tests', 'test_rsx_jobs.c')        # patch 0091
KIT_ARGS = [os.path.join(VIDEO, 'rsx_commands.c'), '-std=gnu17', '-I', os.path.join(KIT, 'include'), '-I', VIDEO]
with tempfile.TemporaryDirectory() as d:
    for src in sorted(glob.glob(os.path.join(HERE, 'test_*.c'))) + [KIT_TEST, ENHANCE_TEST, JOBS_TEST]:
        name = os.path.basename(src); exe = os.path.join(d, name[:-2] + '.exe')
        libs = ['-lsynchronization', '-lwinmm'] if os.name == 'nt' else ['-lm']
        r = subprocess.run([cc, '-O2', '-w', '-ffp-contract=off', src] + (KIT_ARGS if src == KIT_TEST else []) + ['-o', exe] + libs, capture_output=True, text=True, env=env)
        if r.returncode == 0: r = subprocess.run([exe], capture_output=True, text=True, env=env)
        print(name, 'ok' if r.returncode == 0 else 'FAILED')
        if r.returncode: bad.append(name); print(r.stdout + r.stderr)
sys.exit(len(bad))
