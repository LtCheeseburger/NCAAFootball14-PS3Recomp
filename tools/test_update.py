"""update.py on made-up releases. GitHub is a function here: nothing goes to the network."""
import contextlib, hashlib, io, json, os, shutil, subprocess, sys, tempfile, zipfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import update as u

OLD = {'ncaa14.exe': 'old game', 'recipe.txt': 'r1', 'tools/run_game.bat': 'same', 'tools/update.py': 'old', 'tools/gone.py': 'x', 'NCAA14-Launcher.exe': 'old launcher', 'game/dll/a.h': 'h'}
NEW = {**OLD, 'ncaa14.exe': 'new game', 'tools/update.py': 'new', 'NCAA14-Launcher.exe': 'new launcher', 'tools/more/b.py': 'b'}; del NEW['tools/gone.py']
PLAYER = {'game.dll': 'made here', 'game.dll.txt': 'r1 avx2', 'game/disc/PS3_GAME/x': 'disc', 'game/EBOOT.ELF': 'e', 'mods/cfbr/mod.json': '{}', 'run/launcher.txt': 'paths', 'my notes.txt': 'n'}


def put(top, files):
    for r, text in files.items():
        p = os.path.join(top, *r.split('/')); os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'w') as f: f.write(text)


def tree(top):
    out = {}
    for r in u.files_of(top):
        with open(os.path.join(top, r)) as f: out[r] = f.read()
    return out


def info(tag, built, files): return json.dumps({'tag': tag, 'built': built, 'files': sorted([*files, 'release.json'])})


def main():
    with tempfile.TemporaryDirectory() as t:
        u.ROOT = os.path.join(t, 'play')
        before = {**OLD, 'release.json': info('T-1', '2026-12-31T08:00:00Z', OLD), **PLAYER}
        def fresh(): shutil.rmtree(u.ROOT, ignore_errors=True); put(u.ROOT, before)
        def release(tag, when, files, name=None, digest=None, **more):
            b = io.BytesIO()
            with zipfile.ZipFile(b, 'w') as z:
                for r, text in files.items(): z.writestr(f'NCAA14-{tag}/{r}', text)
            name = name or f'NCAA14-{tag}.zip'; web[u.FILES + f'{tag}/{name}'] = b.getvalue()
            return dict(tag_name=tag, draft=False, prerelease=True, published_at=when, assets=[dict(name='SHA256SUMS.txt', size=1, digest=None, browser_download_url='x'),
                        dict(name=name, size=len(b.getvalue()), digest='sha256:' + (digest or hashlib.sha256(b.getvalue()).hexdigest()), browser_download_url=u.FILES + f'{tag}/{name}')], **more)
        web = {}
        def fetch(url, out=None, size=0):
            if url not in web: raise u.Stop('GitHub could not be reached: no network')
            if out:
                with open(out, 'wb') as f: f.write(web[url])
            return web[url]
        real, u.curl = u.curl, fetch
        def run(*args):
            with contextlib.redirect_stdout(io.StringIO()) as s: code = u.main(list(args))
            return code, [l for l in s.getvalue().splitlines() if not l.startswith('@progress')]
        def site(*all): web[u.LIST] = json.dumps(all).encode()
        new = {**NEW, 'release.json': info('T-2', '2027-01-01T08:00:00Z', NEW)}
        first, second = release('T-1', '2026-12-31T09:00:00Z', OLD), release('T-2', '2027-01-01T09:00:00Z', new)

        fresh(); assert run('check') == (1, ['@failed GitHub could not be reached: no network'])
        site(first); assert run('check') == (0, ['@current T-1', '@done'])
        site(release('T-0', '2026-12-01T00:00:00Z', OLD), {**second, 'draft': True}, release('v0.1', '2027-02-01T00:00:00Z', OLD, name='Other.zip'), first); assert run('check')[1][0] == '@current T-1'
        site(first, second); assert run('check') == (0, [f'@update T-2 {second["assets"][1]["size"]}', '@done'])
        assert tree(u.ROOT) == before                                  # looking changes nothing

        assert run('get', 'T-2') == (0, ['@step Downloading T-2', '@step Unpacking T-2', '@ready T-2 5 0', '@done'])
        assert {k: v for k, v in tree(u.ROOT).items() if not k.startswith('update/')} == before
        assert run('apply')[0] == 0
        shutil.rmtree(os.path.join(u.ROOT, 'update')); assert tree(u.ROOT) == {**new, **PLAYER}
        assert run('check')[1][0] == '@current T-2' and run('apply')[1] == ['@failed There is no downloaded update.']

        # Another recipe: setup has to run again, and the launcher says so first.
        fresh(); site(first, release('T-2', '2027-01-01T09:00:00Z', {**new, 'recipe.txt': 'r2'})); assert run('get', 'T-2')[1][2] == '@ready T-2 6 1'

        # Refused, with the folder as it was.
        for files, more, why in (({**new, 'run/launcher.txt': 'x'}, {}, 'run/launcher.txt'), ({**new, 'game/disc/x': 'x'}, {}, 'game/disc/x'), ({**new, 'game.dll': 'x'}, {}, 'game.dll'), ({**new, '../x': 'x'}, {}, '../x'),
                                 ({k: v for k, v in new.items() if k != 'ncaa14.exe'}, {}, 'no ncaa14.exe'), (new, {'digest': '0' * 64}, 'checksum'), ({**new, 'release.json': info('T-9', '', NEW)}, {}, 'T-9')):
            fresh(); site(first, release('T-2', '2027-01-01T09:00:00Z', files, **more))
            code, said = run('get', 'T-2'); assert code == 1 and why in said[-1], (why, said)
            assert run('apply')[0] == 1
            shutil.rmtree(os.path.join(u.ROOT, 'update')); assert tree(u.ROOT) == before

        # A file that cannot be replaced: everything goes back. Windows keeps this one in place while it is open.
        if os.name == 'nt':
            fresh(); site(first, release('T-2', '2027-01-01T09:00:00Z', new)); assert run('get', 'T-2')[0] == 0
            with open(os.path.join(u.ROOT, 'tools', 'update.py')): code, said = run('apply')
            assert code == 1 and 'put back' in said[-1], said
            assert {k: v for k, v in tree(u.ROOT).items() if not k.startswith('update/')} == before
            # A program that runs is replaced all the same.
            exe = os.path.join(u.ROOT, 'ncaa14.exe'); shutil.copyfile(os.path.join(os.environ['SystemRoot'], 'System32', 'waitfor.exe'), exe)
            p = subprocess.Popen([exe, '/t', '30', 'ncaa14test'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                assert run('get', 'T-2')[0] == 0 and run('apply') == (0, ['@step Putting the new files in place', '@done']) and p.poll() is None
                with open(exe) as f: assert f.read() == 'new game'
            finally: p.kill(); p.wait()
        os.remove(os.path.join(u.ROOT, 'release.json')); assert 'not a release' in run('check')[1][0]
        # curl itself, without a network: an address that is not https is refused.
        if os.name == 'nt':
            try: real('http://127.0.0.1:9/'); raise AssertionError('http accepted')
            except u.Stop as e: assert 'could not be reached' in str(e), e
    print('update: ok')


if __name__ == '__main__':
    main()
