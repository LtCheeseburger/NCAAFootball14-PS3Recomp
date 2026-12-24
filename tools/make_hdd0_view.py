"""Mirror the installed game (update) folder into the local hdd0.

/dev_hdd0/game/BLUS31159 must show the RPCS3 game folder's files (the v1.02 EBOOT
loads e.g. DLC/qkl_patch.ast from there), but the game also creates files there
(hdcache, saves). So: real local directories, one symlink per existing file. A file the
game creates lands in the local directory; nothing is ever written into the RPCS3 folder.
Files that exist locally already (written by earlier runs) are kept.
Windows allows symlinks only in Developer Mode or to an administrator. Without them the large files are copied.
A first view is built beside its final place and moved there when complete, so a stopped one is not taken for a whole one.
A copy gets its name when it is complete: a run that was stopped in the middle of a file copies that file again.

Usage: python tools/make_hdd0_view.py [--progress] [src_game_dir] [dst_game_dir]
"""
import os, shutil, sys

PROGRESS = '--progress' in sys.argv        # "@progress <0-1000> -1" lines for tools/setup_game.py
if PROGRESS: sys.argv.remove('--progress')
SRC = sys.argv[1] if len(sys.argv) > 1 else os.environ['NCAA14_GAME']
DST = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'run', 'dev_hdd0', 'game', 'BLUS31159')
SKIP = set()
if not os.path.isdir(SRC):
    sys.exit(f'There is no folder {SRC}. Set NCAA14_GAME to the installed update folder, dev_hdd0\\game\\BLUS31159.')
DST = os.path.normpath(DST)
WORK = DST if os.path.isdir(DST) else DST + '.part'
linked = kept = copied = shown = 0
total = sum(len(files) for _, _, files in os.walk(SRC)) if PROGRESS else 0


def copy(s, d):
    shutil.copyfile(s, d + '.copying')
    os.replace(d + '.copying', d)


for root, dirs, files in os.walk(SRC):
    dirs[:] = [d for d in dirs if d not in SKIP]
    rel = os.path.relpath(root, SRC)
    out = os.path.normpath(os.path.join(WORK, rel))
    os.makedirs(out, exist_ok=True)
    for f in files:
        d = os.path.join(out, f)
        if PROGRESS and (part := (linked + kept + copied) * 1000 // total) != shown:
            shown = part
            print(f'@progress {part} -1', flush=True)
        if os.path.lexists(d):
            kept += 1
            continue
        s = os.path.join(root, f)
        # Small files may be rewritten by the game (mcache, hdcache/__dataversion,
        # configs): a write through a symlink would land in the RPCS3 folder, so
        # copy those. Large ones are the read-only archives (DLC/*.ast): link them.
        if os.path.getsize(s) < (1 << 20):
            copy(s, d); copied += 1
        else:
            try:
                os.symlink(s, d); linked += 1
            except OSError:         # no right to make links (WinError 1314), or a drive without them
                print(f'copying {f}, {os.path.getsize(s) >> 20} MB ...', flush=True)
                copy(s, d); copied += 1
if WORK != DST:
    os.rename(WORK, DST)
print(f'{SRC} -> {DST}: {linked} large files linked, {copied} files copied, {kept} already present')
