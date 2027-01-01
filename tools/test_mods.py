"""The mod loader (game/mods.cpp) on made-up folders: which file is opened, and how a folder is listed."""
import os, shutil, struct, subprocess, sys, tempfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE)
MSYS = r'C:\msys64\ucrt64\bin'
cxx = os.environ.get('CXX') or (os.path.join(MSYS, 'g++.exe') if os.path.exists(os.path.join(MSYS, 'g++.exe')) else shutil.which('g++'))
MAIN = r'''
#include <stdio.h>
#include <string.h>
#include "ps3emu/vfs_layer.h"
#include "mods.h"
const ps3_vfs_layer* ps3_vfs_over = nullptr;      /* "C" from the header */
int main(int n, char** a)            /* disc update, then "path", "list:folder", "read:file", "mods" or "flip:mod": what the Mods screen does */
{
    ncaa_mods_start(a[1], a[2]);
    printf("%s\n", ncaa_mods_names());
    for (int i = 3; i < n; i++) {
        if (!strcmp(a[i], "words")) {          /* the program's texts, each at 16 bytes */
            char b[64] = { 0 }; strcpy(b + 16, "BCS Bowl"); strcpy(b + 32, "Media"); strcpy(b + 48, "BCS Rankings");
            ncaa_mods_words((unsigned char*)b, sizeof b); printf("%s|%s|%s\n", b + 16, b + 32, b + 48); continue;
        }
        if (!strcmp(a[i], "mods") || !strncmp(a[i], "flip:", 5)) {
            auto all = ncaa_mods_list();
            for (auto& m : all) { if (m.id == a[i] + 5 && a[i][4] == ':') m.on = !m.on; printf("%s=%s=%d%d|", m.id.c_str(), m.name.c_str(), m.on, m.good); }
            printf("%s\n", a[i][4] == ':' && !ncaa_mods_save(all) ? "not saved" : ncaa_mods_changed(all) ? "changed" : "same");
            continue;
        }
        if (!strncmp(a[i], "read:", 5)) {      /* the file as the game sees it, in pieces of 7 bytes, as hex */
            char p[1024]; snprintf(p, sizeof p, "%s", a[i] + 5); ps3_vfs_over->path(p, sizeof p);
            FILE* f = fopen(p, "rb"); void* v = ps3_vfs_over->file(p); fseek(f, 0, SEEK_END); const uint64_t size = v ? ps3_vfs_over->size(v) : ftell(f);
            for (uint64_t at = 0; at < size; at += 7) {
                unsigned char b[7]; fseek(f, (long)at, SEEK_SET); size_t got = fread(b, 1, 7, f); if (v) got = ps3_vfs_over->read(v, at, b, 7, got);
                for (size_t k = 0; k < got; k++) printf("%02x", b[k]);
            }
            puts(""); continue;
        }
        if (strncmp(a[i], "list:", 5)) { char p[1024]; snprintf(p, sizeof p, "%s", a[i]); if (ps3_vfs_over) ps3_vfs_over->path(p, sizeof p); puts(p); continue; }
        char p[1024]; snprintf(p, sizeof p, "%s", a[i] + 5); if (ps3_vfs_over) ps3_vfs_over->path(p, sizeof p);
        void* l = ps3_vfs_over ? ps3_vfs_over->open(p) : nullptr;
        if (!l) { puts("as it is"); continue; }
        while (const char* e = ps3_vfs_over->next(l)) printf("%s|", e);
        puts(""); ps3_vfs_over->close(l);
    }
}
'''


def number(name):
    h = 0xCBF29CE484222325
    for c in name.upper().encode(): h = (h ^ c) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return h


PACKAGE, XML = b'\xe5\xd2\xc2\x57', b'\xd9\xb6\xe5\x8f'


