"""tools/copy_game.py: the game files go into the folder game, and the player's own are only read. Made-up files; no game needed."""
import importlib.util, json, os, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('copy_game', os.path.join(HERE, 'copy_game.py'))
c = importlib.util.module_from_spec(spec); spec.loader.exec_module(c)


def put(path, data, when=None):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f: f.write(data)
    if when: os.utime(path, (when, when))


def tree(folder):
    out = {}
    for d, _, names in os.walk(folder):
        for n in names:
            p = os.path.join(d, n)
            with open(p, 'rb') as f: out[os.path.relpath(p, folder).replace(os.sep, '/')] = (f.read(), os.path.getmtime(p))
    return out


quiet = lambda *a: None
with tempfile.TemporaryDirectory() as t:
    root, own, disc, update, elf = (os.path.join(t, n) for n in ('My copy', 'own', 'own/disc', 'own/update', 'own/EBOOT.ELF'))
    old = time.time() - 1e8
    for rel, data in {'PS3_DISC.SFB': b'sfb', 'PS3_UPDATE/PS3UPDAT.PUP': b'console', 'PS3_GAME/PARAM.SFO': b'sfo', 'PS3_GAME/USRDIR/EBOOT.BIN': b'exe',
                      'PS3_GAME/USRDIR/qkl_misc.AST': os.urandom(3 << 20), 'PS3_GAME/USRDIR/qkl_misc.ast.og': b'backup',
                      'PS3_GAME/USRDIR/data/ps3/speech/PA/samplebanks_dat.sbs': b'SBKS'}.items(): put(f'{disc}/{rel}', data, old)
    for rel, data in {'PARAM.SFO': b'sfo2', 'USRDIR/mcache': b'list', 'USRDIR/DLC/qkl_patch.ast.edat': b'NPD', 'USRDIR/DLC/qkl_patch.ast.edat.dec': b'x',
                      'USRDIR/mod.txt': b'm'}.items(): put(f'{update}/{rel}', data, old)
    put(elf, b'\x7fELF', old); put(f'{root}/tools/x', b'')
    mine, at = tree(own), c.places(root)
    size = lambda: sum(len(d) for d, _ in tree(f'{root}/game').values())

    parts = []
    job = c.Copy(disc, update, elf, root)
    assert job.need == 3 + 3 + 3 + (3 << 20) + 4 + 4 + 3 + 1 + 4, job.need
    assert job.run(parts.append, quiet) == at and parts == sorted(parts) and abs(parts[-1] - 1) < 1e-9
    assert sorted(tree(at['disc'])) == ['PS3_DISC.SFB', 'PS3_GAME/PARAM.SFO', 'PS3_GAME/USRDIR/EBOOT.BIN', 'PS3_GAME/USRDIR/data/ps3/speech/PA/samplebanks_dat.sbs', 'PS3_GAME/USRDIR/qkl_misc.AST']
    assert sorted(tree(at['update'])) == ['PARAM.SFO', 'USRDIR/DLC/qkl_patch.ast.edat', 'USRDIR/mod.txt']
    for kind, src in (('disc', disc), ('update', update)):
        for rel, (data, when) in tree(at[kind]).items(): assert data == mine[f'{os.path.basename(src)}/{rel}'][0] and abs(when - old) <= 2, rel
    assert tree(own) == mine                                                    # only read

    # From here on the files are the program's own: nothing to copy, and nothing of them is touched.
    here = c.Copy(at['disc'], at['update'], at['elf'], root)
    assert here.need == 0 and not here.parts and here.run(say=quiet) == at
    assert c.Copy(disc, update, elf, root).need == 0                            # the same folders again

    # A copy that was stopped in the middle of a file: that file is copied again, the others are not.
    put(f'{at["disc"]}/PS3_GAME/USRDIR/qkl_misc.AST', b'half'); put(f'{at["disc"]}/PS3_GAME/USRDIR/qkl_misc.AST.copying', b'ha')
    job = c.Copy(disc, update, elf, root); assert job.need == 3 << 20; job.run(say=quiet)
    assert not [n for n in tree(f'{root}/game') if n.endswith(('.copying', '.part'))]

    # Another update folder: what only the first one had goes, with what the game made from it. The player's own changes stay.
    game = at['update']
    put(f'{game}/USRDIR/mcache', b'made by the game'); put(f'{game}/USRDIR/DLC/qkl_patch.ast.edat.dec', b'made by the game'); put(f'{game}/USRDIR/added.txt', b'by hand')
    # Its PARAM.SFO has the size and the date of the first one.
    other = os.path.join(t, 'own2', 'update'); put(f'{other}/PARAM.SFO', b'sfo3', old); put(f'{other}/USRDIR/DLC/qkl_patch.ast.edat', b'NPD other', old + 50)
    c.Copy(disc, other, elf, root).run(say=quiet)
    assert {k: v[0] for k, v in tree(game).items()} == {'PARAM.SFO': b'sfo3', 'USRDIR/DLC/qkl_patch.ast.edat': b'NPD other', 'USRDIR/added.txt': b'by hand'}, tree(game)
    with open(job.list, encoding='utf-8') as f: assert set(json.load(f)) == {'disc', 'update', 'elf'}

    # run_game.bat: without any folder set it takes the copy, and the game writes there. A player's own folder gets a working copy.
    bat = open(os.path.join(HERE, 'run_game.bat'), encoding='utf-8').read()
    put(f'{root}/tools/run_game.bat', bat.encode())
    put(f'{root}/tools/make_hdd0_view.py', open(os.path.join(HERE, 'make_hdd0_view.py'), 'rb').read())
    put(f'{root}/fake.bat', b'@echo HDD0=%PS3_HDD0_ROOT%\r\n@echo DISC=%PS3_VFS_ROOT%\r\n@echo ELF=%~2\r\n')
    env = {k: v for k, v in os.environ.items() if not k.startswith(('NCAA', 'PS3_', 'RSX_', 'GCM_'))} | dict(NCAA_SKIP_CHECK='1', NCAA_LAUNCHER=f'"{os.path.join(root, "fake.bat")}"', PS3_GAMEDATA_ROOT=os.path.join(t, 'saves'))
    def start(**more):
        r = subprocess.run(['cmd', '/d', '/c', os.path.join(root, 'tools', 'run_game.bat')], env=env | more, capture_output=True, text=True)
        said = dict(l.split('=', 1) for l in r.stdout.splitlines() if '=' in l)
        assert set(said) >= {'HDD0', 'DISC', 'ELF'}, r.stdout + r.stderr
        return {k: os.path.normcase(os.path.normpath(v.strip())) for k, v in said.items()}
    is_at = lambda p: os.path.normcase(os.path.normpath(p))
    got = start()
    assert got['HDD0'] == is_at(f'{root}/game/dev_hdd0') and got['DISC'] == is_at(at['disc']) and got['ELF'] == is_at(at['elf']), got
    assert not os.path.exists(f'{root}/run/dev_hdd0')
    got = start(NCAA14_GAME=at['update'].upper(), NCAA14_DISC=at['disc'])       # as the launcher names it
    assert got['HDD0'] == is_at(f'{root}/game/dev_hdd0') and not os.path.exists(f'{root}/run/dev_hdd0'), got
    got = start(NCAA14_GAME=update, NCAA14_DISC=disc, NCAA_ELF=elf)
    assert got['HDD0'] == is_at(f'{root}/run/dev_hdd0') and got['DISC'] == is_at(disc) and got['ELF'] == is_at(elf), got
    assert os.path.isfile(f'{root}/run/dev_hdd0/game/BLUS31159/PARAM.SFO')
    assert tree(own) == mine
print('copy_game: ok')
