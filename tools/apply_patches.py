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

import hashlib

# Patches are a series: later ones may touch lines next to earlier ones, so a
# per-patch "is it applied?" check against the final tree fails (0022 edits
# 0010's context). Treat the series as a unit: the tree is either exactly
# pinned commit + every patch (recorded by a stamp), or it is reset to the
# pinned commit and the whole series applied in order.
PATCHES = sorted(glob.glob(os.path.join(ROOT, 'patches', 'ps3recomp', '*.patch')))
STAMP = os.path.join(ROOT, 'build', 'ps3recomp_patches.stamp')


def tree_state():
    """Hash of the submodule's working tree relative to its pinned commit."""
    h = hashlib.sha256()
    h.update(git('diff', 'HEAD', '--binary').stdout.encode('utf-8', 'surrogateescape'))
    for f in sorted(git('ls-files', '--others', '--exclude-standard').stdout.split()):
        h.update(f.encode())
        with open(os.path.join(SUB, f), 'rb') as fh:
            h.update(fh.read())
    return h.hexdigest()


series = hashlib.sha256()
prefixes = {series.hexdigest(): 0}   # hash of the first n patches -> n
for n, p in enumerate(PATCHES, 1):
    with open(p, 'rb') as fh:
        series.update(os.path.basename(p).encode() + b'\0' + fh.read())
    prefixes[series.hexdigest()] = n
series = series.hexdigest()

want = None
if os.path.exists(STAMP):
    with open(STAMP) as fh:
        want = fh.read().split()
if want == [series, tree_state()]:
    print(f'[patches] up to date ({len(PATCHES)} patches)')
    sys.exit(0)


def apply_series(patches=PATCHES):
    for p in patches:
        r = git('apply', p)
        if r.returncode:
            return os.path.basename(p), r.stderr
    return None, None


# Patches were only added at the end, and the tree is as the earlier ones left it: apply the new
# ones. A reset would touch every patched header, and all lifted chunks would compile again.
done = prefixes.get(want[0]) if want and len(want) == 2 and want[1] == tree_state() else None
if done and apply_series(PATCHES[done:])[0] is None:
    print(f'[patches] added {len(PATCHES) - done} patches to the {done} already applied')
# No stamp yet (first run after this change): if every patch is already in the
# tree, adopt it without touching files, so nothing is rebuilt needlessly.
elif want is None and all(git('apply', '--reverse', '--check', p).returncode == 0 for p in PATCHES):
    print(f'[patches] already applied ({len(PATCHES)} patches)')
else:
    dirty = git('diff', 'HEAD', '--binary').stdout
    if dirty:
        os.makedirs(os.path.dirname(STAMP), exist_ok=True)
        bak = os.path.join(ROOT, 'build', 'ps3recomp_before_reset.diff')
        with open(bak, 'w', encoding='utf-8', newline='') as fh:
            fh.write(dirty)
        print(f'[patches] resetting submodule to its pinned commit (previous diff saved to {bak})')
    git('checkout', '--', '.')
    git('clean', '-fdq')
    bad, err = apply_series()
    if bad:
        sys.exit(f'[patches] FAILED to apply {bad} on the pinned commit -- rebase the patch:\n{err}')
    print(f'[patches] applied {len(PATCHES)} patches to the pinned commit')

os.makedirs(os.path.dirname(STAMP), exist_ok=True)
with open(STAMP, 'w') as fh:
    fh.write(f'{series} {tree_state()}\n')
