"""tools/install_cfbr.py: College Football Revamped goes over the copy of the game files. Made-up files; no game needed."""
import gc, json, os, sys, tempfile, time, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import check_setup, copy_game, install_cfbr as c, setup_game

ARCHIVE, PATCH = 'PS3_GAME/USRDIR/qkl_boot.ast', 'USRDIR/DLC/qkl_patch.ast.edat'
quiet = lambda *a: None


def put(path, data, when=None):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f: f.write(data)
    if when: os.utime(path, (when, when))


def tree(folder):
    out = {}
    for d, _, names in os.walk(folder):
        for n in names:
            with open(os.path.join(d, n), 'rb') as f: out[os.path.relpath(os.path.join(d, n), folder).replace(os.sep, '/')] = f.read()
    return out


def pack(path, files, **about):
    with zipfile.ZipFile(path, 'w') as z:
        z.writestr('mod.json', json.dumps(dict(format=1, game='BLUS31159 01.02', id='cfbr', name='College Football Revamped', version='V21') | about))
        for n, d in files.items(): z.writestr(n, d)
    return path


def bad(path, *words):
    try: c.Install(path, root)
    except c.Bad as e: assert all(w in str(e) for w in words), e
    else: raise AssertionError(f'{path} was taken')


with tempfile.TemporaryDirectory() as t:
    root, disc, update, elf = (os.path.join(t, n) for n in ('My copy', 'own/disc', 'own/update', 'own/EBOOT.ELF'))
    setup_game.ROOT = copy_game.ROOT = root; os.makedirs(root)
    old = time.time() - 1e8
    for path, data in {f'{disc}/{ARCHIVE}': b'BGFA original', f'{disc}/PS3_GAME/USRDIR/qkl_fe2ig.ast': b'BGFA stays', f'{disc}/PS3_GAME/PARAM.SFO': b'sfo', f'{update}/{PATCH}': b'NPD original',
                       f'{update}/USRDIR/DLC/EA.edat': b'of the game', elf: b'\x7fELF'}.items(): put(path, data, old)
    mine, at = tree(f'{t}/own'), copy_game.places(root)
    roster = 'saves/BLUS31159-ROSTER-X/USR-DATA'
    v21 = pack(f'{t}/cfbr-v21.cfbrmod', {f'disc/{ARCHIVE}': b'BGFA Revamped, longer', f'update/{PATCH}': b'NPD Revamped', 'update/USRDIR/DLC/ONLY21.edat': b'21', 'update/USRDIR/DLC/EA.edat': b'by V21',
                                         'update/USRDIR/EBOOT.BIN': b'program', 'readme.txt': b'hello', roster: b'roster'})
    theirs = {'game files': {ARCHIVE: b'BGFA Revamped, longer', 'PS3_GAME/USRDIR/qkl_fe2ig.ast': b'BGFA stays', 'PS3_GAME/PARAM.SFO': b'sfo'}}

    # Everything through setup's own steps, without a compiler: --copy-only.
    checked = []
    def setup(file='', code=0, **env):
        """What setup says; the launcher's folders move as it does."""
        for k in list(os.environ):
            if k.startswith('NCAA'): del os.environ[k]
        os.environ.update({'NCAA14_DISC': place['disc'], 'NCAA14_GAME': place['update'], 'NCAA_ELF': place['elf']} | ({'NCAA_CFBR': file} if file else {}) | env)
        said = []
        setup_game.say = said.append; setup_game.EST = setup_game.Estimate(out=said.append)
        setup_game.run = lambda cmd, **_: (checked.append(dict(os.environ)), (code, []))[1]
        sys.argv = ['setup_game.py'] + ([] if 'NCAA_COPY_GAME' in env else ['--copy-only'])
        try: setup_game.main()
        except SystemExit: pass
        for l in said:
            if l.startswith('@folder '): _, kind, path = l.split(' ', 2); place[kind] = path
        return said
    own = {'disc': disc, 'update': update, 'elf': elf}
    place = dict(own)
    said = setup(v21)
    assert said[-1] == '@done' and place == at, said
    assert [l for l in said if l.startswith('@step')] == ['@step Checking your game files', '@step Copying your game files', '@step Installing College Football Revamped V21 over the copy'], said
    assert tree(at['disc']) == theirs['game files'], tree(at['disc'])
    assert tree(at['update']) == {PATCH: b'NPD Revamped', 'USRDIR/DLC/ONLY21.edat': b'21', 'USRDIR/DLC/EA.edat': b'by V21'}
    assert tree(f'{root}/game/built-in/saves') == {roster[6:]: b'roster'} and c.whole(root) and c.title(root) == 'College Football Revamped V21'
    assert tree(f'{t}/own') == mine                                         # only read
    assert checked[-1].get('NCAA_CFBR') is None and checked[-1]['NCAA14_DISC'] == at['disc']       # the check at the end is on the finished files

    # Again, from the folder game, as the launcher names it now: nothing to do. What the game made and the rosters that the launcher took stay as they are.
    put(f'{at["update"]}/USRDIR/mcache', b'made by the game'); c.shutil.rmtree(f'{root}/game/built-in/saves')
    before = tree(root)
    for file in (v21, ''): assert setup(file)[-1] == '@done' and tree(root) == before, file
    # Only one of the player's own folders chosen again, without the mod: that half would not fit the other.
    place = at | {'disc': disc}; assert setup()[-1] == '@done' and tree(at['disc']) == theirs['game files']

    # An install that was stopped is known as such, and continues: a file that is there is not unpacked again.
    place = dict(at); listed = open(f'{root}/game/built-in/files.txt', encoding='utf-8').read()
    os.remove(f'{root}/game/built-in/mod.json'); put(f'{root}/game/built-in/files.txt', listed.split('\n')[0].encode() + b'\n12 abc')
    os.environ.update(NCAA14_DISC=at['disc'], NCAA14_GAME=at['update'])
    assert check_setup.edition()[0] == 'half' and 'stopped' in check_setup.edition()[2]
    job = c.Install(v21, root); assert ARCHIVE not in ' '.join(job.todo) and len(job.todo) == 4, job.todo
    job.zip.close()
    assert setup(v21)[-1] == '@done' and c.whole(root) and tree(at['update']) == {PATCH: b'NPD Revamped', 'USRDIR/DLC/ONLY21.edat': b'21', 'USRDIR/DLC/EA.edat': b'by V21'}     # and mcache is gone

    # The edition: from what setup put there. A change by hand, as ASTra makes it, leaves it Revamped; EA's own archives do not.
    os.environ.update(NCAA14_DISC=at['disc'], NCAA14_GAME=at['update'])
    assert check_setup.edition()[:2] == ('cfbr', 'V21'), check_setup.edition()
    put(f'{at["disc"]}/{ARCHIVE}', b'BGFA by hand'); assert check_setup.edition()[0] == 'cfbr'
    sizes, check_setup.SIZES = check_setup.SIZES, {'qkl_boot.ast': (12, 21), 'qkl_fe2ig.ast': (10, 11)}
    assert check_setup.edition()[:1] != ('cfbr',), check_setup.edition()
    check_setup.SIZES = sizes
    assert setup(v21)[-1] == '@done' and tree(at['disc']) == theirs['game files']       # and setup puts it right

    # A newer version: what only the old one had goes, a file of the game that it does not have stays. In the folder mods it is switched off.
    put(f'{root}/mods/mods.txt', b'on cfbr\non other\n')
    v22 = pack(f'{t}/cfbr-v22.cfbrmod', {f'disc/{ARCHIVE}': b'BGFA 22', f'update/{PATCH}': b'NPD 22', 'update/USRDIR/DLC/ONLY22.edat': b'22'}, version='V22')
    assert setup(v22)[-1] == '@done'
    assert tree(at['update']) == {PATCH: b'NPD 22', 'USRDIR/DLC/ONLY22.edat': b'22', 'USRDIR/DLC/EA.edat': b'by V21'}, tree(at['update'])
    assert tree(f'{root}/mods')['mods.txt'].split() == b'off cfbr on other'.split() and check_setup.edition()[1] == 'V22'
    place = dict(own); assert setup(v22)[-1] == '@done' and tree(at['update'])['USRDIR/DLC/EA.edat'] == b'of the game'      # with the player's own folders it comes back

    # Back to the original game: the own folders, and no file of the mod. ASTra writes files anew: one with a new date is still the mod's, and one that
    # was changed is set aside, because the original game has no use for it.
    v23 = pack(f'{t}/cfbr-v23.cfbrmod', {f'disc/{ARCHIVE}': b'BGFA 23', f'update/{PATCH}': b'NPD 23', 'update/USRDIR/DLC/LIST.edat': b'list', 'update/USRDIR/DLC/PART.edat': b'part'}, version='V23')
    place = dict(at); assert setup(v23)[-1] == '@done'
    put(f'{at["update"]}/USRDIR/DLC/PART.edat', b'part', old); put(f'{at["update"]}/USRDIR/DLC/LIST.edat', b'mine', old)
    place = dict(own); said = setup(); aside = tree(f'{root}/game/set-aside')
    assert [(k.split('/', 1)[1], v) for k, v in aside.items()] == [('update/USRDIR/DLC/LIST.edat', b'mine')] and any('1 that you had changed' in l for l in said), (aside, said)
    assert said[-1] == '@done' and tree(f'{root}/game/disc') == {k[5:]: v for k, v in mine.items() if k.startswith('disc/')}, said
    assert tree(at['update']) == {k[7:]: v for k, v in mine.items() if k.startswith('update/')} and not os.path.exists(f'{root}/game/built-in')
    assert check_setup.built_in(at['disc']) is None and tree(f'{t}/own') == mine

    # Without the copy there is nothing it may go over.
    place = dict(own); said = setup(v21, NCAA_COPY_GAME='0')
    assert said[-1].startswith('@failed') and 'copy first' in said[-1] and tree(f'{t}/own') == mine and not os.path.exists(f'{root}/game/built-in'), said

    # Files that are not it, or not whole.
    bad(f'{t}/none.cfbrmod', 'not there'); put(f'{t}/x.cfbrmod', b'PK junk'); bad(f'{t}/x.cfbrmod', 'not a whole')
    bad(pack(f'{t}/other.cfbrmod', {'update/a': b''}, id='other'), 'button Mods'); bad(pack(f'{t}/new.cfbrmod', {'update/a': b''}, format=2), 'newer version')
    bad(pack(f'{t}/up.cfbrmod', {'update/../../a': b''}), 'file name'); bad(pack(f'{t}/single.cfbrmod', {'assets/a.dds': b''}), 'assets')
    raw = bytearray(open(v21, 'rb').read()); raw[raw.index(b'NPD Revamped')] ^= 1; put(f'{t}/hurt.cfbrmod', bytes(raw))
    place = dict(at); said = setup(f'{t}/hurt.cfbrmod')
    assert said[-1].startswith('@failed') and 'damaged' in said[-1] and not c.whole(root), said
    assert tree(at['update'])[PATCH] == b'NPD original'                     # a damaged file never takes the place of a good one
    assert setup(v21)[-1] == '@done' and c.whole(root)
    gc.collect()                                                            # Windows keeps an open file
print('install_cfbr: ok')
