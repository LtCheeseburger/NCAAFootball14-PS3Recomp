"""Make a mod package (.cfbrmod) from a folder or from a PS3 package (.pkg).

  python -I tools/make_mod.py <folder or .pkg> --id cfbr --name "My mod" --version 1.0 [--author NAME] [--out FILE] [--game FOLDER ...] [--needs ID ...]

A folder holds any of these, with only the files the mod changes:
  assets/...                    single files out of the game's archives, such as one jersey, by their names
  disc/PS3_GAME/USRDIR/...      files of the disc
  update/USRDIR/DLC/...         files of the installed v1.02 update
  saves/BLUS31159-.../...       saves, such as rosters

Programs (EBOOT.BIN, .self, .sprx, .elf) are left out and named: setup makes
the PC program from the player's own EBOOT.ELF, and the launcher skips them too.
Files in assets that the game would leave out or trip over, such as one that is cut off, stop it, each with its reason (--anyway: pack them all the same).
--game names the folder game of an installed copy: then each file in assets is looked up there, and the tool says which of
the game's archives it replaces a file in, or that it is new. Lists of uniform parts are checked for files that are nowhere.
For a mod that goes on top of another one, name that too: --game game --game mods\\cfbr --needs cfbr.
The format: docs/mods.md. Needs nothing but Python.
"""
import argparse, hashlib, json, multiprocessing, os, re, struct, sys, zipfile

TITLE, GAME, FORMAT = 'BLUS31159', 'BLUS31159 01.02', 1
CHUNK = 8 << 20
WHEN = (2014, 1, 1, 0, 0, 0)            # the same files give the same package


def is_program(path):
    return path.lower().endswith(('.self', '.sprx', '.elf')) or path.rsplit('/', 1)[-1].upper() == 'EBOOT.BIN'


def place(path):
    """Where a file below RPCS3's dev_hdd0 goes in a mod, or None."""
    for pattern, top in ((r'disc/[^/]+/(PS3_GAME/.+)', 'disc/'), (rf'game/{TITLE}/(.+)', 'update/'), (rf'home/\d+/savedata/({TITLE}[^/]*/.+)', 'saves/')):
        m = re.fullmatch(pattern, path)
        if m: return top + m.group(1)


