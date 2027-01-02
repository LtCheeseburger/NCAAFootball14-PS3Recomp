"""The mod loader (game/mods.cpp) on made-up folders: which file is opened, and how a folder is listed."""
import json, os, random, shutil, struct, subprocess, sys, tempfile, zlib
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE)
MSYS = r'C:\msys64\ucrt64\bin'
cxx = os.environ.get('CXX') or (os.path.join(MSYS, 'g++.exe') if os.path.exists(os.path.join(MSYS, 'g++.exe')) else shutil.which('g++'))
MAIN = r'''
#include "mods.cpp"
#include <sys/stat.h>
const ps3_vfs_layer* ps3_vfs_over = nullptr;      /* "C" from the header */
/* The toolkit's: a file that begins with NPD is encrypted, and unpacked to <name>.dec. Here somebody else did that. */
extern "C" const char* edat_resolve(const char* p, char* b, size_t cap)
{
    char head[4] = { 0 }; struct stat st;
    if (FILE* f = fopen(p, "rb")) { fread(head, 1, 3, f); fclose(f); }
    snprintf(b, cap, "%s.dec", p);
    return !strcmp(head, "NPD") && !stat(b, &st) ? b : p;
}
extern "C" void edat_add_klicensee(const uint8_t k[16]) { fprintf(stderr, "key %02x%02x\n", k[0], k[15]); }
static const ncaa_menu_part menus_part = { [](std::vector<uint8_t>&, std::vector<uint8_t>&) { return true; }, [](const uint8_t*, size_t, std::vector<uint8_t>&, size_t) { return true; }, (const uint8_t*)getenv("TEST_PICTURE"), getenv("TEST_PICTURE") ? strlen(getenv("TEST_PICTURE")) : 0, 70000, 2000 };
int main(int n, char** a)            /* disc update, then "path", "list:folder", "read:file", "mods" or "flip:mod": what the Mods screen does; "arrived", "closed", "frozen" */
{
    if (getenv("TEST_MENUS")) ncaa_menus = &menus_part;
    ncaa_mods_start(a[1], a[2], getenv("TEST_PROGRAM"));
    if (getenv("TEST_PICTURE")) printf("%s ", ncaa_menus_picture ? "picture" : "none");
    printf("%s\n", ncaa_mods_names());
    for (int i = 3; i < n; i++) {
        if (!strcmp(a[i], "words")) {          /* the program's texts, each at 16 bytes */
            char b[64] = { 0 }; strcpy(b + 16, "BCS Bowl"); strcpy(b + 32, "Media"); strcpy(b + 48, "BCS Rankings");
            ncaa_mods_words((unsigned char*)b, sizeof b); printf("%s|%s|%s\n", b + 16, b + 32, b + 48); continue;
        }
        if (!strcmp(a[i], "arrived")) { ncaa_mods_arrived(); continue; }
        if (!strcmp(a[i], "closed") || !strcmp(a[i], "frozen")) { ncaa_mods_closed(a[i][0] == 'f'); continue; }
        if (!strcmp(a[i], "recent")) { puts(ncaa_mods_recent()); continue; }
        if (!strcmp(a[i], "problems")) { for (auto& m : ncaa_mods_list()) if (!m.problem.empty()) { for (char& c : m.problem) if (c == '\n') c = ' '; printf("%s: %s|", m.id.c_str(), m.problem.c_str()); } puts(""); continue; }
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
                        os.path.join(t, 'main.cpp'), '-o', exe], check=True, env=env)
        def put(path, text='x'):
            p = os.path.join(t, *path.split('/')); os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, 'w') as f: f.write(text)
        for p in ('disc/PS3_GAME/USRDIR/qkl_boot.AST', 'disc/PS3_GAME/USRDIR/data/a.sbs', 'hdd/game/BLUS31159/USRDIR/DLC/qkl_patch.ast.edat', 'hdd/game/BLUS31159/PARAM.SFO',
                  'mods/big/mod.json', 'mods/big/disc/PS3_GAME/USRDIR/qkl_boot.ast', 'mods/big/update/USRDIR/DLC/UNIF/meta.edat', 'mods/big/update/USRDIR/DLC/qkl_patch.ast.edat',
                  'mods/big/update/USRDIR/DLC/qkl_patch.ast.edat.dec', 'mods/big/disc/PS3_GAME/USRDIR/new.bin',
                  'mods/small/update/USRDIR/DLC/UNIF/meta.edat', 'mods/small/update/USRDIR/DLC/AAA/x', 'mods/unused/disc/PS3_GAME/USRDIR/data/a.sbs'): put(p)
        open(os.path.join(t, *'mods/big/disc/PS3_GAME/USRDIR/qkl_boot.ast'.split('/')), 'wb').write(archive({1: b'one'}))
        disc, hdd, mods = (os.path.join(t, d) for d in ('disc', 'hdd', 'mods'))
        # The start script names its folders like this.
        disc = os.path.join(t, 'mods', '..', 'disc'); update = hdd + '/game/BLUS31159'
        def run(listed, *asked, **more):
            with open(os.path.join(mods, 'mods.txt'), 'w', newline='', encoding='utf-8') as f: f.write(listed)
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
            assert 'not used' not in err and '1 file left out, it is empty: EMPTY.ast' in err and 'qkl_boot.ast: 4 files come from mods' in err and 'misc' not in err, err
            # A later mod replaces them: with a file of its own, or with an archive in which the file is not the game's.
            got, err = seen('on low\non mid\non high\n'); assert got[0] == {A: b'high a', B: b'mid b', C: b'low c', D: game[D], N: game[N]}, got
            assert 'low: 1 file not used, because high is higher in the list and has them too: JERSEY_A.ast' in err and 'low: 2 files not used, because mid is' in err and 'high: 1 file in use' not in err, err
            # An earlier one does not.
            got, err = seen('on high\non mid\non low\n'); assert got[0] == low and 'high: 1 file not used, because low is' in err, (got, err)
        # A uniform in a DLC folder is a file of its own. Its name gives the number.
        dlc = 'update/USRDIR/DLC/PACK_1/'; ours = 'mods/low/assets/Uga_Jersey_2016_big.ast'; write(ours, archive({1: b'low uga'}))
        for n in ('UGA_JERSEY_2016_big.ast.edat', 'UGA_HELMET_2016_big.AST'): write('mods/mid/' + dlc + n, b'mid')
        at = ['hdd/game/BLUS31159/USRDIR/DLC/PACK_1/' + n for n in ('UGA_JERSEY_2016_big.ast.edat', 'UGA_HELMET_2016_big.AST')]
        for listed, jersey in (('on mid\non low\n', '/' + ours), ('on low\non mid\n', '/mods/mid/' + dlc + 'UGA_JERSEY_2016_big.ast.edat')):
            got, _ = run(listed, *(os.path.join(t, a) for a in at)); assert got[1:] == [jersey, '/mods/mid/' + dlc + 'UGA_HELMET_2016_big.AST'], got
        os.remove(os.path.join(t, *ours.split('/')))
        # The update archive of a mod that cannot be unpacked: that is said.
        dec = os.path.join(mods, 'mid', 'update', 'USRDIR', 'DLC', 'qkl_patch.ast.edat.dec')
        write('mods/low/assets/deep.ast', b'low d'); _, err = run('on low\non mid\n'); assert 'unpacked' not in err, err
        os.rename(dec, dec + '.off'); _, err = run('on low\non mid\n'); os.rename(dec + '.off', dec); assert 'cannot be unpacked' in err, err
        # No single files: the archive is read as it is.
        got, _ = run('on mid\n', ask[0]); assert bytes.fromhex(got[1]) == open(os.path.join(mods, 'mid', *usr.split('/'), 'qkl_boot.ast'), 'rb').read()
        # A mod's own copy of the game's cache says nothing: the game does not read one.
        write('mods/mid/update/USRDIR/hdcache/hdcache.ast', archive({D: b'only in the cache', N: b'n'})); put('mods/low/assets/JERSEY_OTHER.ast', 'low n')
        got, err = run('on low\non mid\n', *ask); got = files_in(bytes.fromhex(got[1])); assert got[N] == b'low n' and got[B] == b'mid b' and os.listdir(os.path.join(mods, '.cache')) == ['report.txt'], (got, err)
        # New files: the update archive gets one more entry for each that the game has nowhere. Not for one in a DLC folder, and not for contents of no known type.
        write(upd, b'NPD'); write(upd + '.dec', archive({D: game[D], A: game[A]}, 2, types=b'type' + PACKAGE + XML)); put('hdd/game/BLUS31159/USRDIR/DLC/PACK_1/UGA_SOCKS_2016_big.ast.edat')
        xml, package = b'<?xml version="1.0"?><root/>', archive({A: b'inside'}); team, fresh = number('MONTAN_MixAndMatch'), number('MONTAN_JERSEY_big')
        for name, data in (('qkl_patch/MONTAN_MixAndMatch.xml', xml), ('MONTAN_JERSEY_big.ast', package), ('UGA_SOCKS_2016_big.ast', package), ('deep.ast', b'new d')): write('mods/fresh/assets/' + name, data)
        write('mods/fresh/assets/other.ast', b'nobody knows this')
        got, err = run('on fresh\n', ask[1]); assert files_in(bytes.fromhex(got[1])) == {D: b'new d', A: game[A]} and 'new to the game' not in err, (got, err)   # three of the disc's archives are not there
        for a in ('fe2ig', 'interface', 'stream'): write(f'{usr}/qkl_{a}.ast', archive({N: game[N]}))
        got, err = run('on fresh\n', *ask); data = bytes.fromhex(got[2])
        assert files_in(data) == {D: b'new d', A: game[A], team: xml, fresh: package} and files_in(bytes.fromhex(got[1]))[D] == b'new d' and '2 of them are new to the game' in err and '1 file left out, the game has no file of this name: other.ast' in err, (got, err)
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
        # College Football Revamped over the game files has its words beside the disc folder: below every mod, and without the mods too.
        put('built-in/mod.json', '{"name": "CFBR", "texts": [{"at": "0x10", "from": "BCS Bowl", "to": "CFP Bowl"}, {"at": "0x30", "from": "BCS Rankings", "to": "CFP Rankings"}]}')
        for text, more, want in (('off zed\n', {}, 'CFP Bowl|Media|CFP Rankings'), ('on zed\n', {}, 'NY6 Bowl|AP|CFP Rankings'), ('on zed\n', {'NCAA_MODS': '0'}, 'CFP Bowl|Media|CFP Rankings')):
            got, err = run(text, 'words', **more); assert got[1] == want, (text, got, err)
        os.remove(os.path.join(t, 'built-in', 'mod.json'))
        reliable(t, run, write, put)
    print('mods: ok')


def uniforms(presets, parts, head='<?xml version="1.0" ?>'):
    """A list of uniform parts. parts: type, name, file, the presets that wear it."""
    return (head + '<root>\n  <partType name="jersey"/>\n' + ''.join(f'  <officialType name="{p}"/>\n' for p in presets) + ''.join(
        f'  <part name="{n}" type="{k}">\n    <bigfile name="{f}"/>\n    <scene name="S_{f}"/>\n' + ''.join(f'    <official name="{o}"/>\n' for o in on) + '  </part>\n' for k, n, f, on in parts) + '</root>\n').encode()


def worn(text):
    """Preset -> the files of its parts, from a list. It has to be good XML."""
    r = ET.fromstring(text); out = {e.get('name'): set() for e in r.iter('officialType')}
    for part in r.iter('part'):
        for o in part.iter('official'): out[o.get('name')].add(part.find('bigfile').get('name'))
    return out


def reliable(t, run, write, put):
    """What the loader does about mods that clash, are damaged, or keep the game from starting."""
    shutil.rmtree(os.path.join(t, 'mods')); shutil.rmtree(os.path.join(t, 'hdd')); shutil.rmtree(os.path.join(t, 'disc'))
    usr, dlc = 'disc/PS3_GAME/USRDIR', 'hdd/game/BLUS31159/USRDIR/DLC'
    kinds = PACKAGE + XML + b'\xb4\x0a\xb5\x64'
    def game_archive(files, **more):
        """Like archive(), and each file has the type that it looks like."""
        b = bytearray(archive(files, types=kinds, **more)); first = struct.unpack_from('<Q', b, 16)[0] + len(kinds)
        for i, c in enumerate(files.values()): b[first + 17 * i + 1] = 0 if c[:4] == b'BGFA' else 2 if c[:2] == b'DB' else 1
        return bytes(b)
    package = lambda what, *models: archive({1: what, **{number(x): b'model' for x in models}}, types=b'\x65\xf5\xba\x78')
    uniform = lambda file, what=b'': package(what or file.encode(), 'S_' + file)
    parts = [('jersey', 'Red', 'UGA_J1_big', ['Home']), ('jersey', 'White', 'UGA_J2_big', ['Away']), ('helmet', 'Red', 'UGA_H1_big', ['Home', 'Away']), ('helmet', 'Old', 'NEVER_THERE_big', [])]
    own = uniforms(['Home', 'Away'], parts)
    files = {number('UGA_MixAndMatch'): own, **{number(n): uniform(n) for n in ('UGA_J1_big', 'UGA_J2_big', 'UGA_H1_big')}, number('BALL'): package(b'ball'), number('TEXT'): b'<?xml version="1.0"?><a/>', number('TEAMS'): b'DB\0\x08 tables'}
    write(usr + '/qkl_fe2ig.ast', game_archive(files))
    for a in ('boot', 'interface', 'misc', 'stream'): write(f'{usr}/qkl_{a}.ast', game_archive({5: package(b'five')}))
    write(dlc + '/qkl_patch.ast.edat', b'NPD'); write(dlc + '/qkl_patch.ast.edat.dec', game_archive({6: package(b'six')}))
    fe, patch = 'read:' + os.path.join(t, *usr.split('/'), 'qkl_fe2ig.ast'), 'read:' + os.path.join(t, *dlc.split('/'), 'qkl_patch.ast.edat.dec')
    def start(listed, *more, **env):
        got, err = run(listed, fe, patch, *more, **env); return files_in(bytes.fromhex(got[1])), files_in(bytes.fromhex(got[2])), got[3:], err
    def mod(name, **files):
        put(f'mods/{name}/mod.json', json.dumps({'name': name.capitalize()}))
        for f, data in files.items(): write(f'mods/{name}/assets/{f}.{"xml" if data[:1] == b"<" else "ast"}', data)
    U = number('UGA_MixAndMatch')

    # Two mods that each add a preset to the same team: both are there, whatever their order, and the game's own stay.
    mod('one', UGA_MixAndMatch=uniforms(['Home', 'Away', 'One'], [parts[0], parts[1], ('helmet', 'Red', 'UGA_H1_big', ['Home', 'Away', 'One']), parts[3], ('jersey', 'One', 'UGA_ONE_big', ['One'])]), UGA_ONE_big=uniform('UGA_ONE_big', b'1'))
    mod('two', UGA_MixAndMatch=uniforms(['Two', 'Home', 'Away'], [*parts, ('jersey', 'Two', 'UGA_TWO_big', ['Two']), ('helmet', 'Two', 'UGA_TWOH_big', ['Two', 'Away'])]), UGA_TWO_big=uniform('UGA_TWO_big', b'2'), UGA_TWOH_big=uniform('UGA_TWOH_big', b'2h'))
    both = {'Home': {'UGA_J1_big', 'UGA_H1_big'}, 'Away': {'UGA_J2_big', 'UGA_H1_big', 'UGA_TWOH_big'}, 'One': {'UGA_ONE_big', 'UGA_H1_big'}, 'Two': {'UGA_TWO_big', 'UGA_TWOH_big'}}
    for order in ('on one\non two\n', 'on two\non one\n'):
        got, new, _, err = start(order); assert worn(got[U]) == both and b'NEVER_THERE' in got[U], (got[U], err)
        assert set(new) - {6} == {number(n) for n in ('UGA_ONE_big', 'UGA_TWO_big', 'UGA_TWOH_big')} and 'put together with the list of Two' in err, err
    # One alone: its list goes to the game as it is. And the old way.
    got, _, _, err = start('on one\n'); assert got[U] == open(os.path.join(t, 'mods', 'one', 'assets', 'UGA_MixAndMatch.xml'), 'rb').read(), err
    got, _, _, err = start('on one\non two\n', NCAA_MOD_MERGE='0'); assert 'One' not in worn(got[U]) and 'one: 1 file not used' in err, err
    # An extra list goes into the team's own one. What it says about a preset that is there replaces only parts of the same type.
    mod('extra', UGA_Pack_Mine_MixAndMatch=uniforms(['Mine', 'Home'], [('jersey', 'Mine', 'UGA_MINE_big', ['Mine']), ('helmet', 'Mine', 'UGA_MINEH_big', ['Mine', 'Home'])]), UGA_MINE_big=uniform('UGA_MINE_big', b'm'), UGA_MINEH_big=uniform('UGA_MINEH_big', b'mh'))
    want = {'Home': {'UGA_J1_big', 'UGA_MINEH_big'}, 'Away': {'UGA_J2_big', 'UGA_H1_big'}, 'Mine': {'UGA_MINE_big', 'UGA_MINEH_big'}}
    got, new, _, err = start('on extra\n'); assert worn(got[U]) == want and number('UGA_Pack_Mine_MixAndMatch') not in new, (worn(got[U]), err)
    got, _, _, err = start('on one\non extra\n'); assert worn(got[U]) == {**want, 'One': both['One']}, (worn(got[U]), err)
    # A mod with whole archives changed the list as well. A mod made for the game, and one made for that mod, both fit, above or below it.
    theirs = uniforms(['Home', 'Away', 'Big'], [*parts[:3], ('jersey', 'Big', 'UGA_BIG_big', ['Big'])])
    write('mods/whole/' + usr + '/qkl_fe2ig.ast', game_archive({**files, U: theirs, number('UGA_BIG_big'): uniform('UGA_BIG_big')})); put('mods/whole/mod.json', '{"name": "Whole"}')
    mod('ontop', UGA_MixAndMatch=uniforms(['Home', 'Away', 'Big', 'Top'], [*parts[:3], ('jersey', 'Big', 'UGA_BIG_big', ['Big', 'Top'])]))
    for order in ('on whole\non one\non ontop\n', 'on one\non ontop\non whole\n'):
        got, _, _, err = start(order); assert worn(got[U]) == {'Home': both['Home'], 'Away': want['Away'], 'One': both['One'], 'Big': {'UGA_BIG_big'}, 'Top': {'UGA_BIG_big'}}, (worn(got[U]), err)
    # Without that mod the part is nowhere: it is left out, its preset too, and that is said. EA's own part without a file stays.
    got, _, more, err = start('on ontop\n', 'problems'); assert worn(got[U]) == {'Home': both['Home'], 'Away': want['Away']} and 'names files that are nowhere' in more[0] and 'UGA_BIG_big' in more[0], (got[U], more)
    # A mod takes a preset out. A tag without an end, which the game does not mind, does not get lost either. A list for no team.
    mod('less', UGA_MixAndMatch=uniforms(['Home'], [parts[0], ('helmet', 'Red', 'UGA_H1_big', ['Home'])]).replace(b'  </part>\n</root>', b'</root>'), NOTEAM_Pack3_MixAndMatch=uniforms(['X'], [('jersey', 'x', 'UGA_J1_big', ['X'])]))
    got, _, more, err = start('on less\n', 'problems'); assert worn(got[U]) == {'Home': both['Home']} and 'the game has no team NOTEAM' in more[0], (got[U], err)
    got, _, _, err = start('on one\non less\n'); assert worn(got[U]) == {'Home': both['Home'], 'One': both['One']}, (worn(got[U]), err)

    # Files that the game would choke on: left out, each with its reason. Its own are used in their place.
    ball = package(b'new ball')
    mod('bad', BALL=ball[:-3], TEXT=ball, TEAMS=b'nothing', UGA_J1_big=b'DDS picture', UGA_J2_big=b'', NOBODY=b'unknown', UGA_H1_big=uniform('UGA_H1_big', b'good'))
    write('mods/bad/assets/readme.txt', b'hello'); write('mods/bad/assets/.DS_Store', b'x'); write('mods/bad/assets/sub/uga_h1_BIG.ast', package(b'twice'))
    got, new, more, err = start('on bad\n', 'problems'); assert {n for n in files if got[n] != files[n]} == {number('UGA_H1_big')} and set(new) == {6}, err
    for words in ('it is cut off or damaged: BALL.ast', 'it is not a text, as the game\'s file of this name: TEXT.ast', 'it is not a file of tables, as the game\'s file of this name: TEAMS.ast', 'it is not a package, as the game\'s file of this name: UGA_J1_big.ast',
                  'it is empty: UGA_J2_big.ast', 'the game has no file of this name: NOBODY.ast', 'the same file twice'): assert words in more[0], (words, more)
    assert 'readme' not in more[0] and 'DS_Store' not in more[0], more
    report = open(os.path.join(t, 'mods', '.cache', 'report.txt'), encoding='utf-8').read(); assert 'bad\tok\t1 file in use' in report and 'bad\tbad\t1 file left out, it is empty' in report, report
    # The 3D model that a list names is not in the file: the game would wait for it for ever. A jersey with another team's model in it is one
    # of those, in the place of the game's own too. With a list that names that model it is fine.
    other = package(b'other', 'S_OTHER')
    mod('model', UGA_J1_big=other, UGA_MixAndMatch=uniforms(['Home', 'Away', 'New', 'Good'], [*parts, ('jersey', 'New', 'UGA_NEW_big', ['New']), ('jersey', 'Good', 'UGA_GOOD_big', ['Good'])]), UGA_NEW_big=other, UGA_GOOD_big=uniform('UGA_GOOD_big'))
    got, _, more, err = start('on model\n', 'problems'); assert got[number('UGA_J1_big')] == files[number('UGA_J1_big')] and worn(got[U]) == {'Home': both['Home'], 'Away': want['Away'], 'Good': {'UGA_GOOD_big'}}, (worn(got[U]), err)
    assert 'it does not have the 3D model of the game\'s file of this name: UGA_J1_big.ast' in more[0] and 'names 3D models (scene) that are not in their files, so those parts are left out: UGA_NEW_big' in more[0], more
    got, _, more, err = start('on model\n', 'problems', NCAA_MOD_CHECK='0'); assert got[number('UGA_J1_big')] == other and 'New' in worn(got[U]) and more == [''], (more, err)
    named = open(os.path.join(t, 'mods', 'model', 'assets', 'UGA_MixAndMatch.xml'), 'rb').read().replace(b'S_UGA_J1_big', b'S_OTHER').replace(b'S_UGA_NEW_big', b's_other'); write('mods/model/assets/UGA_MixAndMatch.xml', named)
    got, _, more, err = start('on model\n', 'problems'); assert got[number('UGA_J1_big')] == other and got[U] == named and more == [''], (more, err)
    write('mods/model/assets/UGA_MixAndMatch.xml', named.replace(b'S_UGA_J2_big', b'S_NOWHERE')); got, _, more, err = start('on model\n', 'problems'); assert b'S_UGA_J2_big' in got[U] and 'UGA_J2_big' in more[0], (more, err)
    shutil.rmtree(os.path.join(t, 'mods', 'model'))
    # The team's first preset stays the first, whatever a mod puts in front of it.
    got, _, _, err = start('on two\non extra\n'); assert [e.get('name') for e in ET.fromstring(got[U]).iter('officialType')] == ['Home', 'Away', 'Two', 'Mine'], got[U]
    # A mod with a damaged archive is not used at all.
    whole = os.path.join(t, 'mods', 'whole', *usr.split('/'), 'qkl_fe2ig.ast'); data = open(whole, 'rb').read(); open(whole, 'wb').write(data[:-10])
    got, _, more, err = start('on whole\non one\n', 'problems', 'mods'); assert worn(got[U])['One'] and 'Big' not in worn(got[U]) and 'Not used, because of its file qkl_fe2ig.ast: it is cut off' in more[0] and more[1].endswith('|same'), (more, err)
    open(whole, 'wb').write(data)
    # An encrypted single file, and one that nobody can read. The key comes out of the game's program.
    shutil.rmtree(os.path.join(t, 'mods', 'bad')); mod('locked'); write('mods/locked/assets/BALL.ast.edat', b'NPD'); write('mods/locked/assets/BALL.ast.edat.dec', ball); write('mods/locked/assets/TEXT.xml.edat', b'NPD')
    head = bytearray(64 + 56 + 0x300); head[:6] = b'\x7fELF\2\2'; struct.pack_into('>Q', head, 32, 64); struct.pack_into('>H', head, 56, 1); struct.pack_into('>IIQQQQ', head, 64, 1, 0, 120, 0x1C80000, 0, 0x300); head[120 + 0x259] = 0xAB; head[120 + 0x268] = 0xCD
    write('game.elf', bytes(head))
    got, _, more, err = start('on locked\n', 'problems', TEST_PROGRAM=os.path.join(t, 'game.elf')); assert got[number('BALL')] == ball and 'key abcd' in err and 'not with this game\'s key: TEXT.xml.edat' in more[0], (more, err)
    # What a mod is made for, as the launcher and the Mods screen say it.
    mod('child'); put('mods/child/mod.json', '{"needs": ["cfbr", "one"], "name": "Child"}'); write('mods/child/assets/BALL.ast', ball)
    _, _, more, _ = start('on child\n', 'problems'); assert 'It is made for College Football Revamped' in more[0] and 'It is made for one' in more[0], more
    put('run/edition.txt', 'kind=cfbr\r\n'); _, _, more, _ = start('on one\non child\n', 'problems', NCAA_OPTIONS=os.path.join(t, 'run')); assert more == [''], more
    # mods.txt from an editor: a mark at the beginning, spaces, a name twice.
    got, err = run('\ufeffon one  \r\n\r\non two\r\non one\r\n', 'mods'); assert got[0] == 'one, two', got
    # More bytes for places and sizes than the archive's numbers have: 16 files of 70 KB behind an archive whose places and sizes have two bytes.
    small = bytearray(game_archive({number(f'F{i}'): package(b'%d' % i) for i in range(16)}))
    first = struct.unpack_from('<Q', small, 16)[0] + len(kinds); n = 16
    entries = [bytes(small[first + 17 * i:][:17]) for i in range(n)]; table = b''.join(e[:12] + e[13:15] + e[15:] for e in entries)      # the third byte of a place goes
    assert all(e[12] == 0 for e in entries); small[first:first + 17 * n] = table + bytes(n); small[35] = 2; struct.pack_into('<Q', small, 24, len(kinds) + 16 * n)
    write(usr + '/qkl_misc.ast', bytes(small)); large = {f'F{i}': package(b'x') + os.urandom(70000) for i in range(16)}; mod('large', **large)
    got, err = run('on large\n', 'read:' + os.path.join(t, *usr.split('/'), 'qkl_misc.ast'), 'recent'); data = bytes.fromhex(got[1]); off, stored = data[35], data[36]; width = 9 + 1 + off + stored + data[37]
    first = struct.unpack_from('<Q', data, 16)[0] + 4 * struct.unpack_from('<I', data, 40)[0]; assert off == 5 and stored == 4 and struct.unpack_from('<I', data, 12)[0] == n, (off, stored)
    for i in range(n):
        e = data[first + width * i:][:width]; at, size = int.from_bytes(e[10:10 + off], 'little'), int.from_bytes(e[10 + off:10 + off + stored], 'little')
        assert data[at:at + size] in large.values(), i
    assert got[2].startswith('large/F') and got[2].count(', ') == 7, got

    # The game does not get to its main menu: twice, and the mod that is new is off. The one that worked before stays on.
    boot = {0xF0C44154BECCA876: archive({1: b'texts', 2: b'movie'}, packed=False)}; write(usr + '/qkl_boot.ast', archive(boot, packed=False, types=kinds)); write(usr + '/qkl_misc.ast', game_archive({5: package(b'five')}))
    text = lambda: open(os.path.join(t, 'mods', 'mods.txt'), newline='').read()
    def begin(listed, *what, **env): return run(listed if listed is not None else text(), *what, TEST_MENUS='1', **env)
    got, err = begin('on one\n', 'arrived'); assert 'our entries' in err and got[0] == 'one', err
    for _ in range(2): got, err = begin('on one\non two\n'); assert got[0] == 'one, two', err
    got, err = begin(None, 'problems', 'mods'); assert got[0] == 'one' and 'two: Switched off, because the game did not get to its main menu with it' in got[1] and text().startswith('on one\noff two\n') and got[2].endswith('|same'), (got, err, text())
    # Switched on again it gets two more tries. Closing the window soon is no failure, a picture that stands still is one.
    for _ in range(3): got, _ = begin('on one\non two\n', 'closed'); assert got[0] == 'one, two'
    for _ in range(2): got, _ = begin('on one\non two\n', 'frozen'); assert got[0] == 'one, two'
    got, _ = begin(None, 'arrived'); assert got[0] == 'one', got
    # The one that used to work does it: everything goes off. And a start that works forgets the failures.
    for _ in range(2): begin('on one\n')
    got, err = begin(None); assert got[0] == 'none' and 'off one' in text(), (got, err)
    for _ in range(2): begin('on one\n'); got, _ = begin('on one\n', 'arrived'); assert got[0] == 'one'
    for _ in range(4): got, _ = begin('on one\non two\n', NCAA_SAFE_START='0'); assert got[0] == 'one, two'

    # The picture of the Mods tile: one more in the game's own set, and in that of a mod. What was there stays. One with our number in a mod stays too.
    high, lib = 0xADB9212F << 32, 0x7C5020A4516D2CA3
    def pictures(files, shift=0): return archive({high | k: v for k, v in files.items()}, shift)
    def last(read):
        d = bytes.fromhex(read); first = struct.unpack_from('<Q', d, 16)[0] + 4 * struct.unpack_from('<I', d, 40)[0]; n = struct.unpack_from('<I', d, 12)[0]; w = 10 + sum(d[35:38]); found = {}
        for i in range(n):
            e = d[first + w * i:][:w]; at, size, saved = (int.from_bytes(e[10 + 4 * k:14 + 4 * k], 'little') for k in range(3)); at <<= d[38]; found[struct.unpack_from('<Q', e, 2)[0]] = (e[0] & 1, d[at:at + size], saved)
        assert struct.unpack_from('<I', d, 8)[0] == n + 1 and list(found) == sorted(found), d[:64]
        return found
    kept = open(os.path.join(t, *usr.split('/'), 'qkl_interface.ast'), 'rb').read() if os.path.exists(os.path.join(t, *usr.split('/'), 'qkl_interface.ast')) else None
    for shift in (0, 4):
        write(usr + '/qkl_interface.ast', archive({lib: pictures({6: b'gears' * 50, 604: b'arrow' * 50}, shift)}, packed=False, types=kinds))
        got, err = begin('', 'arrived', TEST_PICTURE='our picture'); assert got[0].startswith('picture'), (got, err)
        mine = [f for f in os.listdir(os.path.join(t, 'mods', '.cache')) if f.startswith('pictures-')]; assert len(mine) == 1, mine
        seen = last(open(os.path.join(t, 'mods', '.cache', mine[0]), 'rb').read().hex())
        assert list(seen) == [high | k for k in (6, 604, 2000)] and zlib.decompress(seen[high | 6][1]) == b'gears' * 50 and zlib.decompress(seen[high | 604][1]) == b'arrow' * 50, seen
        assert seen[high | 2000] == (1, b'our picture', 70000 - 11), seen
    write(usr + '/qkl_interface.ast', archive({lib: pictures({6: b'gears', 2000: b'a mod has one'})}, packed=False, types=kinds))
    got, err = begin('', 'arrived', TEST_PICTURE='our picture'); assert got[0].startswith('picture'), (got, err)
    # The update archive comes first in the game. Revamped has its own pictures there: ours goes into those, and EA's do not hide them. A set that cannot be
    # read stays as it is. (Until January 2, 2027 the tiles had EA's pictures with Revamped.)
    write(usr + '/qkl_interface.ast', archive({lib: pictures({6: b'gears', 604: b'arrow'})}, packed=False, types=kinds))
    had = {n: open(os.path.join(t, *dlc.split('/'), n), 'rb').read() for n in ('qkl_patch.ast.edat', 'qkl_patch.ast.edat.dec')}
    ask = 'read:' + os.path.join(t, *dlc.split('/'), 'qkl_patch.ast.edat.dec')
    for theirs, good in ((pictures({6: b'theirs', 700: b'new'}), True), (b'BGFA1.05 cut off', False)):
        write(dlc + '/qkl_patch.ast.edat.dec', archive({lib: theirs, 9: b'nine'}, packed=False, types=kinds))
        got, err = begin('', ask, 'arrived', TEST_PICTURE='our picture'); assert got[0].startswith('picture'), (got, err)
        d = bytes.fromhex(got[1])
        if not good: assert d.count(theirs) == 1 and b'our picture' not in d and 'menu pictures' in err, (d, err); continue
        mine = max((os.path.join(t, 'mods', '.cache', f) for f in os.listdir(os.path.join(t, 'mods', '.cache')) if f.startswith('pictures-')), key=os.path.getmtime)
        mine = open(mine, 'rb').read(); seen = last(mine.hex())
        assert {k & 0xFFFFFFFF: v[1] if k == high | 2000 else zlib.decompress(v[1]) for k, v in seen.items()} == {6: b'theirs', 700: b'new', 2000: b'our picture'}, seen
        assert mine in d and 'qkl_patch.ast.edat.dec: 1 files come from mods' in err, err
    for n, v in had.items(): write(dlc + '/' + n, v)
    for bad in (b'', b'BGFA1.05', archive({1: b'x'}, types=kinds)):
        write(usr + '/qkl_interface.ast', bad); got, err = begin('', 'arrived', TEST_PICTURE='our picture'); assert got[0].startswith('none') and 'menu pictures' in err, (got, err)
    if kept is None: os.remove(os.path.join(t, *usr.split('/'), 'qkl_interface.ast'))
    else: write(usr + '/qkl_interface.ast', kept)

    # Nonsense in the head and the list of an archive: no crash, whatever the numbers say.
    good = open(os.path.join(t, *usr.split('/'), 'qkl_fe2ig.ast'), 'rb').read(); rnd = random.Random(14)
    def broken(data):
        b = bytearray(data)
        for _ in range(rnd.choice((1, 2, 8))): b[rnd.randrange(8, 48 if rnd.random() < .7 else len(b))] = rnd.choice((0, 1, 2, 8, 127, 255, rnd.randrange(256)))
        return bytes(b[:rnd.randrange(len(b))] if rnd.random() < .2 else b)
    for i in range(60):
        write('mods/whole/' + usr + '/qkl_fe2ig.ast', broken(good)); write('mods/one/assets/UGA_ONE_big.ast', broken(package(b'1' * 500))); lst = bytearray(theirs)
        for _ in range(rnd.randrange(6)): lst[rnd.randrange(len(lst))] = rnd.choice(b'<>"/ =\0x')
        write('mods/ontop/assets/UGA_MixAndMatch.xml', bytes(lst[:rnd.randrange(len(lst))] if rnd.random() < .3 else lst))
        run('on whole\non one\non ontop\n', 'mods')


if __name__ == '__main__':
    main()
