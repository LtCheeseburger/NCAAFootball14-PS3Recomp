"""Nothing to do any more: external/ps3recomp holds the toolkit with our changes, and each change is a commit
(git log --grep "Toolkit 0083"). This file is only here because tools/lift_all.py starts it, and a changed lift_all.py
would make every player run setup again. Remove both together at the next change of that kind (CODE-2 in docs/roadmap.md)."""
import os, sys

KIT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'external', 'ps3recomp')
if os.path.exists(os.path.join(KIT, '.git')):
    sys.exit('external/ps3recomp is still the submodule of an older copy. Run:\n'
             '  git rm --cached external/ps3recomp (only if git still lists it)\n  delete the folder external\\ps3recomp\n  git checkout HEAD -- external/ps3recomp')
if not os.path.isfile(os.path.join(KIT, 'tools', 'ppu_lifter.py')): sys.exit(f'{KIT} is missing or empty. Run: git checkout HEAD -- external/ps3recomp')