def archive(files, shift=0, packed=True, types=b'type'):
    """An archive with these files: number -> bytes."""
    at, data, d = 64 + 17 * len(files) + len(types), b'', types
    at += -at % (1 << shift)
    for n, c in files.items():
        z = zlib.compress(c) if packed else c; z += bytes(-len(z) % (1 << shift))
        d += struct.pack('<BBQ', 16 + packed, 0, n) + ((at + len(data)) >> shift).to_bytes(3, 'little') + len(z).to_bytes(2, 'little') + (len(c) & 0xFFFF).to_bytes(2, 'little'); data += z
    h = b'BGFA1.05' + struct.pack('<IIQQ', 0, len(files), 64, len(d)) + bytes([0, 1, 8, 3, 2, 2, shift, 0]) + struct.pack('<II', len(types) // 4, 0) + bytes(16)
    return (h + d).ljust(at, b'\0') + data


def files_in(data):
    """Number -> bytes, as the game would read them."""
    out, shift, first = {}, data[38], struct.unpack_from('<Q', data, 16)[0] + 4 * struct.unpack_from('<I', data, 40)[0]
    for i in range(struct.unpack_from('<I', data, 12)[0]):
        e = data[first + 17 * i:][:17]; at, size = int.from_bytes(e[10:13], 'little') << shift, int.from_bytes(e[13:15], 'little'); c = data[at:at + size]
        out[struct.unpack_from('<Q', e, 2)[0]] = zlib.decompress(c) if e[0] & 1 else c
    return out


def main():
    if os.name != 'nt' or not cxx: return print('mods: skipped, needs Windows and g++')
    with tempfile.TemporaryDirectory() as t:
        t = os.path.realpath(t); exe = os.path.join(t, 'mods.exe')
        with open(os.path.join(t, 'main.cpp'), 'w') as f: f.write(MAIN)
        env = dict(os.environ, PATH=os.path.dirname(cxx) + os.pathsep + os.environ['PATH'])
        subprocess.run([cxx, '-std=c++17', '-O1', '-Wall', '-Werror', '-static', '-I', os.path.join(ROOT, 'game'), '-I', os.path.join(ROOT, 'external', 'ps3recomp', 'include'),
                        os.path.join(t, 'main.cpp'), os.path.join(ROOT, 'game', 'mods.cpp'), '-o', exe], check=True, env=env)
        def put(path, text='x'):
            p = os.path.join(t, *path.split('/')); os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, 'w') as f: f.write(text)
        for p in ('disc/PS3_GAME/USRDIR/qkl_boot.AST', 'disc/PS3_GAME/USRDIR/data/a.sbs', 'hdd/game/BLUS31159/USRDIR/DLC/qkl_patch.ast.edat', 'hdd/game/BLUS31159/PARAM.SFO',
                  'mods/big/mod.json', 'mods/big/disc/PS3_GAME/USRDIR/qkl_boot.ast', 'mods/big/update/USRDIR/DLC/UNIF/meta.edat', 'mods/big/update/USRDIR/DLC/qkl_patch.ast.edat',
                  'mods/big/update/USRDIR/DLC/qkl_patch.ast.edat.dec', 'mods/big/disc/PS3_GAME/USRDIR/new.bin',
                  'mods/small/update/USRDIR/DLC/UNIF/meta.edat', 'mods/small/update/USRDIR/DLC/AAA/x', 'mods/unused/disc/PS3_GAME/USRDIR/data/a.sbs'): put(p)
        disc, hdd, mods = (os.path.join(t, d) for d in ('disc', 'hdd', 'mods'))
        # The start script names its folders like this.
        disc = os.path.join(t, 'mods', '..', 'disc'); update = hdd + '/game/BLUS31159'
        def run(listed, *asked, **more):
            with open(os.path.join(mods, 'mods.txt'), 'w', newline='') as f: f.write(listed)
            e = {k: v for k, v in os.environ.items() if k != 'NCAA_MODS'}
            r = subprocess.run([exe, disc, update, *asked], capture_output=True, text=True, encoding='utf-8', env={**e, 'NCAA_MODS': mods, **more})
            assert r.returncode == 0, r
            return [l.replace(t, '').replace('\\', '/') for l in r.stdout.splitlines()], r.stderr
        boot, dlc = disc + '/PS3_GAME/USRDIR/qkl_boot.ast', update + '/USRDIR/DLC'
        asked = [boot, disc + '/USRDIR/new.bin', disc + '/PS3_GAME/USRDIR/data/a.sbs', dlc + '/UNIF/meta.edat', dlc + '/UNIF', dlc, hdd + '/game/OTHER/USRDIR/DLC', 'list:' + dlc, 'list:' + dlc + '/UNIF', 'list:' + disc + '/PS3_GAME/USRDIR/data']
        same = [a.replace(t, '').replace('\\', '/') for a in asked[:7]] + ['as it is'] * 3
        # No mod: nothing changes.
        for listed, more in (('', {}), ('off big\r\noff small\n', {}), ('on big\n', {'NCAA_MODS': '0'})):
            got, _ = run(listed, *asked, **more); assert got == ['none'] + same, got
        got, err = run('on big\r\non gone\noff unused\non small\non ..\\hdd\n', *asked)
        d, b, s = '/hdd/game/BLUS31159/USRDIR/DLC', '/mods/big/update/USRDIR/DLC', '/mods/small/update/USRDIR/DLC'
        assert got == ['big, small', '/mods/big/disc/PS3_GAME/USRDIR/qkl_boot.ast', '/mods/big/disc/PS3_GAME/USRDIR/new.bin', same[2], s + '/UNIF/meta.edat', s + '/UNIF', d, same[6],
                       f'{d}/.|{d}/..|{s}/AAA|{b}/qkl_patch.ast.edat|{s}/UNIF|', f'{s}/UNIF/.|{s}/UNIF/..|{s}/UNIF/meta.edat|', 'as it is'], got
        assert 'gone is in mods.txt' in err and 'hdd' not in err, err
        # The last one wins.
        got, _ = run('on small\non big\n', *asked); assert got[4] == b + '/UNIF/meta.edat', got

        # Single files, by the number made from their names.
        def write(path, data): put(path); open(os.path.join(t, *path.split('/')), 'wb').write(data)
        A, B, C, D, N = (number(n) for n in ('jersey_a', 'JERSEY_B', 'JERSEY_C', 'deep', 'JERSEY_OTHER'))
        game = {n: b'game %d ' % i * 30 for i, n in enumerate((A, B, C, D, N))}; big = os.urandom(40000)
        usr, upd = 'disc/PS3_GAME/USRDIR', 'hdd/game/BLUS31159/USRDIR/DLC/qkl_patch.ast.edat'
        for shift in (0, 4):
            write(usr + '/qkl_boot.AST', archive(game, shift)); write(usr + '/qkl_misc.AST', archive({N: game[N]})); write(upd + '.dec', archive({D: game[D], A: game[A]}))
            for name, data in (('JERSEY_A.ast', b'low a'), ('JERSEY_B.ast', big), ('JERSEY_C.xpr', b'low c'), ('uniforms/2014/DEEP.ast', b'low d'), ('NEW.ast', b'in no archive'), ('note.txt', b'x'), ('EMPTY.ast', b'')): write('mods/low/assets/' + name, data)
            write(f'mods/high/assets/__ASSET__{A:016x}.ast', b'high a')
            # This one brings whole archives: B is different in them, the others are the game's own.
            write('mods/mid/disc/PS3_GAME/USRDIR/qkl_boot.ast', archive({**game, B: b'mid b'}, shift)); write('mods/mid/update/USRDIR/DLC/qkl_patch.ast.edat', b'NPD'); write('mods/mid/update/USRDIR/DLC/qkl_patch.ast.edat.dec', archive({D: b'mid d', A: game[A]}))
            ask = ['read:' + disc + '/PS3_GAME/USRDIR/qkl_boot.AST', 'read:' + update + '/USRDIR/DLC/qkl_patch.ast.edat.dec', 'read:' + disc + '/PS3_GAME/USRDIR/qkl_misc.AST']
            def seen(listed):
                got, err = run(listed, *ask); return [files_in(bytes.fromhex(g)) for g in got[1:]], err
            low = {A: b'low a', B: big, C: b'low c', D: b'low d', N: game[N]}
            got, err = seen('on low\n'); assert got == [low, {D: b'low d', A: b'low a'}, {N: game[N]}], got
            assert '5 single files, 0 of them' in err and 'qkl_boot.ast: 4 files come from mods' in err and 'misc' not in err, err
            # A later mod replaces them: with a file of its own, or with an archive in which the file is not the game's.
            got, err = seen('on low\non mid\non high\n'); assert got[0] == {A: b'high a', B: b'mid b', C: b'low c', D: game[D], N: game[N]}, got
            assert '5 single files, 3 of them' in err and '1 single files, 0 of them' in err, err
            # An earlier one does not.
            got, err = seen('on high\non mid\non low\n'); assert got[0] == low and '1 single files, 1 of them' in err, (got, err)
        # A uniform in a DLC folder is a file of its own. Its name gives the number.
        dlc = 'update/USRDIR/DLC/PACK_1/'; ours = 'mods/low/assets/Uga_Jersey_2016_big.ast'; write(ours, b'low uga')
        for n in ('UGA_JERSEY_2016_big.ast.edat', 'UGA_HELMET_2016_big.AST'): write('mods/mid/' + dlc + n, b'mid')
        at = ['hdd/game/BLUS31159/USRDIR/DLC/PACK_1/' + n for n in ('UGA_JERSEY_2016_big.ast.edat', 'UGA_HELMET_2016_big.AST')]
        for listed, jersey in (('on mid\non low\n', '/' + ours), ('on low\non mid\n', '/mods/mid/' + dlc + 'UGA_JERSEY_2016_big.ast.edat')):
            got, _ = run(listed, *(os.path.join(t, a) for a in at)); assert got[1:] == [jersey, '/mods/mid/' + dlc + 'UGA_HELMET_2016_big.AST'], got
        os.remove(os.path.join(t, *ours.split('/')))
        # The update archive of a mod that was just installed is not unpacked yet: that is said.
        dec = os.path.join(mods, 'mid', 'update', 'USRDIR', 'DLC', 'qkl_patch.ast.edat.dec')
        write('mods/low/assets/deep.ast', b'low d'); _, err = run('on low\non mid\n'); assert 'not unpacked' not in err, err
        os.rename(dec, dec + '.off'); _, err = run('on low\non mid\n'); os.rename(dec + '.off', dec); assert 'not unpacked yet' in err, err
        # No single files: the archive is read as it is.
        got, _ = run('on mid\n', ask[0]); assert bytes.fromhex(got[1]) == open(os.path.join(mods, 'mid', *usr.split('/'), 'qkl_boot.ast'), 'rb').read()
        # A mod's own copy of the game's cache says nothing: the game does not read one.
        write('mods/mid/update/USRDIR/hdcache/hdcache.ast', archive({D: b'only in the cache', N: b'n'})); put('mods/low/assets/JERSEY_OTHER.ast', 'low n')
        got, err = run('on low\non mid\n', *ask); got = files_in(bytes.fromhex(got[1])); assert got[N] == b'low n' and got[B] == b'mid b' and not os.path.exists(os.path.join(mods, '.cache')), (got, err)
        # New files: the update archive gets one more entry for each that the game has nowhere. Not for one in a DLC folder, and not for contents of no known type.
        write(upd, b'NPD'); write(upd + '.dec', archive({D: game[D], A: game[A]}, 2, types=b'type' + PACKAGE + XML)); put('hdd/game/BLUS31159/USRDIR/DLC/PACK_1/UGA_SOCKS_2016_big.ast.edat')
        xml, package = b'<?xml version="1.0"?><root/>', archive({A: b'inside'}); team, fresh = number('MONTAN_MixAndMatch'), number('MONTAN_JERSEY_big')
        for name, data in (('qkl_patch/MONTAN_MixAndMatch.xml', xml), ('MONTAN_JERSEY_big.ast', package), ('UGA_SOCKS_2016_big.ast', package), ('deep.ast', b'new d')): write('mods/fresh/assets/' + name, data)
        write('mods/fresh/assets/other.ast', b'nobody knows this')
        got, err = run('on fresh\n', ask[1]); assert files_in(bytes.fromhex(got[1])) == {D: b'new d', A: game[A]} and 'new to the game' not in err, (got, err)   # three of the disc's archives are not there
        for a in ('fe2ig', 'interface', 'stream'): write(f'{usr}/qkl_{a}.ast', archive({N: game[N]}))
        got, err = run('on fresh\n', *ask); data = bytes.fromhex(got[2])
        assert files_in(data) == {D: b'new d', A: game[A], team: xml, fresh: package} and files_in(bytes.fromhex(got[1]))[D] == b'new d' and '2 of them are new to the game' in err and '1 files have a name' in err, (got, err)
        count, first = struct.unpack_from('<I', data, 12)[0], struct.unpack_from('<Q', data, 16)[0] + 12
        assert struct.unpack_from('<I', data, 8)[0] == count + 1 == 5 and {data[first + 17 * i + 2:][:8]: data[first + 17 * i + 1] for i in (2, 3)} == {struct.pack('<Q', team): 2, struct.pack('<Q', fresh): 1}
        got, err = run('on fresh\n', ask[2]); assert files_in(bytes.fromhex(got[1])) == {N: game[N]} and 'new to' not in err, err
        # The list of the Mods screen: the order of mods.txt, then folders put there by hand; its names, and what it saves.
        for m in os.listdir(mods):
            if os.path.isfile(os.path.join(mods, m, 'mod.json')): os.remove(os.path.join(mods, m, 'mod.json'))
        for m, text in (('zed', '{"format": 1, "files": [{"name": "no"}], "by": {"name": "no"}, "name" : "Zed \\"Z\\" \\u00e9"}'), ('abc', '{"id": "name", "name": "Abc"}'),
                        ('bad', '{"files": [{"name": "no"}]}'), ('old.old', '{"name": "Old"}'), ('new.part', '{"name": "New"}')): put(f'mods/{m}/mod.json', text)
        listed = lambda text, *asked: (run(text, *asked)[0][1:], open(os.path.join(mods, 'mods.txt'), newline='').read())
        zed = 'zed=Zed "Z" \u00e9=%d1|'
        got, text = listed('on zed\r\noff gone\non bad\n', 'mods'); assert got == [zed % 1 + 'bad=bad=00|abc=Abc=01|changed'], got     # bad was running: it has no name, so the list switches it off
        got, text = listed('on zed\n', 'flip:abc'); assert got == [zed % 1 + 'abc=Abc=11|bad=bad=00|changed'] and text == 'on zed\non abc\noff bad\n', (got, text)
        got, text = listed('on zed\non abc\n', 'flip:zed', 'flip:zed'); assert [g.split('|')[-1] for g in got] == ['changed', 'same'] and text == 'on zed\non abc\noff bad\n', (got, text)
        # Words in the game's program: only EA's own, whole, and only where the new ones fit. The later mod wins.
        put('mods/zed/mod.json', '{"texts": [{"at": "0x10", "from": "BCS Bowl", "to": "NY6 Bowl"}, {"at":"0x20","from":"Media","to":"AP"}, {"at": "0x30", "from": "BCS", "to": "CFP"}, '
                                 '{"at": "0x3000", "from": "a", "to": "b"}, {"at": "0x31", "from": "CS Rankings", "to": "x"}], "name": "Zed"}')
        put('mods/abc/mod.json', '{"name": "Abc", "texts": [{"at": "0x10", "from": "BCS Bowl", "to": "Bowl"}, {"at": "0x20", "from": "Media", "to": "Papers"}, {"at": "0x30", "from": "BCS Rankings", "to": "CFP Rankings"}]}')
        for text, want in (('off zed\n', 'BCS Bowl|Media|BCS Rankings'), ('on zed\n', 'NY6 Bowl|AP|BCS Rankings'), ('on zed\non abc\n', 'Bowl|AP|CFP Rankings'), ('on abc\non zed\n', 'NY6 Bowl|AP|CFP Rankings')):
            got, err = run(text, 'words', 'mods'); assert got[1] == want and ('zed' not in text[3:] or 'off' in text or 'zed=Zed=' in got[2]), (text, got, err)
    print('mods: ok')


if __name__ == '__main__':
    main()
