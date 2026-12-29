"""What the game's threads did in frames that came late, against frames that were in time.

    python -I tools/slow_frames.py <file> [--exe ncaa14.exe] [--thread "ppu LoopCore"] [--top 25]
    python -I tools/slow_frames.py <file> --frame <flip>       one frame, 5 ms a line

<file> is what the game wrote with NCAA_SLOW_FRAMES=<file> (game/slow_frames.cpp). Give the ncaa14.exe that wrote it, with
its .pdb beside it, to see the names of the program's own functions.

The samples are a millisecond apart, so a count of samples in a frame is about its milliseconds. "Extra" is what a late
frame has more than a normal one. A thread that waits counts too: its line then ends in the wait.
"""
import argparse, collections, ctypes as C, json, pathlib, re
from ctypes import wintypes as W

ROOT = pathlib.Path(__file__).resolve().parent.parent


def read(path):
    names, frames = {}, []
    for line in open(path, encoding='utf-8', errors='replace'):
        p = line.split()
        if not p: continue
        if p[0] == 'T': names[int(p[1])] = ' '.join(p[2:])
        elif p[0] == 'F' and len(p) == 4: frames.append({'flip': int(p[1]), 'ms': float(p[2]), 'late': p[3] == 'late', 's': []})
        elif p[0] == 'S' and frames and len(p) > 3: frames[-1]['s'].append((float(p[1]), int(p[2]), p[3:]))
    return names, frames


class Names:
    """Guest functions from docs/function-names.json, functions of ncaa14.exe from its .pdb."""

    def __init__(self, exe):
        known = json.loads((ROOT / 'docs' / 'function-names.json').read_text(encoding='utf-8'))
        self.guest = {x['address']: x['name'] for x in known}; self.host = {}; self.sym = None
        if not exe: return
        d = self.sym = C.WinDLL('dbghelp', use_last_error=True); self.h = W.HANDLE(1)
        d.SymInitialize.argtypes = [W.HANDLE, C.c_char_p, W.BOOL]
        d.SymLoadModuleEx.argtypes = [W.HANDLE, W.HANDLE, C.c_char_p, C.c_char_p, C.c_uint64, W.DWORD, C.c_void_p, W.DWORD]
        d.SymLoadModuleEx.restype = C.c_uint64
        d.SymFromAddr.argtypes = [W.HANDLE, C.c_uint64, C.POINTER(C.c_uint64), C.c_void_p]
        exe = pathlib.Path(exe).resolve(); d.SymInitialize(self.h, str(exe.parent).encode(), False)
        self.base = d.SymLoadModuleEx(self.h, None, str(exe).encode(), None, 0x140000000, 0, None, 0)

    def __call__(self, a):
        if re.fullmatch('[0-9A-F]{8}', a): return f'{a} {self.guest[a]}' if a in self.guest else a
        if a.startswith('h+') and self.sym:
            if a not in self.host:
                b = C.create_string_buffer(88 + 512); C.cast(b, C.POINTER(C.c_uint32))[0] = 88
                C.cast(C.addressof(b) + 80, C.POINTER(C.c_uint32))[0] = 500; off = C.c_uint64()
                ok = self.sym.SymFromAddr(self.h, self.base + int(a[2:], 16), C.byref(off), b)
                self.host[a] = C.string_at(C.addressof(b) + 84).decode(errors='replace') if ok else a
            return self.host[a]
        return a


def is_guest(a): return re.fullmatch('[0-9A-F]{8}', a) is not None


def place(stack, name):
    """The innermost game function, and the program's or Windows' function it stands in, if any."""
    i = next((k for k, a in enumerate(stack) if is_guest(a) or a.startswith('g+')), None)
    if i is None: return ' < '.join(name(a) for a in stack[:3])
    host = next((name(a) for a in stack[:i] if a.startswith('h+')), None) or (stack[0] if i else None)
    return name(stack[i]) + (f'  [in {host}]' if host else '')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('file'); ap.add_argument('--exe'); ap.add_argument('--thread'); ap.add_argument('--top', type=int, default=25)
    ap.add_argument('--frame', type=int); ap.add_argument('--callers', action='store_true', help='count every game function on the stack')
    a = ap.parse_args()
    names, frames = read(a.file); name = Names(a.exe)
    if a.frame is not None:
        f = next(x for x in frames if x['flip'] == a.frame); print(f"flip {f['flip']}, {f['ms']} ms")
        for t in sorted({s[1] for s in f['s']}, key=lambda t: names.get(t, '')):
            if a.thread and names.get(t) != a.thread: continue
            print(names.get(t, t)); by = collections.defaultdict(collections.Counter)
            for ms, th, st in f['s']:
                if th == t: by[int(ms // 5) * 5][place(st, name)] += 1
            for ms, c in sorted(by.items()): print(f'  {ms:4} ms  ' + '; '.join(f'{n}x {k}' for k, n in c.most_common(3)))
        return
    late = [f for f in frames if f['late']]; ok = [f for f in frames if not f['late']]
    if not late: raise SystemExit('no late frame in the file')
    print(f"{len(late)} late frames, {sum(f['ms'] for f in late) / len(late):.1f} ms on average, worst {max(f['ms'] for f in late):.0f}; {len(ok)} normal ones to compare with")
    count = {True: collections.Counter(), False: collections.Counter()}; seen = collections.Counter()
    for f in frames:
        # Suspending every thread takes a moment, so samples are rather more than 1 ms apart: share the frame's time among them.
        n = collections.Counter(t for _, t, _ in f['s']); once = set()
        for _, t, st in f['s']:
            if a.thread and names.get(t) != a.thread: continue
            keys = {name(x) for x in st if is_guest(x)} if a.callers else {place(st, name)}
            for k in keys:
                count[f['late']][names.get(t, t), k] += f['ms'] / n[t]
                if f['late']: once.add((names.get(t, t), k))
        seen.update(once)
    rows = [(count[True][k] / len(late) - count[False][k] / max(1, len(ok)), k) for k in count[True]]
    print('extra ms  late  normal  in frames  thread, place')
    for extra, k in sorted(rows, reverse=True)[:a.top]:
        print(f'{extra:7.2f} {count[True][k] / len(late):6.2f} {count[False][k] / max(1, len(ok)):6.2f} {100 * seen[k] / len(late):7.0f}%    {k[0]}: {k[1]}')


if __name__ == '__main__':
    main()
