"""Check everything the build and the game need, and name each bad file with its fix. Changes no game file.

Usage: python -I tools/check_setup.py [--run | --edition]
  --run      only what a finished build needs to start (tools/run_game.bat calls this before the first start)
  --edition  only which edition the files are, the original game or College Football Revamped, into run/edition.txt: takes
             no time and never fails (tools/run_game.bat calls this at every start)

Reads NCAA14_DISC, NCAA14_GAME and NCAA_ELF like the other scripts. Exit code 0: ready. 1: something is wrong.
Modded archives are fine. After a check without errors the size and a quick fingerprint of every game file are kept
in run/setup.json, so a later check can say which file changed since.
"""
import hashlib, json, os, shutil, struct, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SNAPSHOT = os.path.join(ROOT, 'run', 'setup.json')
EDITION = os.path.join(ROOT, 'run', 'edition.txt')         # what the launcher and the game's list of mods (game/menus.cpp) say about the files
MIRROR = os.path.join(ROOT, 'run', 'dev_hdd0', 'game', 'BLUS31159')
OWN = os.path.join(ROOT, 'game', 'dev_hdd0', 'game', 'BLUS31159')
TITLE = 'BLUS31159'
# Official files (docs/inputs.md): name -> size, SHA-256
ELF = (30077256, '741bef3cacbdcf63f8f13f3b5ee7f6fc7bd455748fef229b91cd8852e664b0e3')
# The same program with these places empty. Two hold the number of the SDK it was made with: tools that sign the update
# again for modified consoles write another one, and nothing reads it. The others are the ten texts that College Football
# Revamped changes ("BCS" to "CFP" and the like). The code is the same everywhere, and so is the game.dll made from it.
ELF_CODE = '1388be0a94d86d0afb302d9dd7ef5e2fdec48810af5a0e673d95184c5186cd07'
ELF_SDK = ((0x1BB268C, 4), (0x1BB26B4, 4))
ELF_TEXTS = ((0x16E9DE4, 8), (0x16F4B7C, 16), (0x16F6724, 8), (0x1700A84, 24), (0x1700A9C, 24), (0x1700AB4, 24), (0x1714590, 24),
             (0x17145D8, 8), (0x17145F0, 8), (0x1750F44, 16))
DISC_EXE = (12985984, '27fb330ac0134ed94ae3a7eb4f0096fc398e8752ed6d23ee41b32aa3cefe117a')
UPDATE_EXE = (30080000, 'c5843784ee057f9c0073b72a1f956b3431dcd2c3effc08e36ab4b693b3a7806d')
ARCHIVES = ('qkl_boot.ast', 'qkl_fe2ig.ast', 'qkl_interface.ast', 'qkl_misc.ast', 'qkl_stream.ast')
# The patch archive. The game opens DLC\qkl_patch.ast.edat of the update folder ("dlc:\qkl_patch" in the program);
# with that one there it never opens the disc folder's qkl_patch.ast, which a disc copy need not have.
PATCH, PATCH_DLC = 'qkl_patch.ast', 'qkl_patch.ast.edat'
SPEECH = ('PA', 'PCHAT', 'TV')
# What tells the editions apart: the sizes of the archives, EA's and those of College Football Revamped V21, and one text of
# the program, which older versions of CFBR change as well.
SIZES = {'qkl_boot.ast': (84098472, 86321991), 'qkl_fe2ig.ast': (3290869880, 3602487282), 'qkl_interface.ast': (329217845, 376749088),
         'qkl_misc.ast': (213642694, 238393522), 'qkl_stream.ast': (1877346100, 1891643296)}
PATCH_SIZES = (485321104, 522919520)
WORDS = (0x1750F44, b'BCS Rankings\0', b'CFP Rankings\0')
CFBR = 'College Football Revamped'

errors, notes = [], []


def bad(what, fix):
    errors.append((what, fix))
    print(f'  BAD   {what}\n        Fix: {fix}')


def ok(what):
    print(f'  ok    {what}')


def note(what):
    notes.append(what)
    print(f'  note  {what}')


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        while part := f.read(1 << 20):
            h.update(part)
    return h.hexdigest()


def fingerprint(path):
    """Size plus a hash of the first and last 256 KB: finds a replaced or cut file without reading gigabytes."""
    size = os.path.getsize(path)
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        h.update(f.read(1 << 18))
        if size > 1 << 18:
            f.seek(max(1 << 18, size - (1 << 18)))
            h.update(f.read(1 << 18))
    return [size, h.hexdigest()[:16]]


