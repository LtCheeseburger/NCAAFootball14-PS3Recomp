"""tools/check_setup.py names each bad file. Runs on made-up folders; no game files needed."""
import contextlib, importlib.util, io, os, struct, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('check_setup', os.path.join(HERE, 'check_setup.py'))
c = importlib.util.module_from_spec(spec); spec.loader.exec_module(c)


def put(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


def param(title, version):
    items = [(b'APP_VER', version.encode() + b'\0'), (b'TITLE_ID', title.encode() + b'\0')]
    keys, data, index = b'', b'', b''
    for k, v in items:
        index += struct.pack('<HHIII', len(keys), 0x204, len(v), len(v), len(data))
        keys += k + b'\0'; data += v
    start = 20 + len(index)
    return b'\0PSF' + struct.pack('<IIII', 0x101, start, start + len(keys), len(items)) + index + keys + data


def run(tmp):
    c.errors.clear(); c.notes.clear()
    with contextlib.redirect_stdout(io.StringIO()):
        code = c.main()
    return code, ' | '.join(w for w, _ in c.errors), ' | '.join(c.notes)


with tempfile.TemporaryDirectory() as tmp:
    exe, disc_exe, up_exe = b'\x7fELF' + b'e' * 996, b'SCE\0' + b'd' * 600, b'SCE\0' + b'u' * 500
    digest = lambda b: (len(b), c.hashlib.sha256(b).hexdigest())
    exe = exe[:600] + b'BCS Bowl\0\0\0\0' + exe[612:]
    c.ELF, c.DISC_EXE, c.UPDATE_EXE = digest(exe), digest(disc_exe), digest(up_exe)
    c.ELF_SDK, c.ELF_TEXTS = ((500, 4),), ((600, 12),)
    c.ELF_CODE = digest(exe[:500] + bytes(4) + exe[504:600] + bytes(12) + exe[612:])[1]
    c.SNAPSHOT, c.MIRROR = os.path.join(tmp, 'run', 'setup.json'), os.path.join(tmp, 'mirror')
    c.EDITION = os.path.join(tmp, 'run', 'edition.txt')
    c.SIZES, c.PATCH_SIZES = {a: (300004, 300005) for a in c.ARCHIVES}, (104, 105)
    c.WORDS = (600, b'BCS Bowl\0', b'NY6 Bowl\0')
    elf, disc, game = os.path.join(tmp, 'EBOOT.ELF'), os.path.join(tmp, 'disc'), os.path.join(tmp, 'game')
    usr = os.path.join(disc, 'PS3_GAME', 'USRDIR')
    os.environ.update(NCAA_ELF=elf, NCAA14_DISC=disc, NCAA14_GAME=game)
    sys.argv = ['check_setup.py', '--run']

    def good():
        put(elf, exe); put(os.path.join(usr, 'EBOOT.BIN'), disc_exe)
        put(os.path.join(disc, 'PS3_GAME', 'PARAM.SFO'), param(c.TITLE, '01.00'))
        for a in c.ARCHIVES + (c.PATCH,): put(os.path.join(usr, a), b'BGFA' + b'x' * 300000)
        for d in (game, c.MIRROR): c.shutil.rmtree(os.path.join(d, 'USRDIR', 'DLC'), ignore_errors=True)
        for s in c.SPEECH: put(os.path.join(usr, 'data', 'ps3', 'speech', s, 'samplebanks_dat.sbs'), b'SBKS1')
        put(os.path.join(game, 'PARAM.SFO'), param(c.TITLE, '01.02'))
        put(os.path.join(game, 'USRDIR', 'EBOOT.BIN'), up_exe); put(os.path.join(game, 'USRDIR', 'mcache'), b'new')
        for r in ('PARAM.SFO', r'USRDIR\EBOOT.BIN', r'USRDIR\mcache'):
            with open(os.path.join(game, r), 'rb') as f: put(os.path.join(c.MIRROR, r), f.read())

    good(); assert run(tmp) == (0, '', ''), run(tmp)
    assert os.path.exists(c.SNAPSHOT)

    def expect(change, *words):
        good(); change()
        code, errors, _ = run(tmp)
        assert code == 1 and errors.count(' | ') == 0 and all(w in errors for w in words), (words, errors)

    expect(lambda: os.remove(elf), 'EBOOT.ELF', 'missing')
    expect(lambda: put(elf, disc_exe), 'EBOOT.ELF', 'still the encrypted')
    expect(lambda: put(elf, b'MZ' + exe[2:]), 'EBOOT.ELF', 'not a PS3 program')
    for other in (exe[:-1] + b'!', exe + b'more', exe[:499] + b'!' + exe[500:], exe[:504] + b'!' + exe[505:]):
        expect(lambda: put(elf, other), 'EBOOT.ELF', 'not the v1.02 program')
    good(); put(elf, exe[:500] + b'\0\x34\0\1' + exe[504:])                       # signed again, another SDK number
    assert run(tmp) == (0, '', ''), run(tmp)
    good(); put(elf, exe[:600] + b'NY6 Bowl\0\0\0\0' + exe[612:])                    # a mod's texts
    assert run(tmp) == (0, '', ''), run(tmp)
    expect(lambda: put(elf, exe[:600] + b'NY6 Bowls of' + exe[612:]), 'EBOOT.ELF', 'not the v1.02 program')      # too long for its place
    good(); put(os.path.join(usr, 'EBOOT.BIN'), b'another'); code, errors, notes = run(tmp)   # not used by the game
    assert code == 0 and 'disc EBOOT.BIN is not the original' in notes, (errors, notes)
    good(); run(tmp)
    expect(lambda: os.remove(os.path.join(usr, 'qkl_misc.ast')), 'qkl_misc.ast', 'missing')
    expect(lambda: put(os.path.join(usr, 'qkl_boot.ast'), b''), 'qkl_boot.ast', 'empty')
    expect(lambda: put(os.path.join(usr, 'qkl_patch.ast'), b'PK\3\4junk'), 'qkl_patch.ast', 'not a game archive')
    # The patch archive of the update folder is the one the game opens: with it, the disc folder needs none.
    dlc = lambda data: [put(os.path.join(d, 'USRDIR', 'DLC', 'qkl_patch.ast.edat'), data) for d in (game, c.MIRROR)]
    good(); os.remove(os.path.join(usr, 'qkl_patch.ast')); dlc(b'NPD\0' + b'x' * 100)
    assert run(tmp) == (0, '', ''), run(tmp)
    good(); put(os.path.join(usr, 'qkl_patch.ast'), b'PK\3\4junk'); dlc(b'NPD\0' + b'x' * 100)
    assert run(tmp) == (0, '', ''), run(tmp)
    good(); dlc(b'junk!'); code, errors, _ = run(tmp)
    assert code == 1 and 'qkl_patch.ast.edat' in errors and 'not an encrypted game archive' in errors, errors
    good(); os.remove(os.path.join(usr, 'qkl_patch.ast')); code, errors, notes = run(tmp)      # a game without a patch archive
    assert code == 0 and 'no patch archive' in notes, (errors, notes)
    good(); run(tmp)
    expect(lambda: put(os.path.join(disc, 'PS3_GAME', 'PARAM.SFO'), param('BLES00001', '01.00')), 'BLES00001')
    expect(lambda: [put(os.path.join(d, 'PARAM.SFO'), param(c.TITLE, '01.01')) for d in (game, c.MIRROR)], '01.01', 'expected 01.02')

    def stale():
        put(os.path.join(game, 'USRDIR', 'mcache'), b'newer')
        os.utime(os.path.join(game, 'USRDIR', 'mcache'), (time.time() + 60,) * 2)
    expect(stale, 'out of date', 'mcache')

    good(); put(os.path.join(usr, 'qkl_BOOT.AST'), b'BGFA' + b'y' * 300000)     # a mod, and another case
    code, errors, notes = run(tmp)
    assert code == 0 and 'qkl_boot.ast' in notes.lower() and 'same size, other contents' in notes, (errors, notes)
    assert run(tmp)[2] == ''                                                     # known from now on

    # Which edition the files are: the original game, College Football Revamped, or what does not belong together.
    def edition(archives=300004, patch=None, words=b'BCS Bowl'):
        good(); put(elf, exe[:600] + words + exe[608:])
        for a in c.ARCHIVES: put(os.path.join(usr, a), b'BGFA' + b'x' * (archives - 4))
        if patch: dlc(b'NPD\0' + b'x' * (patch - 4))
        code, errors, notes = run(tmp)
        with open(c.EDITION, encoding='utf-8') as f: kind, version, text = f.read().splitlines()
        sys.argv[1] = '--edition'; os.remove(c.EDITION); assert c.main() == 0; sys.argv[1] = '--run'      # the quick one says the same
        with open(c.EDITION, encoding='utf-8') as f: assert f.read().splitlines() == [kind, version, text]
        assert text.startswith('text=') and len(text) > 20, text
        return code, kind[5:], version[8:], errors, text
    assert edition()[:4] == (0, 'base', '', '')
    assert edition(patch=104)[:4] == (0, 'base', '', '')
    assert edition(300005, 105, b'NY6 Bowl')[:4] == (0, 'cfbr', 'V21', '')
    now = edition(300005, 105); assert now[:4] == (0, 'cfbr', 'V21', '') and 'BCS' in now[4], now                # with EA's program
    assert edition(300009, 109, b'NY6 Bowl')[:4] == (0, 'cfbr', '', '')                                         # an older version of it
    assert edition(300009, 109)[:4] == (0, 'changed', '', '')
    now = edition(300004, 105); assert now[:2] == (1, 'half') and 'update folder is from College' in now[3], now
    now = edition(300005, 104); assert now[:2] == (1, 'half') and 'disc folder is from College' in now[3], now
    good(); os.remove(os.path.join(usr, 'qkl_misc.ast')); assert c.edition() == ('', '', '')

    os.environ['NCAA14_DISC'] = os.path.join(disc, 'PS3_GAME')
    assert 'PS3_GAME folder itself' in run(tmp)[1]
print('check_setup: every bad file is named')
