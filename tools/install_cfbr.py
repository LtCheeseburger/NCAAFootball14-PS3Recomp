"""Put College Football Revamped (cfbr-v21.cfbrmod) over the copy of the game files in the folder `game`.

  python -I tools/setup_game.py --copy-only --cfbr <file>        with the variables of copy_game.py

    disc\\...      goes over game\\disc
    update\\...    goes over game\\dev_hdd0\\game\\BLUS31159
    saves\\...     goes to game\\built-in\\saves; the launcher brings them to the saves and deletes that folder

It is then a part of the game files: it needs no second copy of 8 GB, and no list of mods can switch it off. The player's own
folders are only read, as always: without the folder `game` nothing is installed.

    game\\built-in\\files.txt    every file it put there: size, checksum, date and name, written file by file
    game\\built-in\\mod.json     its own, written last. The game takes the texts for its program from it (game/mods.cpp)

files.txt without mod.json is an install that was stopped: the next one continues it. tools/check_setup.py and the launcher
know it by that too. The original game comes back from the player's own folders, when setup copies them again without this file.

    game\\set-aside\\<time>\\   files of it that the player had changed, for example with ASTra, when they had to go. Nothing reads them
"""
import json, os, shutil, time, zipfile, zlib

import copy_game

ID, NAME = 'cfbr', 'College Football Revamped'
FORMAT, GAME = 1, 'BLUS31159 01.02'
CHUNK = copy_game.CHUNK
DEVICES = {'CON', 'PRN', 'AUX', 'NUL'} | {f'{n}{i}' for n in ('COM', 'LPT') for i in range(1, 10)}


class Bad(Exception):
    """One line for the player."""


def folder(root): return os.path.join(root, 'game', 'built-in')


def safe(path):
    """As in launcher/src/mods.rs: names that Windows takes as they are, and that stay below the folder they are put in."""
    return all(p and not any(ord(c) < 32 or c in '<>:"|?*\\' for c in p) and p[-1] not in '. ' and p.split('.')[0].upper() not in DEVICES for p in path.split('/'))


def program(path):
    p = path.lower()
    return p.endswith('/eboot.bin') or p.endswith(('.elf', '.self', '.sprx', '.exe', '.dll'))


def at(root, name):
    """Where a file of the mod goes: its first folder says it."""
    top, rel = name.split('/', 1)
    to = copy_game.places(root)
    return os.path.join({'disc': to['disc'], 'update': to['update'], 'saves': os.path.join(folder(root), 'saves')}[top.lower()], *rel.split('/'))


def key(path): return os.path.normcase(os.path.abspath(path))


def line(name, of): return '{} {} {:.3f}\t{}\n'.format(*of, name)


def installed(root):
    """Name -> size, checksum, date of what is in files.txt. The last line for a name counts."""
    out = {}
    try:
        with open(os.path.join(folder(root), 'files.txt'), encoding='utf-8') as f:
            for l in f:
                n, _, name = l.rstrip('\n').partition('\t')
                n = n.split(' ')
                if name and len(n) == 3 and l.endswith('\n'): out[name] = (int(n[0]), n[1], float(n[2]))
    except (OSError, ValueError): pass
    return out


def whole(root): return os.path.isfile(os.path.join(folder(root), 'mod.json'))


def remove(root, name, of, when=time.strftime('%Y-%m-%d %H.%M.%S')):
    """Take a file of the mod out of the game: 1 for deleted, 0 for not there, -1 for set aside because the player has changed it.
    ASTra writes files anew, so an unchanged one can have a new date: then the checksum tells."""
    path, (size, crc, date) = at(root, name), of
    if not os.path.isfile(path): return 0
    if not copy_game.same(path, size, date):
        found = 0
        if os.path.getsize(path) == size:
            with open(path, 'rb') as f:
                while piece := f.read(CHUNK): found = zlib.crc32(piece, found)
        if os.path.getsize(path) != size or f'{found:08x}' != crc:
            to = os.path.join(root, 'game', 'set-aside', when, *name.split('/'))
            os.makedirs(os.path.dirname(to), exist_ok=True)
            os.replace(path, to)
            return -1
    os.remove(path)
    return 1


def aside(n): return f', {n} that you had changed moved to game\\set-aside' if n else ''


def title(root):
    with open(os.path.join(folder(root), 'mod.json'), encoding='utf-8') as f: about = json.load(f)
    return f'{about.get("name", NAME)} {about.get("version", "")}'.strip()


