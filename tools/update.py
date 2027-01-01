"""Updates a release folder from the releases on GitHub. The launcher runs it; it needs nothing but Windows' own curl.exe.

  update.py check          is there a newer release? Prints "@update <tag> <bytes>" or "@current <tag>"
  update.py get <tag>      download it, compare its SHA-256 with GitHub's, unpack it to update\\new
  update.py apply          put its files in place. What they replace goes to update\\old until the next start of the launcher

Only files of the release are touched: its list is release.json. The player's game files, mods, settings, saves, game.dll and the
mods' folder are not in it, and a package that brings such a file is refused. Nothing about the PC or the player is sent.
"""
import hashlib, json, os, re, shutil, subprocess, sys, time, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPO = 'LtCheeseburger/NCAAFootball14-PS3Recomp'
LIST = f'https://api.github.com/repos/{REPO}/releases?per_page=30'
FILES = f'https://github.com/{REPO}/releases/download/'
ASSET = re.compile(r'NCAA14-[\w.-]+\.zip')
LAUNCHER, INFO = 'NCAA14-Launcher.exe', 'release.json'
NEEDED = (LAUNCHER, INFO, 'ncaa14.exe', 'recipe.txt', 'tools/run_game.bat', 'tools/update.py')
# The player's own. game/dll holds headers of the release.
PLAYERS = re.compile(r'(?!game/dll/)(game|mods|run|build|installed|inputs|gamedata|update)(/|$)|game\.dll', re.I)


class Stop(Exception): pass


def say(*words): print(*words, flush=True)


