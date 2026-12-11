"""Apply our ps3recomp patches (patches/ps3recomp/*.patch) to the pinned submodule.
Idempotent: a patch that is already applied is skipped; one that conflicts stops the build.
Each patch is an upstream candidate, documented in docs/upstream.md."""
import glob, os, shutil, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SUB = os.path.join(ROOT, 'external', 'ps3recomp')

def find_git():
    """A native Windows git. MSYS/devkitPro gits on PATH mishandle Windows paths and
    CRLF working trees, so `git apply --check` spuriously fails under them."""
    env = os.environ.get('GIT_EXE')
    if env:
        return env
    for cand in (r'C:\Program Files\Git\cmd\git.exe', r'C:\Program Files\Git\mingw64\bin\git.exe'):
        if os.path.exists(cand):
            return cand
    for d in os.environ.get('PATH', '').split(os.pathsep):
        exe = os.path.join(d, 'git.exe')
        if os.path.exists(exe) and not any(s in d.lower() for s in ('msys', 'devkitpro', 'cygwin')):
            return exe
    return shutil.which('git') or 'git'

GIT = find_git()

def git(*a):
    return subprocess.run([GIT, '-C', SUB, *a], capture_output=True, text=True)

for p in sorted(glob.glob(os.path.join(ROOT, 'patches', 'ps3recomp', '*.patch'))):
    name = os.path.basename(p)
    if git('apply', '--reverse', '--check', p).returncode == 0:
        print(f'[patches] already applied: {name}')
    elif git('apply', '--check', p).returncode == 0:
        r = git('apply', p)
        if r.returncode:
            sys.exit(f'[patches] FAILED to apply {name}:\n{r.stderr}')
        print(f'[patches] applied: {name}')
    else:
        sys.exit(f'[patches] {name} neither applies nor is applied -- submodule moved? Rebase the patch.')