def keystream_xor(job):
    """Data of a mod installer's package is XORed with SHA-1 of a counter. No key is involved."""
    prefix, block, raw = job
    sha, pack = hashlib.sha1, struct.Struct('>Q').pack
    n = -(-len(raw) // 16)
    keys = b''.join([sha(prefix + pack(block + i)).digest()[:16] for i in range(n)])[:len(raw)]
    return (int.from_bytes(raw, 'little') ^ int.from_bytes(keys, 'little')).to_bytes(len(raw), 'little')


class Pkg:
    """Reads the package once from its start to its end."""
    def __init__(self, path, jobs):
        self.path, self.jobs = path, jobs
        with open(path, 'rb') as f:
            h = f.read(0x80)
            if h[:4] != b'\x7fPKG' or h[7] != 1: raise SystemExit(f'{path}: not a PS3 package')
            if h[4] & 0x80: raise SystemExit(f'{path}: encrypted for the console. Only the packages of mod installers can be read')
            self.count, = struct.unpack('>I', h[0x14:0x18])
            self.total, self.data, self.size = struct.unpack('>QQQ', h[0x18:0x30])
            if os.path.getsize(path) != self.total: raise SystemExit(f'{path}: not whole')
            self.prefix = h[0x60:0x68] * 2 + h[0x68:0x70] * 2 + bytes(24)
            table = self.read(f, 0, self.count * 32)
            self.files = []
            for i in range(self.count):
                name, n, offset, size, flags = struct.unpack_from('>IIQQI', table, i * 32)
                if flags & 0xff == 4: continue
                at = ['game', TITLE]
                for part in self.read(f, name, n).decode('utf-8').split('/'):
                    if part == '..': at.pop()
                    elif part not in ('', '.'): at.append(part)
                self.files.append(('/'.join(at), offset, size))
        self.files.sort(key=lambda x: (x[1], x[2]))

    def read(self, f, offset, size):
        pad = offset % 16
        f.seek(self.data + offset - pad)
        return keystream_xor((self.prefix, offset // 16, f.read(pad + size)))[pad:]

    def pieces(self):
        """The package's data, decrypted, in order. Checks its checksum at the end."""
        sha = hashlib.sha1()
        with open(self.path, 'rb') as f, multiprocessing.Pool(self.jobs, slower) as pool:
            sha.update(f.read(self.data))
            at, batch = 0, self.jobs * 2
            while at < self.size:
                work = []
                while at < self.size and len(work) < batch:
                    raw = f.read(min(CHUNK, self.size - at)); sha.update(raw)
                    work.append((self.prefix, at // 16, raw)); at += len(raw)
                yield from pool.imap(keystream_xor, work)
            rest = f.read()
        if len(rest) >= 32 and any(rest[-32:-12]):
            sha.update(rest[:-32])
            if sha.digest() != rest[-32:-12]: raise SystemExit(f'{self.path}: damaged, its checksum does not match')

    def contents(self):
        """(path, size, pieces of bytes) for each file."""
        stream, have, at = self.pieces(), b'', 0
        def take(offset, size):
            nonlocal have, at
            while size:
                if offset >= at + len(have):
                    at += len(have); have = next(stream); continue
                part = have[offset - at:offset - at + size]
                offset += len(part); size -= len(part)
                yield part
        for path, offset, size in self.files: yield path, size, take(offset, size)
        for _ in stream: pass                       # to the checksum


def slower():
    if os.name == 'nt':
        import ctypes
        k = ctypes.WinDLL('kernel32'); k.GetCurrentProcess.restype = ctypes.c_void_p
        k.SetPriorityClass(ctypes.c_void_p(k.GetCurrentProcess()), 0x4000)      # below normal


def folder(top):
    out = []
    for d, _, files in os.walk(top):
        for f in files:
            p = os.path.join(d, f); rel = os.path.relpath(p, top).replace(os.sep, '/')
            if rel.count('/') > (rel.split('/')[0] != 'assets') and rel.split('/')[0] in ('assets', 'disc', 'update', 'saves'): out.append((rel, p))
            elif rel != 'mod.json': print(f'left out, not below assets, disc, update or saves: {rel}')
    def read(p):
        with open(p, 'rb') as f:
            while True:
                b = f.read(CHUNK)
                if not b: return
                yield b
    for rel, p in sorted(out): yield rel, os.path.getsize(p), read(p)


def number(path):
    """The number that the game finds a file by, made from its name (game/mods.cpp)."""
    name = re.sub(r'\.edat$', '', path.replace(os.sep, '/').rsplit('/', 1)[-1], flags=re.I).rsplit('.', 1)[0].upper()
    if re.fullmatch('__ASSET__[0-9A-F]{16}', name): return int(name[9:], 16)
    n = 0xCBF29CE484222325
    for c in name.encode('utf-8'): n = (n ^ c) * 0x100000001B3 & (1 << 64) - 1
    return n


KINDS = {b'\xE5\xD2\xC2\x57': 'a package', b'\xD9\xB6\xE5\x8F': 'a text', b'\xB4\x0A\xB5\x64': 'a file of tables'}


def entries(path):
    """The files of an archive or a package: number, kind, where its data ends, its full size. None: a head that we do not know."""
    with open(path, 'rb') as f:
        h = f.read(64)
        if len(h) < 64 or h[:4] != b'BGFA' or h[34] != 8: return None
        count, at, size = struct.unpack_from('<IQQ', h, 12); tags, name = struct.unpack_from('<II', h, 40)
        width = 1 + h[33] + h[34] + h[35] + h[36] + h[37] + h[39] + name
        f.seek(at); d = f.read(size)
    if len(d) < 4 * tags + count * width: raise ValueError('cut off')
    out = []
    for i in range(count):
        e = d[4 * tags + i * width:][:width]; p = 1 + h[33]
        kind = int.from_bytes(e[1:p], 'little'); n, = struct.unpack_from('<Q', e, p); p += 8
        place = int.from_bytes(e[p:p + h[35]], 'little') << h[32]; p += h[35]
        stored = int.from_bytes(e[p:p + h[36]], 'little'); p += h[36]; more = int.from_bytes(e[p:p + h[37]], 'little')
        out.append((n, KINDS.get(d[4 * kind:4 * kind + 4]) if kind < tags else None, place + stored, stored + more if e[0] & 16 else stored))
    return out


def what(data):
    """The kind of file, from how it begins."""
    if data[:4] == b'BGFA': return 'a package'
    if data[:4] == b'DB\0\x08': return 'a file of tables'
    return 'a text' if data.removeprefix(b'\xef\xbb\xbf').lstrip()[:1] == b'<' else None


NOTES = ('.txt', '.md', '.json', '.png', '.jpg', '.jpeg', '.url', '.html', '.ini', '.pdf')


def check(top, has, kinds, sizes):
    """What the game would leave out of the mod's single files, or trip over (game/mods.cpp does the same checks). `has`: what contents() found, empty
    without --game. Returns what is wrong and what may be."""
    wrong, maybe, mine, lists = [], [], {}, []
    for d, _, files in os.walk(os.path.join(top, 'assets')):
        for f in sorted(files):
            p = os.path.join(d, f); name = os.path.relpath(p, top).replace(os.sep, '/'); n = number(f)
            if f.startswith('.') or f.lower().endswith(NOTES) and n not in has: continue
            if n in mine: wrong.append(f'{name}: the same file twice, as {mine[n]} too'); continue
            mine[n] = name; size = os.path.getsize(p)
            with open(p, 'rb') as x: start = x.read(64)
            kind, old = what(start), kinds.get(n)
            if not size: wrong.append(f'{name}: empty'); continue
            if start[:3] == b'NPD': maybe.append(f'{name}: encrypted. It works only if it was made with the key of this game; better put in the plain file'); continue
            if kind == 'a package':
                try: whole = all(end <= size for _, _, end, _ in entries(p) or [])
                except (ValueError, struct.error): whole = False
                if not whole: wrong.append(f'{name}: cut off or damaged'); continue
            if old and kind != old and not (old == 'a text' and kind is None and start[:4] not in (b'DDS ', b'p3R\2')): wrong.append(f"{name}: not {old}, as the game's file of this name"); continue
            if kind is None and not old: wrong.append(f'{name}: neither a package (BGFA) nor a text in XML, so the game cannot use it as a new file'); continue
            if has and sizes.get(n) and size > max(2 * sizes[n], sizes[n] + (4 << 20)): maybe.append(f"{name}: {size:,} bytes, and the game's file has {sizes[n]:,}. The game may run out of memory")
            if kind == 'a text' and size < 1 << 24:
                with open(p, 'rb') as x: text = x.read().decode('utf-8', 'replace')
                if '<officialType' in text or '<partType' in text: lists.append((name, text))
    for name, text in lists:
        used, presets = set(re.findall(r'<bigfile\s+name="([^"]*)"', text)), set(re.findall(r'<officialType\s+name="([^"]*)"', text))
        gone = sorted(b for b in used if has and number(b + '.ast') not in has and number(b + '.ast') not in mine)
        if gone: maybe.append(f'{name}: names files that are nowhere, and the game leaves those parts out: {", ".join(gone[:6])}{f" and {len(gone) - 6} more" if len(gone) > 6 else ""}')
        for part in re.findall(r'<part\s.*?(?=<part\s|</root>|$)', text, re.S):
            file, tags = re.search(r'<bigfile\s+name="([^"]*)"', part), dict(re.findall(r'<(scene|kerningTable|fontColorTexture|numberColorTexture)\s+name="([^"]*)"', part))
            p = mine.get(number(file[1] + '.ast')) if file else None
            inside = {e[0] for e in entries(os.path.join(top, *p.split('/'))) or []} if p and p not in {w.split(':')[0] for w in wrong} else set()
            for tag, n in tags.items():
                if inside and number(n + '.x') not in inside: (wrong if tag == 'scene' else maybe).append(f'{name}: {file[1]} has no {n} in it, which the list names as {tag}' + ('. The game would wait for that 3D model for ever' if tag == 'scene' else ''))
        none = sorted(set(re.findall(r'<official\s+name="([^"]*)"', text)) - presets)
        if none: maybe.append(f'{name}: parts belong to presets that the list does not have as officialType: {", ".join(none[:6])}')
        team = re.fullmatch(r'(.+)_PACK.*_MIXANDMATCH', name.rsplit('/', 1)[-1].rsplit('.', 1)[0].upper())
        if has and team and number(team[1] + '_MixAndMatch.xml') not in {*has, *mine}: wrong.append(f'{name}: the game has no team {team[1]}, so nothing reads this list')
    return wrong, maybe


def contents(game, kinds=None, sizes=None):
    """Number -> where the game, or the folder of a mod, has a file with it. Fills in the kinds and the sizes, too."""
    out = {}; kinds = {} if kinds is None else kinds; sizes = {} if sizes is None else sizes
    for d, _, files in os.walk(game):
        if os.path.basename(d).lower() == 'hdcache': continue
        for f in files:
            n, p = f.lower(), os.path.join(d, f)
            if n.startswith('qkl_') and n.endswith(('.ast', '.ast.edat.dec')):
                for k, kind, _, size in entries(p) or []: out.setdefault(k, []).append(n.replace('.edat.dec', '')); kinds[k] = kind; sizes[k] = max(size, sizes.get(k, 0))
            elif n.endswith(('.ast', '.ast.edat')) and os.path.basename(os.path.dirname(d)).lower() == 'dlc': out.setdefault(number(f), []).append(os.path.basename(d))
            elif os.path.relpath(d, game).replace(os.sep, '/').lower().split('/')[0] == 'assets' and not n.endswith(NOTES): out.setdefault(number(f), []).append(os.path.basename(os.path.normpath(game)))
    return out


def texts(path):
    """Words that the mod changes in the game's program. The loader skips one that does not fit, so say so here."""
    with open(path, encoding='utf-8') as f: all_ = json.load(f)
    for t in all_:
        if set(t) != {'at', 'from', 'to'} or not re.fullmatch('0x[0-9A-Fa-f]{1,8}', t['at']): raise SystemExit(f'{path}: {t}: at (0x...), from and to are needed')
        if not t['from'] or len(t['to'].encode()) > len(t['from'].encode()): raise SystemExit(f"{path}: {t['to']!r} is longer than {t['from']!r}")
    return all_


def make(source, out, about, jobs=8):
    """Writes the mod and returns (files, bytes, left out). Nothing is left behind when it fails."""
    part, n, size, left = out + '.part', 0, 0, []
    try:
        with zipfile.ZipFile(part, 'w', zipfile.ZIP_STORED) as z:
            z.writestr(zipfile.ZipInfo('mod.json', WHEN), json.dumps(dict(format=FORMAT, game=GAME, **about), indent=2, ensure_ascii=False) + '\n')
            is_pkg = os.path.isfile(source)
            for path, bytes_, data in Pkg(source, jobs).contents() if is_pkg else folder(source):
                at = place(path) if is_pkg else path
                if at is None or is_program(at):
                    left.append(path); continue
                info = zipfile.ZipInfo(at, WHEN); info.file_size = bytes_
                with z.open(info, 'w') as f:
                    for b in data: f.write(b)
                if info.file_size != bytes_: raise SystemExit(f'{path}: {info.file_size} bytes instead of {bytes_}')
                n += 1; size += bytes_
        if not n: raise SystemExit(f'{source}: no files for a mod')
        os.replace(part, out)
    finally:
        if os.path.exists(part): os.remove(part)
    return n, size, left


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('source'); ap.add_argument('--id', required=True); ap.add_argument('--name', required=True)
    ap.add_argument('--version', required=True); ap.add_argument('--author'); ap.add_argument('--out'); ap.add_argument('--jobs', type=int, default=8); ap.add_argument('--game', action='append', default=[])
    ap.add_argument('--needs', action='append', default=[], metavar='ID', help='the id of a mod that this one is made for'); ap.add_argument('--anyway', action='store_true')
    ap.add_argument('--description'); ap.add_argument('--texts', help='a JSON list of texts to change in the program: at, from, to')
    a = ap.parse_args()
    if not re.fullmatch(r'[a-z0-9][a-z0-9.-]*', a.id): raise SystemExit('--id: small letters, digits, - and . only')
    out = a.out or f'{a.id}-{a.version.lower()}.cfbrmod'
    if os.path.exists(out): raise SystemExit(f'{out} exists')
    about = dict(id=a.id, name=a.name, version=a.version, **({'author': a.author} if a.author else {}), **({'description': a.description} if a.description else {}))
    if a.texts: about['texts'] = texts(a.texts)
    if a.needs: about['needs'] = a.needs
    for i in a.needs:
        if not re.fullmatch(r'[a-z0-9][a-z0-9.-]*', i): raise SystemExit(f'--needs: {i} is not the id of a mod')
    has, kinds, sizes = {}, {}, {}
    for g in a.game:
        found = contents(g, kinds, sizes)
        if not found: raise SystemExit(f'{g}: no archives of the game, and no files of a mod')
        for k, v in found.items(): has.setdefault(k, []).extend(v)
    if os.path.isdir(a.source):
        wrong, maybe = check(a.source, has, kinds, sizes)
        for x in maybe: print(f'note: {x}')
        for x in wrong: print(f'wrong: {x}')
        if wrong and not a.anyway: raise SystemExit('Nothing was packed. The game would not use these files. --anyway packs them all the same.')
    n, size, left = make(a.source, out, about, a.jobs)
    for p in left: print(f'left out: {p}')
    print(f'{out}: {n} files, {size:,} bytes')
    if a.game:
        with zipfile.ZipFile(out) as z: single = [p for p in z.namelist() if p.startswith('assets/')]
        for p in single: print(f'{p}: ' + (f'replaces the one in {", ".join(sorted(set(has[number(p)])))}' if number(p) in has else 'new, the game has no file of this name'))


if __name__ == '__main__':
    main()
