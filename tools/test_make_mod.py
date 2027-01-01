"""make_mod.py on made-up files: a folder, and a package built like the ones of mod installers."""
import hashlib, json, os, struct, sys, tempfile, zipfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_mod as m


def package(files):
    digest = bytes(range(3, 19))
    names = body = table = b''
    start = len(files) * 32 + sum(-(-len(n) // 16) * 16 for n, _ in files)
    for name, data in files:
        table += struct.pack('>IIQQII', len(files) * 32 + len(names), len(name), start + len(body), len(data or b''), 4 if data is None else 3, 0)
        names += name.encode().ljust(-(-len(name) // 16) * 16, b'\0'); body += (data or b'').ljust(-(-len(data or b'') // 16) * 16, b'\0')
    plain = table + names + body
    data = m.keystream_xor((digest[:8] * 2 + digest[8:] * 2 + bytes(24), 0, plain))
    head = bytearray(0x80); head[:8] = b'\x7fPKG\0\0\0\1'; head[0x14:0x18] = struct.pack('>I', len(files))
    head[0x18:0x30] = struct.pack('>QQQ', 0x80 + len(data) + 64, 0x80, len(data)); head[0x60:0x70] = digest
    whole = bytes(head) + data + bytes(32)
    return whole + hashlib.sha1(whole).digest() + bytes(12)


def main():
    m.CHUNK = 4096                                  # files cross the pieces
    big = bytes(i * 31 % 251 for i in range(30000))
    about = dict(id='x', name='X', version='1')
    with tempfile.TemporaryDirectory() as t:
        src, out = os.path.join(t, 'a.pkg'), os.path.join(t, 'a.cfbrmod')
        pkg = package([('../../disc', None), ('../../disc/Any name/PS3_GAME/USRDIR/qkl_boot.ast', big), ('../../game/BLUS31159/USRDIR/EBOOT.BIN', b'program'),
                       ('../../game/BLUS31159/USRDIR/hdcache/__v', b''), ('../../game/BLUS31159/USRDIR/DLC/a.edat', b'seventeen bytes!!'),
                       ('../../home/00000001/savedata/BLUS31159-R/USR-DATA', b'roster'), ('../../game/NPUB00000/x', b'another game')])
        with open(src, 'wb') as f: f.write(pkg)
        n, size, left = m.make(src, out, about, 2)
        assert (n, size) == (4, len(big) + 23) and left == ['game/BLUS31159/USRDIR/EBOOT.BIN', 'game/NPUB00000/x'], (n, size, left)
        with zipfile.ZipFile(out) as z:
            assert z.testzip() is None and z.namelist()[0] == 'mod.json'
            assert json.loads(z.read('mod.json')) == dict(format=1, game='BLUS31159 01.02', **about)
            got = {i: z.read(i) for i in z.namelist()[1:]}
        want = {'disc/PS3_GAME/USRDIR/qkl_boot.ast': big, 'update/USRDIR/hdcache/__v': b'', 'update/USRDIR/DLC/a.edat': b'seventeen bytes!!', 'saves/BLUS31159-R/USR-DATA': b'roster'}
        assert got == want, got.keys()
        # The same files from a folder give the same package, apart from their order.
        want['assets/a/Jersey.ast'] = b'jersey'
        for p, b in {**want, 'update/USRDIR/EBOOT.BIN': b'program', 'notes.txt': b'x'}.items():
            p = os.path.join(t, 'f', *p.split('/')); os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, 'wb') as f: f.write(b)
        n, _, left = m.make(os.path.join(t, 'f'), out, about)
        with zipfile.ZipFile(out) as z: assert {i: z.read(i) for i in z.namelist()[1:]} == want and left == ['update/USRDIR/EBOOT.BIN']
        # What a single file replaces: by the number made from its name, in an archive or in a DLC folder.
        game = os.path.join(t, 'f', 'game'); k = m.number('assets/a/JERSEY.ast'); d = b'type' + b''.join(struct.pack('<BBQ', 0, 0, n) + bytes(7) for n in (k, 5))
        for p, b in {'disc/PS3_GAME/USRDIR/qkl_boot.AST': b'BGFA1.05' + struct.pack('<IIQQ', 0, 2, 64, len(d)) + bytes([0, 1, 8, 3, 2, 2, 0, 0]) + struct.pack('<II', 1, 0) + bytes(16) + d, 'update/USRDIR/DLC/P1/helmet.ast.edat': b'', 'update/USRDIR/hdcache/hdcache.ast': b''}.items():
            p = os.path.join(game, *p.split('/')); os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'wb').write(b)
        assert m.contents(game) == {k: ['qkl_boot.ast'], 5: ['qkl_boot.ast'], m.number('HELMET.ast'): ['P1']} and m.number(f'__ASSET__{k:016x}.ast') == k
        # A damaged package leaves nothing behind.
        bad = bytearray(pkg); bad[-200] ^= 1
        with open(src, 'wb') as f: f.write(bad)
        os.remove(out)
        try: m.make(src, out, about, 2); raise AssertionError('accepted')
        except SystemExit as e: assert 'checksum' in str(e), e
        assert sorted(os.listdir(t)) == ['a.pkg', 'f']
    print('make_mod: ok')


if __name__ == '__main__':
    main()
