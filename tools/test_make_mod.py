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


def archive(files):
    """A small archive, each file with the type of its kind."""
    table, data, types = b'', b'', list(m.KINDS)
    for n, b in files.items():
        kind = {b'BGFA': 0, b'DB\0\x08': 2}.get(b[:4], 1)
        table += struct.pack('<BBQ', 0, kind, n) + len(data).to_bytes(3, 'little') + len(b).to_bytes(2, 'little') + bytes(2); data += b
    table = bytearray(b''.join(types) + table)
    for i in range(len(files)): at = 12 + 17 * i + 10; table[at:at + 3] = (int.from_bytes(table[at:at + 3], 'little') + 64 + len(table)).to_bytes(3, 'little')
    return b'BGFA1.05' + struct.pack('<IIQQ', 0, len(files), 64, len(table)) + bytes([0, 1, 8, 3, 2, 2, 0, 0]) + struct.pack('<II', 3, 0) + bytes(16) + bytes(table) + data


def checks(t):
    """What the game would leave out is found before the mod is packed."""
    top = os.path.join(t, 'g'); pack = archive({m.number('S.x'): b'x' * 300})
    def put(files):
        for p, b in files.items(): p = os.path.join(top, *p.split('/')); os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'wb').write(b)
    lst = lambda *big, team='Home', scene='s': ''.join(['<?xml version="1.0"?><root><officialType name="Home"/>', *(f'<part name="a" type="jersey"><bigfile name="{b}"/><scene name="{scene}"/><official name="{team}"/></part>' for b in big), '</root>']).encode()
    put({'game/disc/PS3_GAME/USRDIR/qkl_boot.ast': archive({m.number(n + '.x'): b for n, b in {'UGA_MixAndMatch': lst('J1'), 'J1': pack, 'TEXT': b'<a/>', 'TEAMS': b'DB\0\x08..'}.items()}), 'below/assets/J9.ast': pack})
    kinds, sizes = {}, {}; has = {**m.contents(os.path.join(top, 'game'), kinds, sizes), **m.contents(os.path.join(top, 'below'), kinds, sizes)}
    assert len(has) == 5 and kinds[m.number('J1.x')] == 'a package' and sizes[m.number('J1.x')] == len(pack) and has[m.number('J9.x')] == ['below']
    put({'good/assets/' + n: b for n, b in {'UGA_MixAndMatch.xml': lst('J1', 'NEW', 'J9'), 'deep/new.ast': pack, 'TEAMS.ast': b'DB\0\x08new', 'readme.txt': b'', '.DS_Store': b'x', 'UGA_Pack_Me_MixAndMatch.xml': lst('J1')}.items()})
    assert m.check(os.path.join(top, 'good'), has, kinds, sizes) == ([], [])
    put({'bad/assets/' + n: b for n, b in {'J1.ast': pack[:-1], 'sub/j1.AST': pack, 'TEXT.ast': pack, 'TEAMS.ast': b'x', 'EMPTY.ast': b'', 'NEW.ast': b'DDS picture', 'LOCKED.ast.edat': b'NPD\0', 'NO_Pack1_MixAndMatch.xml': lst('J1'),
         'UGA_MixAndMatch.xml': lst('J1', 'GONE', team='Away'), 'J9.ast': b'BGFA'}.items()})
    wrong, maybe = m.check(os.path.join(top, 'bad'), has, kinds, sizes)
    put({'model/assets/UGA_MixAndMatch.xml': lst('NEW', scene='OTHER'), 'model/assets/NEW.ast': pack})
    w = m.check(os.path.join(top, 'model'), has, kinds, sizes); assert len(w[0]) == 1 and 'NEW has no OTHER in it' in w[0][0] and not w[1], w
    for name, why in {'J1.ast': 'cut off', 'sub/j1.AST': 'twice', 'TEXT.ast': 'not a text', 'TEAMS.ast': 'not a file of tables', 'EMPTY.ast': 'empty', 'NEW.ast': 'neither', 'NO_Pack1_MixAndMatch.xml': 'no team NO'}.items():
        assert any(w.startswith('assets/' + name) and why in w for w in wrong), (name, wrong)
    assert len(wrong) == 7 and len(maybe) == 3 and 'encrypted' in maybe[0] and 'GONE' in maybe[1] and 'Away' in maybe[2], (wrong, maybe)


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
        checks(t)
        # A damaged package leaves nothing behind.
        bad = bytearray(pkg); bad[-200] ^= 1
        with open(src, 'wb') as f: f.write(bad)
        os.remove(out)
        try: m.make(src, out, about, 2); raise AssertionError('accepted')
        except SystemExit as e: assert 'checksum' in str(e), e
        assert sorted(os.listdir(t)) == ['a.pkg', 'f', 'g']
    print('make_mod: ok')


if __name__ == '__main__':
    main()