class Install:
    """What of the package still has to be unpacked. `need`: its bytes. `room`: what the drive needs free for it at the most."""

    def __init__(self, file, root=copy_game.ROOT):
        self.root = root
        try:
            self.zip = zipfile.ZipFile(file)
            self.text = self.zip.read('mod.json')
            about = json.loads(self.text)
        except FileNotFoundError: raise Bad(f'{file} is not there. Choose the file of {NAME} again.')
        except (OSError, ValueError, KeyError, RuntimeError, zipfile.BadZipFile) as e: raise Bad(f'{file} is not a whole .cfbrmod file ({e}). Copy or download it again.')
        if about.get('id') != ID: raise Bad(f'{os.path.basename(file)} is not {NAME}. Install other mods with the button Mods.')
        if about.get('format') != FORMAT: raise Bad(f'{os.path.basename(file)} needs a newer version of this program.')
        if about.get('game') != GAME: raise Bad(f'{os.path.basename(file)} is made for {about.get("game")}, not for {GAME}.')
        self.title = f'{about.get("name") or NAME} {about.get("version") or ""}'.strip()
        self.files = {}
        for i in sorted(self.zip.infolist(), key=lambda i: i.header_offset):
            name = i.filename
            if i.is_dir() or name == 'mod.json': continue
            if not safe(name): raise Bad(f'{os.path.basename(file)} has a file name that cannot be used here: {name}')
            low = name.lower()
            if low.startswith('assets/'): raise Bad(f'{self.title} brings single files (assets), which cannot be a part of the game files. Install it with the button Mods.')
            if low.startswith(('disc/ps3_game/', 'update/', 'saves/blus31159')) and not program(name): self.files[name] = i
        self.old = installed(root)
        self.todo = [n for n, i in self.files.items() if not self.there(n, i)]
        self.need, self.room, used = sum(self.files[n].file_size for n in self.todo), 0, 0
        for n in self.todo:
            self.room = max(self.room, used + self.files[n].file_size)
            try: gives = os.path.getsize(at(root, n))
            except OSError: gives = 0
            used += self.files[n].file_size - gives
        self.room = max(self.room, used)

    def there(self, name, info):
        """Saves only once: they belong to the player from then on, and the folder they came in is gone."""
        size, crc, when = self.old.get(name, (-1, '', 0))
        return size == info.file_size and crc == f'{info.CRC:08x}' and (name.lower().startswith('saves/') or copy_game.same(at(self.root, name), size, when))

    def leave(self):
        """What the copy of the player's files does not have to bring, because this brings its own."""
        return {key(at(self.root, n)) for n in self.files}

    def write(self, listed):
        path = os.path.join(folder(self.root), 'files.txt')
        with open(path + '.part', 'w', encoding='utf-8') as f: f.writelines(line(n, v) for n, v in listed.items())
        os.replace(path + '.part', path)

    def run(self, report=lambda part: None, say=print, of_the_game=lambda: ()):
        own, done = folder(self.root), 0
        gone = [n for n in self.old if n.lower() not in {f.lower() for f in self.files}]
        if not self.todo and not gone and whole(self.root):
            self.zip.close()
            return say(f'{self.title} is in the game files already')
        os.makedirs(own, exist_ok=True)
        now = dict(self.old)
        self.write(now)                         # without a line that a stop cut off
        with open(os.path.join(own, 'files.txt'), 'a', encoding='utf-8') as listed:
            try: os.remove(os.path.join(own, 'mod.json'))
            except FileNotFoundError: pass
            for name in self.todo:
                info, to = self.files[name], at(self.root, name)
                part = to + '.copying'
                os.makedirs(os.path.dirname(to), exist_ok=True)
                try:
                    with self.zip.open(info) as a, open(part, 'wb') as b:       # zipfile compares the checksum at the file's end
                        while piece := a.read(CHUNK):
                            b.write(piece); done += len(piece); report(done / max(self.need, 1))
                except (zipfile.BadZipFile, EOFError) as e: raise Bad(f'{os.path.basename(self.zip.filename)} is damaged ({e}). Copy or download it again.')
                os.replace(part, to)
                now[name] = (info.file_size, f'{info.CRC:08x}', os.stat(to).st_mtime)
                listed.write(line(name, now[name])); listed.flush()
        # An earlier version's files that this one does not have. Where it had taken the place of a file of the game, the copy of
        # the player's files has brought that back, or it stays: there is no other.
        names = {key(p) for p in of_the_game()}
        went = [remove(self.root, n, self.old[n]) for n in gone if key(at(self.root, n)) not in names]
        left = went.count(1)
        forget(self.root)
        self.write({n: now[n] for n in self.files})
        with open(os.path.join(own, 'mod.json.part'), 'wb') as f: f.write(self.text)
        os.replace(os.path.join(own, 'mod.json.part'), os.path.join(own, 'mod.json'))
        self.zip.close()
        switch_off(self.root, say)
        say(f'{self.title}: {len(self.todo)} files put over the game files, {len(self.files) - len(self.todo)} were there already' + (f', {left} old ones removed' if left else '') + aside(went.count(-1)))


def forget(root):
    """Made by the game from the files that were here before (as in copy_game.py)."""
    for rel in ('mcache', os.path.join('DLC', 'qkl_patch.ast.edat.dec')):
        try: os.remove(os.path.join(copy_game.places(root)['update'], 'USRDIR', rel))
        except OSError: pass


def switch_off(root, say):
    """The same mod in the folder mods would only lie over itself. It stays there, switched off: the launcher can remove it."""
    path = os.path.join(root, 'mods', 'mods.txt')
    try:
        with open(path, encoding='utf-8') as f: lines = f.read().splitlines()
    except OSError: return
    if f'on {ID}' not in lines: return
    with open(path, 'w', encoding='utf-8', newline='\n') as f: f.writelines(('off ' + ID if l == f'on {ID}' else l) + '\n' for l in lines)
    say(f'{NAME} in the folder mods is switched off: it is a part of the game files now')


def take_out(root, of_the_game, say=print):
    """The player's own files were copied again, without the mod: what only the mod had goes. of_the_game: the files they have."""
    names = {key(p) for p in of_the_game}
    went = [remove(root, name, of) for name, of in installed(root).items() if key(at(root, name)) not in names]
    forget(root)
    shutil.rmtree(folder(root), ignore_errors=True)
    say(f'{NAME} is no longer in the game files: {went.count(1)} files of it removed' + aside(went.count(-1)))
