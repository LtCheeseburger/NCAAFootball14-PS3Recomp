"""Make a mod package (.cfbrmod) from a folder or from a PS3 package (.pkg).

  python -I tools/make_mod.py <folder or .pkg> --id cfbr --name "My mod" --version 1.0 [--author NAME] [--out FILE] [--game FOLDER]

A folder holds any of these, with only the files the mod changes:
  assets/...                    single files out of the game's archives, such as one jersey, by their names
  disc/PS3_GAME/USRDIR/...      files of the disc
  update/USRDIR/DLC/...         files of the installed v1.02 update
  saves/BLUS31159-.../...       saves, such as rosters

Programs (EBOOT.BIN, .self, .sprx, .elf) are left out and named: setup makes
the PC program from the player's own EBOOT.ELF, and the launcher skips them too.
--game names the folder game of an installed copy: then each file in assets is looked up there, and the tool says which of
the game's archives it replaces a file in, or that the game has no file of that name.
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


def numbers(path):
    """The numbers of all files in an archive."""
    with open(path, 'rb') as f:
        h = f.read(64)
        if len(h) < 64 or h[:4] != b'BGFA' or h[34] != 8: return []
        count, at, size = struct.unpack_from('<IQQ', h, 12); tags, name = struct.unpack_from('<II', h, 40)
        width = 1 + h[33] + h[34] + h[35] + h[36] + h[37] + h[39] + name
        f.seek(at); d = f.read(size)
    return [struct.unpack_from('<Q', d, 4 * tags + i * width + 1 + h[33])[0] for i in range(count)]


def contents(game):
    """Number -> where the game has a file with it."""
    out = {}
    for d, _, files in os.walk(game):
        if os.path.basename(d).lower() == 'hdcache': continue
        for f in files:
            n, p = f.lower(), os.path.join(d, f)
            if n.startswith('qkl_') and n.endswith(('.ast', '.ast.edat.dec')):
                for k in numbers(p): out.setdefault(k, []).append(n.replace('.edat.dec', ''))
            elif n.endswith(('.ast', '.ast.edat')) and os.path.basename(os.path.dirname(d)).lower() == 'dlc': out.setdefault(number(f), []).append(os.path.basename(d))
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
    ap.add_argument('--version', required=True); ap.add_argument('--author'); ap.add_argument('--out'); ap.add_argument('--jobs', type=int, default=8); ap.add_argument('--game')
    ap.add_argument('--description'); ap.add_argument('--texts', help='a JSON list of texts to change in the program: at, from, to')
    a = ap.parse_args()
    if not re.fullmatch(r'[a-z0-9][a-z0-9.-]*', a.id): raise SystemExit('--id: small letters, digits, - and . only')
    out = a.out or f'{a.id}-{a.version.lower()}.cfbrmod'
    if os.path.exists(out): raise SystemExit(f'{out} exists')
    about = dict(id=a.id, name=a.name, version=a.version, **({'author': a.author} if a.author else {}), **({'description': a.description} if a.description else {}))
    if a.texts: about['texts'] = texts(a.texts)
    n, size, left = make(a.source, out, about, a.jobs)
    for p in left: print(f'left out: {p}')
    print(f'{out}: {n} files, {size:,} bytes')
    if a.game:
        has = contents(a.game)
        if not has: raise SystemExit(f'{a.game}: no archives of the game')
        with zipfile.ZipFile(out) as z: single = [p for p in z.namelist() if p.startswith('assets/')]
        for p in single: print(f'{p}: ' + (f'replaces the one in {", ".join(sorted(set(has[number(p)])))}' if number(p) in has else 'the game has no file of this name'))


if __name__ == '__main__':
    main()
