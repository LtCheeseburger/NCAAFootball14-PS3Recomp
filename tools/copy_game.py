"""Copy the player's game files into the folder `game` beside the program, where the game then reads them.

  python -I tools/copy_game.py           NCAA14_DISC, NCAA14_GAME and NCAA_ELF name the player's own files

    game\\disc\\PS3_GAME\\...              the disc
    game\\dev_hdd0\\game\\BLUS31159\\...    the installed v1.02 update
    game\\EBOOT.ELF                       the decrypted program
    game\\copied.json                     what came from where

The player's own folders are only read. tools/setup_game.py does this as its first step (NCAA_COPY_GAME=0: not at all),
and tools/run_game.bat takes the files from here when nothing else is set. The copy is the game's to write in, so the
update needs no second working copy (make_hdd0_view.py). Files that are here already are not copied again, so a stopped
copy continues. Files inside the program's folder, such as an installed mod, stay where they are.
"""
import json, os, shutil, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TITLE = 'BLUS31159'
CHUNK = 16 << 20        # large pieces: on a hard drive that holds both copies every switch is a seek


def places(root):
    own = os.path.join(root, 'game')
    return {'disc': os.path.join(own, 'disc'), 'update': os.path.join(own, 'dev_hdd0', 'game', TITLE), 'elf': os.path.join(own, 'EBOOT.ELF')}


def inside(path, root):
    path, root = (os.path.normcase(os.path.realpath(p)) for p in (path, root))
    try:
        return os.path.commonpath([path, root]) == root
    except ValueError:              # another drive
        return False


def of_the_disc(rel):
    """Not the console's own update file, and not what lies beside the archives, such as backups (as in launcher/src/pkg.rs)."""
    parts = rel.upper().split(os.sep)
    if parts[0] == 'PS3_UPDATE': return False
    if len(parts) == 3 and parts[:2] == ['PS3_GAME', 'USRDIR']: return parts[2].endswith('.AST') or parts[2] == 'EBOOT.BIN'
    return parts[0] in ('PS3_GAME', 'PS3_DISC.SFB')


def of_the_update(rel):
    """Not the list the game makes of the files it finds, and not unpacked or unfinished files."""
    name = os.path.basename(rel).lower()
    return name != 'mcache' and not name.endswith(('.dec', '.part', '.copying'))


def files(folder, keep):
    out = {}
    for d, _, names in os.walk(folder, followlinks=True):
        for n in names:
            p = os.path.join(d, n); rel = os.path.relpath(p, folder)
            if keep(rel):
                s = os.stat(p); out[rel] = (s.st_size, s.st_mtime)
    return out


def same(path, size, when):
    """The file is there as it was copied. Two seconds: what the drives of older systems keep of a time."""
    try: s = os.stat(path)
    except OSError: return False
    return s.st_size == size and abs(s.st_mtime - when) <= 2