def curl(url, out=None, size=0):
    """Windows' own curl uses Windows' certificates and proxy settings."""
    exe = os.path.join(os.environ.get('SystemRoot', r'C:\Windows'), 'System32', 'curl.exe')
    cmd = [exe, '-sS', '-L', '--fail', '--proto', '=https', '--proto-redir', '=https', '--connect-timeout', '20', '--retry', '2', url]
    try:
        p = subprocess.Popen(cmd + (['-o', out] if out else []), stdout=subprocess.PIPE, stderr=subprocess.PIPE, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    except OSError:
        raise Stop('Windows\' curl.exe is missing, which the update needs. Download the release from GitHub yourself.')
    if out:
        while p.poll() is None:
            time.sleep(0.2)
            if size and os.path.exists(out): say('@progress', min(950, os.path.getsize(out) * 950 // size), -1)
    data, err = p.communicate()
    if p.returncode:
        raise Stop('GitHub could not be reached: ' + (err.decode('utf-8', 'replace').strip().splitlines() or [f'error {p.returncode}'])[-1])
    return data


def mine():
    try:
        with open(os.path.join(ROOT, INFO), encoding='utf-8') as f: return json.load(f)
    except (OSError, ValueError):
        raise Stop('This folder is not a release, so it cannot update itself.')


def releases():
    """Newest first: (published, tag, file name, size, SHA-256, address)."""
    out = []
    for r in json.loads(curl(LIST)):
        files = [a for a in r.get('assets', ()) if ASSET.fullmatch(a['name'])]
        if r.get('draft') or not r.get('published_at') or len(files) != 1: continue
        a = files[0]; digest = a.get('digest') or ''
        if a['browser_download_url'].startswith(FILES) and re.fullmatch(r'sha256:[0-9a-f]{64}', digest):
            out.append((r['published_at'], r['tag_name'], a['name'], a['size'], digest[7:], a['browser_download_url']))
    return sorted(out, reverse=True)


def check():
    now = mine(); newest = next(iter(releases()), None)
    # Times of GitHub and ours are both written 2027-01-01T08:00:00Z, so their order is the order of the text.
    if newest and newest[1] != now['tag'] and newest[0] > now['built']: say('@update', newest[1], newest[3])
    else: say('@current', now['tag'])


def get(tag):
    now = mine(); work = os.path.join(ROOT, 'update')
    found = next((r for r in releases() if r[1] == tag), None)
    if not found: raise Stop(f'The release {tag} is not on GitHub any more.')
    _, _, name, size, digest, url = found
    shutil.rmtree(work, ignore_errors=True); os.makedirs(work, exist_ok=True)
    if shutil.disk_usage(work).free < size * 5: raise Stop(f'There is not enough free space here. The update needs {size * 5 // 1000000} MB.')
    say('@step Downloading', tag)
    path, new = os.path.join(work, name), os.path.join(work, 'new')
    curl(url, path, size)
    with open(path, 'rb') as f: got = hashlib.sha256(f.read()).hexdigest()
    if got != digest: raise Stop('The download is damaged: its checksum does not match the one on GitHub. Nothing was changed.')
    say('@step Unpacking', tag); say('@progress', 960, -1)
    unpack(path, new)
    os.remove(path)
    with open(os.path.join(new, INFO), encoding='utf-8') as f: info = json.load(f)
    if info['tag'] != tag: raise Stop(f'The download calls itself {info["tag"]}, not {tag}. Nothing was changed.')
    change = [r for r in files_of(new) if not same(os.path.join(new, r), os.path.join(ROOT, r))]
    with open(os.path.join(work, 'ready'), 'w') as f: f.write(tag)
    say('@ready', tag, len(change), int(not same(os.path.join(new, 'recipe.txt'), os.path.join(ROOT, 'recipe.txt'))))


def unpack(path, new):
    with zipfile.ZipFile(path) as z:
        names = [n for n in z.namelist() if not n.endswith('/')]
        top = names[0].split('/')[0] + '/' if names else ''
        rel = {}
        for n in names:
            r = n[len(top):]
            if not n.startswith(top) or not r or '\\' in r or ':' in r or any(p in ('', '.', '..') for p in r.split('/')) or PLAYERS.match(r):
                raise Stop(f'The download holds a file that does not belong in a release: {n}. Nothing was changed.')
            rel[n] = r
        if missing := set(NEEDED) - set(rel.values()): raise Stop(f'The download has no {min(missing)}. Nothing was changed.')
        for n, r in rel.items():
            to = os.path.join(new, *r.split('/')); os.makedirs(os.path.dirname(to), exist_ok=True)
            with z.open(n) as a, open(to, 'wb') as b: shutil.copyfileobj(a, b, 1 << 20)


def files_of(top):
    return [os.path.relpath(os.path.join(d, f), top).replace(os.sep, '/') for d, _, fs in os.walk(top) for f in fs]


def same(a, b):
    try:
        if os.path.getsize(a) != os.path.getsize(b): return False
        with open(a, 'rb') as x, open(b, 'rb') as y: return x.read() == y.read()
    except OSError:
        return False


def apply():
    """A program that runs cannot be overwritten on Windows, but it can be renamed: the old file moves away, then the new one in."""
    work = os.path.join(ROOT, 'update'); new, old = os.path.join(work, 'new'), os.path.join(work, 'old')
    if not os.path.isfile(os.path.join(work, 'ready')): raise Stop('There is no downloaded update.')
    had = set(mine().get('files', ()))
    bring = files_of(new)
    change = [r for r in bring if not same(os.path.join(new, r), os.path.join(ROOT, r))]
    gone = [r for r in had - set(bring) if not PLAYERS.match(r) and '..' not in r.split('/') and os.path.isfile(os.path.join(ROOT, r))]
    # The launcher next to last, and release.json last: after a power cut in between, the old launcher offers the update again.
    change.sort(key=lambda r: (r == INFO, r == LAUNCHER, r))
    say('@step Putting the new files in place')
    done = []
    def move(a, b):
        os.makedirs(os.path.dirname(b), exist_ok=True)
        for i in range(20):                              # a virus scanner may hold a new file for a moment
            try: os.replace(a, b); break
            except PermissionError:
                if i == 19: raise
                time.sleep(0.25)
        done.append((a, b))
    try:
        for i, r in enumerate(change):
            at = os.path.join(ROOT, r)
            if os.path.lexists(at): move(at, os.path.join(old, r))
            move(os.path.join(new, r), at)
            if i % 20 == 0: say('@progress', 1000 * i // len(change), -1)
        for r in gone: move(os.path.join(ROOT, r), os.path.join(old, r))
    except OSError as e:
        for a, b in reversed(done): os.replace(b, a)
        raise Stop(f'{e.strerror}: {e.filename}. The old version was put back. Close everything that uses this folder and try again.')
    os.remove(os.path.join(work, 'ready'))


def main(args):
    try:
        if args[:1] == ['check'] and len(args) == 1: check()
        elif args[:1] == ['get'] and len(args) == 2: get(args[1])
        elif args == ['apply']: apply()
        else: raise SystemExit(__doc__)
    except (Stop, OSError, ValueError, KeyError, zipfile.BadZipFile) as e:
        say('@failed', e if isinstance(e, Stop) else f'The update did not work: {type(e).__name__}: {e}'); return 1
    say('@done'); return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