def sfo(path):
    with open(path, 'rb') as f:
        b = f.read()
    if b[:4] != b'\0PSF':
        raise ValueError('not a PARAM.SFO')
    keys, data, count = struct.unpack('<III', b[8:20])
    out = {}
    for i in range(count):
        name, _, used, _, off = struct.unpack('<HHIII', b[20 + i * 16:36 + i * 16])
        key = b[keys + name:b.index(b'\0', keys + name)].decode()
        out[key] = b[data + off:data + off + used].rstrip(b'\0').decode(errors='replace')
    return out


def find(folder, name):
    """A file whatever the case of its name: archives exist as .ast and .AST."""
    try:
        for f in os.listdir(folder):
            if f.lower() == name.lower():
                return os.path.join(folder, f)
    except OSError:
        pass
    return None


def unused(path, want, label):
    """A file the game does not read, so another version of it is only worth a note."""
    if path and os.path.getsize(path) == want[0] and sha256(path) == want[1]:
        ok(f'{label} is the original')
    else:
        note(f'{label} is not the original. It is not used: the game runs EBOOT.ELF')


def check_tools():
    print('Build tools')
    if sys.version_info < (3, 10):
        bad(f'Python {sys.version.split()[0]}', 'install Python 3.10 or newer')
    else:
        ok(f'Python {sys.version.split()[0]}')
    ok('Git') if shutil.which('git') else bad('Git is not on the PATH', 'install Git for Windows')
    vs = os.environ.get('VSI', r'C:\Program Files\Microsoft Visual Studio\2022\Community')
    parts = {'Visual Studio 2022': r'VC\Auxiliary\Build\vcvars64.bat', 'clang-cl': r'VC\Tools\Llvm\x64\bin\clang-cl.exe',
             'CMake': r'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe',
             'Ninja': r'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'}
    for name, rel in parts.items():
        if os.path.isfile(os.path.join(vs, rel)):
            ok(name)
        else:
            bad(f'{name} not found in {vs}', 'in the Visual Studio Installer add "Desktop development with C++" and '
                '"C++ Clang tools for Windows"; for another edition or folder set VSI to it')
    toolkit = os.path.join(ROOT, 'external', 'ps3recomp', 'tools', 'ppu_lifter.py')
    if os.path.isfile(toolkit):
        ok('ps3recomp toolkit')
    else:
        bad('external/ps3recomp is empty', 'run: git checkout HEAD -- external/ps3recomp')
    free = shutil.disk_usage(ROOT).free / 1e9
    if free < 15:
        bad(f'{free:.0f} GB free on {os.path.splitdrive(ROOT)[0]}', 'free 15 GB: the generated code and the build need it')
    else:
        ok(f'{free:.0f} GB free disk space')
    try:
        import ctypes

        class Status(ctypes.Structure):
            _fields_ = [('length', ctypes.c_ulong), ('load', ctypes.c_ulong)] + [
                (n, ctypes.c_ulonglong) for n in ('total', 'avail', 'tpage', 'apage', 'tvirt', 'avirt', 'ext')]
        s = Status(); s.length = ctypes.sizeof(s)
        ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(s))
        jobs = max(1, min(6, int(min(s.avail, s.apage) / 1e9 // 3)))
        note(f'{s.avail / 1e9:.0f} GB memory free: build with NCAA_JOBS={jobs} (a job takes about 1 GB, up to 4 for a short time)')
    except (AttributeError, OSError):
        pass


def check_exe():
    print('Game program')
    elf = os.environ.get('NCAA_ELF') or os.path.join(ROOT, 'inputs', 'EBOOT.ELF')
    fix = ('in RPCS3 choose Utilities > Decrypt PS3 Binaries and pick EBOOT.BIN in dev_hdd0\\game\\BLUS31159\\USRDIR. '
           'RPCS3 writes EBOOT.elf beside it: use that file. If RPCS3 cannot decrypt it, a mod changed it: '
           'install the v1.02 update again first')
    original = 'a mod changed this program, or it is another version. Install the v1.02 update again, then ' + fix.split('. If ')[0]
    if not os.path.isfile(elf):
        return bad(f'{elf} is missing', fix)
    with open(elf, 'rb') as f:
        data = f.read()
    if data[:4] == b'SCE\0':
        return bad(f'{elf}: this is still the encrypted EBOOT.BIN', fix)
    if data[:4] != b'\x7fELF':
        return bad(f'{elf}: this is not a PS3 program', fix)
    found = hashlib.sha256(data).hexdigest()
    if (len(data), found) == ELF:
        return ok('EBOOT.ELF is the official v1.02 program')
    code = bytearray(data)
    for at, n in ELF_SDK + ELF_TEXTS: code[at:at + n] = bytes(n)
    # Every text has to end inside its place.
    if len(data) != ELF[0] or hashlib.sha256(code).hexdigest() != ELF_CODE or any(data[at + n - 1] for at, n in ELF_TEXTS):
        return bad(f'{elf}: not the v1.02 program ({len(data):,} bytes, SHA-256 {found[:12]}...)', original)
    ok('EBOOT.ELF is the v1.02 program, signed again or with the texts of College Football Revamped: that is fine')


def check_disc():
    print('Disc folder (NCAA14_DISC)')
    disc = os.environ.get('NCAA14_DISC')
    if not disc:
        return bad('NCAA14_DISC is not set', 'set it to your disc folder, the one that contains PS3_GAME')
    if os.path.isdir(os.path.join(disc, 'USRDIR')) and not os.path.isdir(os.path.join(disc, 'PS3_GAME')):
        return bad(f'{disc} is the PS3_GAME folder itself', 'set NCAA14_DISC to the folder above it')
    usr = os.path.join(disc, 'PS3_GAME', 'USRDIR')
    if not os.path.isdir(usr):
        return bad(f'{usr} does not exist', 'set NCAA14_DISC to the folder that contains PS3_GAME')
    title(os.path.join(disc, 'PS3_GAME', 'PARAM.SFO'), None)
    unused(find(usr, 'EBOOT.BIN'), DISC_EXE, 'the disc EBOOT.BIN')
    for name in ARCHIVES:
        header(find(usr, name), os.path.join(usr, name), b'BGFA', 'copy it from your disc, or install the mod again')
    check_patch(usr)
    for name in SPEECH:
        rel = os.path.join(usr, 'data', 'ps3', 'speech', name)
        header(find(rel, 'samplebanks_dat.sbs'), os.path.join(rel, 'samplebanks_dat.sbs'), b'SBKS', 'copy it from your disc')
    return usr


def check_patch(usr):
    own = find(usr, PATCH)
    dlc = None
    for game in (os.environ.get('NCAA14_GAME'), MIRROR):
        dlc = dlc or (game and find(os.path.join(game, 'USRDIR', 'DLC'), PATCH_DLC))
    if dlc:
        with open(dlc, 'rb') as f:
            start = f.read(4)
        if start != b'NPD\0':
            return bad(f'{dlc}: ' + ('empty file' if not start else 'not an encrypted game archive, or damaged'), 'install the mod or the update again')
        return ok(f'DLC\\{os.path.basename(dlc)}  {os.path.getsize(dlc) / 1e6:,.0f} MB, in the update folder')
    if own:
        return header(own, os.path.join(usr, PATCH), b'BGFA', 'copy it from your disc, or install the mod again')
    note(f'no patch archive: neither {PATCH} in the disc folder nor DLC\\{PATCH_DLC} in the update folder. '
         'The game starts without one; a mod that brings one is not installed completely')


def header(path, wanted, magic, fix):
    if not path:
        return bad(f'{wanted} is missing', fix)
    with open(path, 'rb') as f:
        start = f.read(4)
    if start != magic:
        return bad(f'{path}: ' + ('empty file' if not start else 'not a game archive, or damaged'), fix)
    ok(f'{os.path.relpath(path, os.path.dirname(os.path.dirname(path)))}  {os.path.getsize(path) / 1e6:,.0f} MB')


def title(path, version):
    try:
        info = sfo(path)
    except (OSError, ValueError, struct.error) as e:
        return bad(f'{path}: {e}', 'copy PARAM.SFO again')
    if info.get('TITLE_ID') != TITLE:
        return bad(f'{path}: this is {info.get("TITLE_ID")}, not {TITLE}', 'use the US disc version of NCAA Football 14')
    if version and info.get('APP_VER') != version:
        return bad(f'{path}: version {info.get("APP_VER")}, expected {version}', f'install the official {version} update')
    ok(f'{TITLE} {info.get("APP_VER", "")}'.strip())


def check_update():
    print('Installed update (NCAA14_GAME)')
    game = os.environ.get('NCAA14_GAME')
    if not game:
        if os.path.isdir(os.path.join(MIRROR, 'USRDIR')):
            return note('NCAA14_GAME is not set; the copy in run/dev_hdd0 is used and cannot be checked against its source')
        return bad('NCAA14_GAME is not set', 'set it to the installed v1.02 update: ...\\dev_hdd0\\game\\BLUS31159')
    if not os.path.isdir(os.path.join(game, 'USRDIR')):
        return bad(f'{game} has no USRDIR', 'set NCAA14_GAME to ...\\dev_hdd0\\game\\BLUS31159')
    title(os.path.join(game, 'PARAM.SFO'), '01.02')
    unused(find(os.path.join(game, 'USRDIR'), 'EBOOT.BIN'), UPDATE_EXE, 'the update EBOOT.BIN')
    # The copy in the folder game is the one the game runs from (copy_game.py): an older working copy is not used.
    if os.path.isdir(MIRROR) and os.path.normcase(os.path.abspath(game)) != os.path.normcase(OWN):
        check_mirror(game)
    return game


def check_mirror(game):
    """tools/make_hdd0_view.py never refreshes a file, so its copies go stale when the source changes."""
    stale, missing, total = [], [], 0
    for folder, _, files in os.walk(game):
        for f in files:
            src = os.path.join(folder, f)
            rel = os.path.relpath(src, game)
            copy = os.path.join(MIRROR, rel)
            total += 1
            if not os.path.lexists(copy):
                missing.append(rel)
            elif os.path.islink(copy):
                if not os.path.exists(copy):
                    stale.append(rel)
            elif os.path.getmtime(src) > os.path.getmtime(copy):   # changed after the copy was made
                with open(src, 'rb') as a, open(copy, 'rb') as b:
                    if a.read() != b.read():
                        stale.append(rel)
    if not stale and not missing:
        return ok(f'run/dev_hdd0 matches it ({total:,} files)')
    names = (stale + missing)[:5]
    bad(f'run/dev_hdd0 is out of date: {len(stale)} old, {len(missing)} missing, such as {", ".join(names)}',
        f'rename the folder {MIRROR}, then start the game again: it makes a new one. Saves are not in it')


def which(path, sizes):
    """'base', 'cfbr', 'other', or None for a file that is not there."""
    try: size = os.path.getsize(path)
    except (OSError, TypeError): return None
    return {sizes[0]: 'base', sizes[1]: 'cfbr'}.get(size, 'other')


def built_in(disc):
    """College Football Revamped as setup put it over the copy of the game files (install_cfbr.py), or None without it."""
    own = os.path.join(os.path.dirname(os.path.abspath(disc)), 'built-in')
    if not os.path.isfile(os.path.join(own, 'files.txt')): return None
    try:
        with open(os.path.join(own, 'mod.json'), encoding='utf-8') as f: about = json.load(f)
    except (OSError, ValueError): return 'half', '', f'The install of {CFBR} over your game files was stopped halfway.'
    # Somebody may have put EA's archives back by hand. Other sizes are all right: ASTra writes its changes into these files.
    usr = os.path.join(disc, 'PS3_GAME', 'USRDIR')
    if all(which(find(usr, name), sizes) == 'base' for name, sizes in SIZES.items()): return None
    version = about.get('version', '')
    return 'cfbr', version, f'Your game files have {CFBR} {version} in them: setup put it there. It is always on.'


def edition():
    """Kind, version and a sentence for the player. Kinds: base, cfbr, changed (another mod), half (the folders do not
    belong together), and '' when the files cannot be told."""
    disc, game = os.environ.get('NCAA14_DISC'), os.environ.get('NCAA14_GAME') or MIRROR
    if disc and (now := built_in(disc)): return now
    usr = os.path.join(disc or '', 'PS3_GAME', 'USRDIR')
    found = {which(find(usr, name), sizes) for name, sizes in SIZES.items()}
    if not disc or None in found: return '', '', ''
    disc = found.pop() if len(found) == 1 else 'other'
    patch = which(find(os.path.join(game, 'USRDIR', 'DLC'), PATCH_DLC), PATCH_SIZES) or disc
    words = None
    try:
        with open(os.environ.get('NCAA_ELF') or os.path.join(ROOT, 'inputs', 'EBOOT.ELF'), 'rb') as f:
            f.seek(WORDS[0]); text = f.read(len(WORDS[1]))
        words = {WORDS[1]: 'base', WORDS[2]: 'cfbr'}.get(text)
    except OSError: pass
    if (disc, patch) == ('base', 'base'):
        return 'base', '', f"Your game files are EA's original game. {CFBR} can go over it: the launcher asks for cfbr-v21.cfbrmod."
    if (disc, patch) == ('cfbr', 'cfbr'):
        return 'cfbr', 'V21', f'Your game files have {CFBR} V21 in them already. You do not need it as a mod.' + (
            '' if words != 'base' else " Some menus say BCS instead of CFP, because EBOOT.ELF is EA's own and not the one of CFBR.")
    if {disc, patch} == {'base', 'cfbr'}:
        return 'half', '', f"One half of your game files is EA's original game, the other is {CFBR}."
    if words == 'cfbr':
        return 'cfbr', '', f'Your game files have a version of {CFBR} in them that is not V21. The game runs with them as they are.'
    return 'changed', '', 'Your game files were changed by a mod. The game runs with them as they are.'


def write_edition(now):
    try:
        os.makedirs(os.path.dirname(EDITION), exist_ok=True)
        with open(EDITION, 'w', encoding='utf-8') as f: f.write('kind={}\nversion={}\ntext={}\n'.format(*now))
    except OSError: pass


def check_edition():
    now = edition()
    write_edition(now)
    if now[0] == 'half' and os.environ.get('NCAA_CFBR'): note(f'{now[2]} The file that you chose makes them whole')
    elif now[0] == 'half' and 'stopped' in now[2]: bad(now[2], f'press Continue in the launcher, or choose its file again: it goes on where it was')
    elif now[0] == 'half':
        update = os.environ.get('NCAA14_GAME') or MIRROR
        theirs = which(find(os.path.join(update, 'USRDIR', 'DLC'), PATCH_DLC), PATCH_SIZES) == 'cfbr'
        bad(f'{now[2]} ' + (f'The disc folder is the original, the update folder is from {CFBR}' if theirs else f'The disc folder is from {CFBR}, the update folder is the original'),
            f'for {CFBR} choose ' + ('its disc folder (in RPCS3 below dev_hdd0\\disc)' if theirs else 'the update folder it was installed to (in RPCS3 dev_hdd0\\game\\BLUS31159)') +
            '. For the original game choose ' + ("EA's v1.02 update, installed without the mod" if theirs else 'the disc folder of your own dump'))
    elif now[2]: (note if now[0] == 'changed' else ok)(now[2])


def check_changes(folders):
    old = {}
    try:
        with open(SNAPSHOT, encoding='utf-8') as f:
            old = json.load(f)
    except (OSError, ValueError):
        pass
    now = {}
    for folder in folders:
        for name in os.listdir(folder):
            path = os.path.join(folder, name)
            if os.path.isfile(path) and name.lower().endswith(('.ast', '.bin', '.sbs')):
                now[path] = fingerprint(path)
    changed = [p for p in now if p in old and old[p] != now[p]]
    for p in changed:
        what = f'{old[p][0]:,} -> {now[p][0]:,} bytes' if old[p][0] != now[p][0] else 'same size, other contents'
        note(f'changed since the last good check: {p} ({what})')
    if not errors:
        os.makedirs(os.path.dirname(SNAPSHOT), exist_ok=True)
        with open(SNAPSHOT, 'w', encoding='utf-8') as f:
            json.dump(now, f, indent=1)


def main():
    if '--edition' in sys.argv:
        now = edition()
        write_edition(now)
        return 0
    if '--run' not in sys.argv:
        check_tools()
    check_exe()
    folders = [f for f in (check_disc(), check_update()) if f]
    if folders:
        usr = os.path.join(folders[-1], 'USRDIR')
        check_edition()
        check_changes(folders[:1] + ([usr] if len(folders) > 1 and os.path.isdir(usr) else []))
    if errors:
        print(f'\n{len(errors)} problem{"s" if len(errors) > 1 else ""} to fix:')
        for what, _ in errors:
            print(f'  {what}')
        return 1
    print('\nReady.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