class Copy:
    """What has to be copied from the player's own places. `need`: bytes still to copy. `leave`: full paths of files in the
    folder game that stay as they are, because College Football Revamped brings its own (install_cfbr.py)."""

    def __init__(self, disc, update, elf, root=ROOT, leave=()):
        self.root, self.to, self.leave = root, places(root), leave
        self.list = os.path.join(root, 'game', 'copied.json')
        self.have = dict(disc=disc, update=update, elf=elf)
        try:
            with open(self.list, encoding='utf-8') as f: self.before = json.load(f)
        except (OSError, ValueError): self.before = {}
        self.parts, self.need = {}, 0
        for kind, src in self.have.items():
            if not src or not os.path.exists(src) or inside(src, root): continue
            if kind == 'elf': s = os.stat(src); found = {'': (s.st_size, s.st_mtime)}
            else: found = files(src, of_the_disc if kind == 'disc' else of_the_update)
            # Size and date tell a file that was copied already, but not one of this folder from one of another.
            src = os.path.abspath(src)
            todo = [r for r, (size, when) in sorted(found.items()) if not self.left(kind, r) and (self.other(kind, src) or not same(self.at(kind, r), size, when))]
            self.parts[kind] = (src, found, todo)
            self.need += sum(found[r][0] for r in todo)

    def other(self, kind, src): return os.path.normcase(self.before.get(kind, {}).get('from', '')) != os.path.normcase(src)

    def left(self, kind, rel): return bool(self.leave) and os.path.normcase(os.path.abspath(self.at(kind, rel))) in self.leave

    def of_the_game(self):
        """Full paths of what the player's own folders have, as far as this or an earlier copy knows."""
        known = {k: v.get('files', {}) for k, v in self.before.items()} | {k: found for k, (_, found, _) in self.parts.items()}
        return [self.at(kind, r) for kind, names in known.items() for r in names]

    def at(self, kind, rel): return os.path.join(self.to[kind], rel) if rel else self.to[kind]

    def run(self, report=lambda part: None, say=print):
        """Returns where the game files are now: disc, update, elf."""
        if not self.parts: return self.have
        now, done = dict(self.before), 0
        for kind, (src, found, todo) in self.parts.items():
            old = self.before.get(kind, {}).get('files', {})
            gone = self.clear(kind, old, {}, say) if self.other(kind, src) else 0
            new = {r: list(v) for r, v in found.items()}
            self.write(now, kind, src, {**old, **new})          # a copy that is stopped here knows what it put there
            for rel in todo:
                at = self.at(kind, rel); part = at + '.copying'
                os.makedirs(os.path.dirname(at), exist_ok=True)
                with open(os.path.join(src, rel) if rel else src, 'rb') as a, open(part, 'wb') as b:
                    while piece := a.read(CHUNK):
                        b.write(piece); done += len(piece); report(done / max(self.need, 1))
                size, when = found[rel]
                if os.path.getsize(part) != size: raise OSError(f'{os.path.join(src, rel)} changed while it was copied')
                os.utime(part, (when, when)); os.replace(part, at)
            gone += self.clear(kind, old, new, say)
            if kind == 'update' and (todo or gone):
                # Made by the game from the files that were here before.
                for rel in ('mcache', os.path.join('DLC', 'qkl_patch.ast.edat.dec')):
                    try: os.remove(os.path.join(self.to[kind], 'USRDIR', rel))
                    except OSError: pass
            self.write(now, kind, src, new)
            say(f'{src} -> {self.to[kind]}: {len(todo)} files copied, {len(found) - len(todo)} were there already' + (f', {gone} old ones removed' if gone else ''))
        return {k: self.to[k] if k in self.parts else v for k, v in self.have.items()}

    def clear(self, kind, old, new, say):
        """Files an earlier copy put here from another folder. What the player changed or added since then stays."""
        names, gone = {r.lower() for r in new}, 0
        for rel, (size, when) in old.items():
            at = self.at(kind, rel)
            if rel.lower() in names or not os.path.exists(at) or self.left(kind, rel): continue
            if same(at, size, when): os.remove(at); gone += 1
            else: say(f'kept, changed since it was copied: {at}')
        return gone

    def write(self, now, kind, src, listed):
        now[kind] = {'from': src, 'files': listed}
        os.makedirs(os.path.dirname(self.list), exist_ok=True)
        with open(self.list + '.part', 'w', encoding='utf-8') as f: json.dump(now, f, indent=0)
        os.replace(self.list + '.part', self.list)


def wanted(): return os.environ.get('NCAA_COPY_GAME') != '0'


def main():
    c = Copy(os.environ.get('NCAA14_DISC'), os.environ.get('NCAA14_GAME'), os.environ.get('NCAA_ELF'))
    free = shutil.disk_usage(ROOT).free
    if free < c.need + (1 << 30): sys.exit(f'{free / 1e9:.0f} GB free on {os.path.splitdrive(ROOT)[0]}. The game files need {c.need / 1e9:.1f} GB.')
    for kind, path in c.run().items(): print(f'{kind}: {path}')


if __name__ == '__main__':
    main()
