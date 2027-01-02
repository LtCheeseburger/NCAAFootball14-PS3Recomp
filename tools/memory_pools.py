"""How full the game's own memory pools are, read from a running game. Nothing is written to it.

  python -I tools/memory_pools.py [pid]               one table now
  python -I tools/memory_pools.py [pid] --log x.csv   every ten seconds, until the game ends

The game splits its memory into blocks of a fixed size, and about 130 named pools share them. It counts for itself: bytes in use, the
most that ever was in use, and the smallest that the largest free piece ever was. A file needs one piece, so the last number says how
large a file can be that is loaded at the worst moment. Needs inputs/EBOOT.ELF, to find the game's memory. docs/memory.md has the results.
"""
import argparse, csv, ctypes as c, pathlib, struct, subprocess, sys, time
from ctypes import wintypes as w

POOLS, STEP, END = 0x01CE40B4, 0x200, 0x01D20000       # official v1.02: the pools one behind the other; their name is at +1E0
# The classes of blocks, by the address of their table of functions: where a block keeps (in use, most, smallest largest free piece).
KIND = {0x018AB280: (0x90, 0x94, 0x9C), 0x018AB410: (0x90, 0x94, 0x9C), 0x018AB124: (0x44, 0x48, 0x50), 0x018AB2F8: (0x44, 0x48, 0x50), 0x018AB398: (0x3C, 0x40, 0x48)}


class Info(c.Structure):
    _fields_ = [('base', c.c_void_p), ('owner', c.c_void_p), ('p0', w.DWORD), ('size', c.c_size_t), ('state', w.DWORD), ('p1', w.DWORD), ('type', w.DWORD)]


class Game:
    def __init__(self, pid, elf):
        k = self.k = c.WinDLL('kernel32', use_last_error=True)
        k.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]; k.OpenProcess.restype = w.HANDLE
        k.VirtualQueryEx.argtypes = [w.HANDLE, c.c_void_p, c.POINTER(Info), c.c_size_t]; k.VirtualQueryEx.restype = c.c_size_t
        k.ReadProcessMemory.argtypes = [w.HANDLE, c.c_void_p, c.c_void_p, c.c_size_t, c.POINTER(c.c_size_t)]; k.ReadProcessMemory.restype = w.BOOL
        self.h = k.OpenProcess(0x410, False, pid)
        if not self.h: sys.exit(f'Process {pid} cannot be opened.')
        at, count = struct.unpack_from('>Q', elf, 32)[0], struct.unpack_from('>HH', elf, 54)
        off, va = next((o, v) for t, _, o, v, _, size, _, _ in (struct.unpack_from('>IIQQQQQQ', elf, at + i * count[0]) for i in range(count[1])) if t == 1 and size >= 32)
        whole, a, m = {}, 0, Info()
        while a < 0x7FFFFFFF0000 and k.VirtualQueryEx(self.h, c.c_void_p(a), c.byref(m), c.sizeof(m)):
            if m.owner: whole[m.owner] = whole.get(m.owner, 0) + m.size
            a = (m.base or 0) + m.size
        self.vm = 0
        self.vm = next((b for b, size in whole.items() if size >= 0xF0000000 and self.read(b + va, 32) == elf[off:off + 32]), None)
        if self.vm is None: sys.exit('The memory of the game was not found. Is this the official v1.02?')

    def read(self, a, n):
        b, got = c.create_string_buffer(n), c.c_size_t()
        return b.raw if self.k.ReadProcessMemory(self.h, c.c_void_p(self.vm + a), b, n, c.byref(got)) and got.value == n else None

    def words(self, a, n):
        b = self.read(a, 4 * n)
        return struct.unpack(f'>{n}I', b) if b else None


def blocks(g):
    """{address: (names of its pools, size, in use, most, smallest largest free piece)}, or None when the game is gone"""
    names = {}
    for p in range(POOLS, END, STEP):
        b = g.read(p, STEP)
        if not b: return None
        v, name = struct.unpack('>120I', b[:480]), b[0x1E0:].split(b'\0')[0]
        if 1 <= v[3] <= 9 and len(name) > 1 and all(32 < x < 127 for x in name):
            for a in v[4:4 + v[3]]: names.setdefault(a, []).append(name.decode())
    out = {}
    for a, who in sorted(names.items()):
        v = g.words(a, 48)
        if v and v[0] in KIND: out[a] = (who, v[11] - v[10], *(v[x // 4] for x in KIND[v[0]]))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('pid', nargs='?', type=int); ap.add_argument('--log'); ap.add_argument('--every', type=float, default=10)
    ap.add_argument('--elf', default=str(pathlib.Path(__file__).resolve().parent.parent / 'inputs' / 'EBOOT.ELF'))
    a = ap.parse_args()
    if not a.pid:
        out = subprocess.run(['tasklist', '/fi', 'imagename eq ncaa14.exe', '/fo', 'csv', '/nh'], capture_output=True, text=True).stdout
        pids = [int(r[1]) for r in csv.reader(out.splitlines()) if len(r) > 1 and r[1].isdigit()]
        if len(pids) != 1: sys.exit(f'{len(pids)} games are running. Give the process id.')
        a.pid = pids[0]
    g = Game(a.pid, pathlib.Path(a.elf).read_bytes())
    if a.log:
        new, t0 = not pathlib.Path(a.log).exists(), time.time()
        with open(a.log, 'a', newline='') as f:
            o = csv.writer(f)
            if new: o.writerow(['seconds', 'block', 'size', 'in use', 'most', 'smallest largest free', 'pools'])
            while (b := blocks(g)):
                for at, (who, *v) in b.items(): o.writerow([round(time.time() - t0), f'{at:08X}', *v, ' '.join(who)])
                f.flush(); time.sleep(a.every)
        return
    print('| Block | Pools | Size | In use | Most | Largest piece still free at the worst moment |\n|---|---|--:|--:|--:|--:|')
    for at, (who, size, used, most, piece) in (blocks(g) or {}).items():
        print(f'| `{at:08X}` | {", ".join(who[:4])}{f" and {len(who) - 4} more" if len(who) > 4 else ""} | {size / 1048576:.2f} MB | {used / 1048576:.2f} MB | {most / 1048576:.2f} MB | {piece / 1024:,.0f} KB |')


if __name__ == '__main__': main()
