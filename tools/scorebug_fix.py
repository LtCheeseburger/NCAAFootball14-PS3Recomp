"""Take the five empty masks out of the CFBR V21 score bar ("GameClock" movie in qkl_patch.ast).

Each of the five makes the game draw the whole score bar into the stencil buffer and clear it
again: four extra passes a frame, close to half of all draw calls during a play. The fix is the
community's 30-byte edit: the five objects stay, but stop being masks and become fully transparent.

Usage: python -I tools/scorebug_fix.py <qkl_patch.ast or qkl_patch.ast.edat.dec> [--check] [--undo] [--force]
  (no option)  apply the fix in place: same file size, nothing else moves
  --check      only report; exit code 0 = fixed, 1 = needs the fix, 2 = not this movie
  --undo       put the original 30 bytes back
  --force      allow writing to a file inside an RPCS3 folder
Exit codes otherwise: 0 done or nothing to do, 2 movie not found, 3 refused or not possible.

The movie sits three archives deep (entries 006 -> 014 -> 066, counted from one) and is packed with
zlib in a slot with four spare bytes. Packing it again with zlib comes out about 200 bytes too
long, so the packed stream itself is edited (see "Deflate" below). In CFBR V21 the edited stream
is exactly as long as the old one: only bytes of that stream change, and no size or directory field.
"""
import hashlib, os, struct, sys, zlib
from bisect import bisect_right
from collections import Counter

BEFORE = 'c21a66ab5f6eeee561775a01db16610316061527a804a5d6c6474ca120d09660'
AFTER = 'd9b1dbf828c2becccdaac2487a52701eb6ba33731aedd9d23a742e2f8396e965'
SIZE = 91576
GUESS = (5, 13, 65)                       # entries 006 -> 014 -> 066, counted from zero
# Record offset in the movie: the original flag byte, colour multiplier and clip depth low byte.
RECORDS = {0xA710: (0x6E, 0x7CFFFFFF, 0x37), 0xAD78: (0x66, 0xFFFFFFFF, 0xDE), 0xAFB8: (0x46, 0xFFFFFFFF, 0xBC),
           0xB538: (0x66, 0xFFFFFFFF, 0x11), 0xCC48: (0x46, 0xFFFFFFFF, 0x2B)}
# How the V21 archive packed the spots the fix touches: movie offset -> the tokens that started there
# (see "Deflate"). With these, --undo gives back the very same file, not just the same movie.
V21_PACKED = '4fed04255eadcc6201ceff13835ecee8e17eb6d657620c11458027bed02ac924'
V21_TOKENS = {
    0xA708: [(40, 840)], 0xA736: [(16, 840), 72], 0xA748: [(7, 48)], 0xAD70: [(19, 15448)], 0xAD9B: [(5, 1640), (15, 64)],
    0xADB0: [(7, 48), (12, 128)], 0xADDF: [(15, 64)], 0xAE9D: [31, (16, 256), 74], 0xAEB8: [(11, 320)], 0xAFAF: [100, (19, 448)],
    0xAFDE: [128, (20, 4880), 188, (15, 128)], 0xB0F0: [(19, 320)], 0xB1B0: [(19, 1088)], 0xB537: [(12, 64)], 0xB55A: [(21, 64)],
    0xB570: [(7, 48)], 0xBCF3: [(21, 3352), (105, 192)], 0xCC40: [(19, 6992)], 0xCC6A: [(22, 3256), (4, 7420), (15, 7248)],
    0xCD58: [(21, 6416), (17, 6160), 77], 0xCEEA: [(20, 8528), 78]}


class Stop(Exception):
    """Cannot go on; nothing has been written."""


def sha(data):
    return hashlib.sha256(data).hexdigest()


def edit(movie, undo=False):
    """The movie with the 30 bytes changed, or changed back."""
    b = bytearray(movie)
    for p, (flag, colour, depth) in RECORDS.items():
        b[p + 7] = flag if undo else (b[p + 7] & ~0x40) | 8            # not a mask; use the colour below
        b[p + 40:p + 44] = (colour if undo else 0).to_bytes(4, 'big')  # colour and alpha multiplier
        b[p + 56:p + 60] = (depth if undo else 0).to_bytes(4, 'big')   # clip depth
    return bytes(b)


# --- EA "BGFA" archives ---------------------------------------------------------------------------
# 64-byte little-endian header: "BGFA1.05", entry count at 12, directory offset and size at 16 and 24,
# byte widths of the directory fields at 33..39, tag count at 40, name length at 44. The directory is
# a list of 4-byte tags, then one record per entry: flags (bit 0 = zlib), id, offset, stored size,
# and unpacked size minus stored size. An entry can itself be an archive.

def parse(read, size):
    """The entries of an archive. `read(offset, count)` gives its bytes."""
    h = read(0, 64)
    if len(h) < 64 or h[:4] != b'BGFA': raise ValueError('not a BGFA archive')
    count, = struct.unpack_from('<I', h, 12); at, dsize = struct.unpack_from('<QQ', h, 16)
    wflag, wid, woff, wstored, wdiff, shift, wunknown = h[33:40]
    tags, wname = struct.unpack_from('<II', h, 40)
    width = 1 + wflag + wid + woff + wstored + wdiff + wunknown + wname
    if at + dsize > size or 4 * tags + count * width > dsize: raise ValueError('bad BGFA directory')
    d, c, out = read(at, dsize), 4 * tags, []
    for i in range(count):
        e = {'index': i, 'flags': d[c]}; c += 1 + wflag + wid
        for name, w in (('off', woff), ('stored', wstored), ('diff', wdiff)):
            e[name], e[name + '_at'] = int.from_bytes(d[c:c + w], 'little'), (at + c, w); c += w
        e['off'] <<= shift; c += wunknown + wname
        if e['off'] + e['stored'] > size: raise ValueError('BGFA entry outside its archive')
        out.append(e)
    starts = sorted({e['off'] for e in out} | {at, size}); users = Counter(e['off'] for e in out)
    for e in out:                           # the room an entry has: up to the next thing in the archive
        e['slot'] = starts[bisect_right(starts, e['off'])] - e['off'] if e['off'] < size else 0
        e['alone'] = users[e['off']] == 1 and e['slot'] >= e['stored']
    return out


def reader(data):
    return lambda off, count: data[off:off + count]


def content(read, e):
    data = read(e['off'], e['stored'])
    return zlib.decompress(data) if e['flags'] & 1 else data


def follow(read, size, path):
    """Walk down nested archives by entry numbers. Gives [(entry, bytes of the archive it is in)],
    outermost first (None for the file itself), then the bytes found at the end."""
    chain, box = [], None
    for i in path:
        e = parse(read, size)[i]; data = content(read, e)
        chain.append((e, box)); box, read, size = data, reader(data), len(data)
    return chain, data


def search(read, size, depth=0):
    """Every path to the movie, fixed or not, wherever it is in the archive."""
    for e in parse(read, size):
        try:                                # the first bytes say whether this is an archive too
            head = read(e['off'], min(e['stored'], 2048 if e['flags'] & 1 else 4))
            if e['flags'] & 1: head = zlib.decompressobj().decompress(head, 4)
            if head[:4] == b'BGFA' and depth < 4:
                data = content(read, e)
                for rest in search(reader(data), len(data), depth + 1): yield (e['index'],) + rest
            elif e['stored'] + (e['diff'] if e['flags'] & 1 else 0) == SIZE and sha(content(read, e)) in (BEFORE, AFTER):
                yield (e['index'],)
        except (ValueError, zlib.error):
            pass                            # not an archive after all, or not zlib: not what we look for


# --- Deflate: change a few bytes inside a zlib stream without packing it again ---------------------
# A stream is a run of blocks. Each block has its own Huffman codes and then a list of tokens: a byte,
# or "copy `length` bytes from `distance` back". We read the tokens, keep every one that still gives
# the right bytes, replace the others with the cheapest tokens the block's codes can say, and write
# the blocks out again with their codes untouched. The result differs in size by a few bits.

LEN_BASE = (3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258)
LEN_EXTRA = (0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0)
DIST_BASE = (1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073,
             4097, 6145, 8193, 12289, 16385, 24577)
DIST_EXTRA = (0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13)
LENGTHS_ORDER = (16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15)
FIXED = [8] * 144 + [9] * 112 + [7] * 24 + [8] * 8, [5] * 30
MAX_DISTANCE = 32768 - 262                # the farthest zlib itself ever copies from


def codes(lengths):
    """Huffman codes from code lengths: symbol -> (code, in the bit order of the stream; length)."""
    out, code = {}, 0
    for n in range(1, 16):
        for s, l in enumerate(lengths):
            if l == n: out[s] = (int(format(code, '0%db' % n)[::-1], 2), n); code += 1
        code <<= 1
    return out


class Bits:
    def __init__(self, data): self.data, self.at = data, 0

    def get(self, n):                       # the next n bits, lowest first
        p = self.at; self.at += n
        return (int.from_bytes(self.data[p >> 3:(p + n + 7) >> 3], 'little') >> (p & 7)) & ((1 << n) - 1)

    def symbol(self, table):                # table: (code, length) -> symbol
        v = self.get(15); self.at -= 15
        for n in range(1, 16):
            s = table.get((v & ((1 << n) - 1), n))
            if s is not None: self.at += n; return s
        raise ValueError('bad Huffman code')


def read_blocks(stream):
    """The blocks of a zlib stream as [header bits, literal/length code lengths, distance code lengths,
    tokens]. A token is a byte value or a (length, distance) copy."""
    if len(stream) < 8 or stream[0] & 15 != 8 or stream[1] & 32: raise ValueError('not a plain zlib stream')
    b, blocks = Bits(stream[2:-4]), []
    while True:
        start = b.at; final, kind = b.get(1), b.get(2)
        if kind == 1: ll, dl = FIXED
        elif kind == 2:
            nl, nd, nc = b.get(5) + 257, b.get(5) + 1, b.get(4) + 4
            cl = [0] * 19
            for i in range(nc): cl[LENGTHS_ORDER[i]] = b.get(3)
            table, lens = {v: k for k, v in codes(cl).items()}, []
            while len(lens) < nl + nd:      # the code lengths are themselves packed: 16-18 mean repeats
                s = b.symbol(table)
                lens += [s] if s < 16 else [lens[-1]] * (3 + b.get(2)) if s == 16 else [0] * (3 + b.get(3)) if s == 17 else [0] * (11 + b.get(7))
            ll, dl = lens[:nl], lens[nl:nl + nd]
        else: raise ValueError('a block that is stored, not packed')
        n = b.at - start; b.at = start; header = (b.get(n), n)
        lt, dt, tokens = {v: k for k, v in codes(ll).items()}, {v: k for k, v in codes(dl).items()}, []
        while True:
            s = b.symbol(lt)
            if s == 256: break              # end of block
            if s > 256:
                n = LEN_BASE[s - 257] + b.get(LEN_EXTRA[s - 257]); s = b.symbol(dt)
                s = (n, DIST_BASE[s] + b.get(DIST_EXTRA[s]))
            tokens.append(s)
            if b.at > 8 * len(b.data): raise ValueError('stream cut short')
        blocks.append([header, ll, dl, tokens])
        if final: return blocks


def length_bits(n, lc):
    """A copy length in a block's codes as (bits, count); None when the block has no code for it."""
    i = bisect_right(LEN_BASE, n) - 1; e = lc.get(257 + i)
    return e and (e[0] | ((n - LEN_BASE[i]) << e[1]), e[1] + LEN_EXTRA[i])


def distance_bits(d, dc):
    i = bisect_right(DIST_BASE, d) - 1; e = dc.get(i)
    return e and (e[0] | ((d - DIST_BASE[i]) << e[1]), e[1] + DIST_EXTRA[i])


def token_bits(token, lc, dc):
    if isinstance(token, int): return lc.get(token)
    a, b = length_bits(token[0], lc), distance_bits(token[1], dc)
    return a and b and (a[0] | (b[0] << a[1]), a[1] + b[1])


def write_blocks(blocks):
    acc = n = 0
    for (header, count), ll, dl, tokens in blocks:
        lc, dc = codes(ll), codes(dl); acc |= header << n; n += count
        for t in tokens + [256]:
            v, k = token_bits(t, lc, dc); acc |= v << n; n += k
    return acc.to_bytes((n + 7) >> 3, 'little')


def size(token):
    return 1 if isinstance(token, int) else token[0]


def starts(tokens, at):
    """Where in the data each token starts, and where the last one ends."""
    out = [at]
    for t in tokens: out.append(out[-1] + size(t))
    return out


def right(data, at, token):
    """Does this token, at this place, give the bytes of `data`?"""
    if isinstance(token, int): return data[at] == token
    n, d = token
    return d <= at and data[at:at + n] == (data[at - d:at] * (n // d + 1))[:n]


def cheapest(data, a, b, lc, dc):
    """The tokens with the fewest bits for data[a:b] in one block's codes: at every byte, from the end
    backwards, the byte itself and the longest copy in each distance class are tried."""
    far = float('inf'); cost, pick = [0] * (b - a + 1), [None] * (b - a)
    lengths = [None] * 3 + [length_bits(n, lc) for n in range(3, 259)]
    for i in range(b - 1, a - 1, -1):
        e = lc.get(data[i]); c, t = (e[1] + cost[i + 1 - a], data[i]) if e else (far, None)
        room, seen = min(258, b - i), []
        for s, e in sorted(dc.items()):     # one distance code covers distances lo..hi at the same price
            lo = DIST_BASE[s]; hi = min(lo + (1 << DIST_EXTRA[s]) - 1, i, MAX_DISTANCE); n, j, d = 3, i - hi, 0
            while lo <= hi and n <= room:
                j = data.find(data[i:i + n], j, i - lo + n)
                if j < 0: break
                while n < room and data[j + n] == data[i + n]: n += 1
                d = i - j; n += 1           # found n bytes alike; is there a longer one further on?
            n -= 1; k = e[1] + DIST_EXTRA[s]
            if not d or any(n2 >= n and k2 <= k for n2, k2 in seen): continue   # a cheaper class does as well
            seen.append((n, k))
            for m in range(3, n + 1):
                if lengths[m] and lengths[m][1] + k + cost[i + m - a] < c: c, t = lengths[m][1] + k + cost[i + m - a], (m, d)
        cost[i - a], pick[i - a] = c, t
    if cost[0] == far: raise ValueError('the block has no code for a byte that is needed')
    out, i = [], a
    while i < b: out.append(pick[i - a]); i += size(out[-1])
    return out


def repair(stream, data, limit, known=None):
    """The zlib stream changed as little as possible so that it unpacks to `data` and is at most
    `limit` bytes. Wrong tokens are replaced; if the result is too long, a few tokens either side are
    done again with them, then a few more. `known` puts tokens back first: {offset in data: tokens}."""
    for wide in (0, 1, 2, 4, 8, 16, 32, 64):
        blocks = read_blocks(stream); at = 0
        if sum(size(t) for block in blocks for t in block[3]) != len(data): raise ValueError('not the same length')
        for block in blocks:
            lc, dc, tokens = codes(block[1]), codes(block[2]), block[3]
            where, out, i = starts(tokens, at), [], 0
            while i < len(tokens):          # known tokens go back where they fit between two token starts
                old = (known or {}).get(where[i], []); ends = starts(old, where[i])
                if old and ends[-1] in where[i:] and all(right(data, p, t) and token_bits(t, lc, dc) for p, t in zip(ends, old)):
                    out += old; i = where.index(ends[-1], i)
                else: out.append(tokens[i]); i += 1
            tokens, where, out, i, spans = out, starts(out, at), [], 0, []
            for bad in (i for i, t in enumerate(tokens) if not right(data, where[i], t)):
                lo, hi = max(0, bad - wide), min(len(tokens), bad + wide + 1)
                if spans and lo <= spans[-1][1]: spans[-1][1] = hi
                else: spans.append([lo, hi])
            for lo, hi in spans: out += tokens[i:lo] + cheapest(data, where[lo], where[hi], lc, dc); i = hi
            block[3], at = out + tokens[i:], where[-1]
        new = stream[:2] + write_blocks(blocks) + zlib.adler32(data).to_bytes(4, 'big')
        if zlib.decompress(new) != data: raise ValueError('the edited stream does not unpack to the new bytes')
        if len(new) <= limit: return new
    raise ValueError('too long')


# --- Putting new contents into an entry -------------------------------------------------------------

def store(read, e, data, known=None):
    """Patches [(offset, bytes)] that give an entry new contents without moving anything else."""
    old = read(e['off'], e['stored']); new = None
    if not e['alone']: raise Stop('entry %03d shares its bytes with another entry' % (e['index'] + 1))
    if not e['flags'] & 1: new = data if len(data) == e['stored'] else None
    else:
        for pack in (lambda: repair(old, data, e['slot'], known), lambda: zlib.compress(data, 9)):
            try: new = pack()
            except (ValueError, IndexError, zlib.error): continue
            if len(new) <= e['slot']: break
            new = None
    if new is None: raise Stop('the changed data does not fit in the room entry %03d has (%d bytes)' % (e['index'] + 1, e['slot']))
    patches = [(e['off'], new + bytes(max(0, e['stored'] - len(new))))]
    if len(new) != e['stored']:             # stored size, and unpacked size minus stored size
        for (at, w), value in ((e['stored_at'], len(new)), (e['diff_at'], len(data) - len(new))):
            if not 0 <= value < 1 << (8 * w - 1): raise Stop('a new size does not fit its directory field')
            patches.append((at, value.to_bytes(w, 'little')))
    return patches


def rewrite(read, chain, data, known=None):
    """New contents for the innermost entry, carried outwards. Gives the parts of the file that
    really change as [(file offset, old bytes, new bytes)], close ones joined."""
    for e, box in reversed(chain):
        patches = store(read if box is None else reader(box), e, data, known); known = None
        if box is not None:
            box = bytearray(box)
            for at, b in patches: box[at:at + len(b)] = b
            data = bytes(box)
    out = []
    for at, new in sorted(patches):
        old = read(at, len(new)); diff = [i for i in range(len(new)) if old[i] != new[i]]
        while diff:
            n = next((k for k in range(1, len(diff)) if diff[k] - diff[k - 1] > 16), len(diff))
            out.append((at + diff[0], old[diff[0]:diff[n - 1] + 1], new[diff[0]:diff[n - 1] + 1])); diff = diff[n:]
    return out


def locate(read, size):
    """(path, chain, movie) of the score bar movie: the usual place first, then anywhere. Without it:
    (None, a line saying what is at the usual place, None)."""
    try:
        chain, movie = follow(read, size, GUESS)
        if sha(movie) in (BEFORE, AFTER): return GUESS, chain, movie
        seen = 'entries 006 -> 014 -> 066 hold %d bytes, SHA-256 %s, starting %s' % (len(movie), sha(movie), movie[:16].hex())
    except (ValueError, IndexError, zlib.error) as x:
        seen = 'there is nothing at entries 006 -> 014 -> 066 (%s)' % (x or type(x).__name__)
    for path in search(read, size):
        return (path,) + follow(read, size, path)
    return None, seen, None


def run(argv):
    flags = {a for a in argv if a.startswith('--')}; paths = [a for a in argv if not a.startswith('--')]
    if len(paths) != 1 or flags - {'--check', '--undo', '--force'}:
        print(__doc__); return 3
    path, check, undo = os.path.abspath(paths[0]), '--check' in flags, '--undo' in flags
    if not check and '--force' not in flags and 'rpcs3' in path.lower():
        print('refused: %s is inside an RPCS3 folder. Work on a copy, or add --force.' % path); return 3
    with open(path, 'rb' if check else 'r+b') as f:
        def read(off, count): f.seek(off); return f.read(count)
        size = os.fstat(f.fileno()).st_size
        if read(0, 4) == b'NPD\0':
            print('unknown: this is the encrypted .edat. Give the decrypted copy (.edat.dec) or the plain qkl_patch.ast.'); return 2
        try: where, chain, movie = locate(read, size)
        except ValueError as x: where, chain, movie = None, 'the file is not a BGFA archive (%s)' % x, None
        if where is None:
            print('unknown: the CFBR V21 score bar movie is not in this file; %s. Nothing changed.' % chain); return 2
        fixed = sha(movie) == AFTER; plain = not any(e['flags'] & 1 for e, _ in chain[:-1])
        print('score bar movie: entries %s; %d bytes; %s%s' % (' -> '.join('%03d' % (i + 1) for i in where), len(movie),
              ', '.join('level %d %s' % (n + 1, 'zlib, %d bytes' % e['stored'] if e['flags'] & 1 else 'not packed') for n, (e, _) in enumerate(chain)),
              '; at file offset 0x%X' % sum(e['off'] for e, _ in chain) if plain else ''))
        if check or fixed != undo:
            print(('fixed' if fixed else 'needs the fix') if check else 'already fixed: nothing to do' if fixed else 'not fixed: nothing to undo')
            return 0 if fixed or not check else 1
        new = edit(movie, undo)
        if sha(new) != (BEFORE if undo else AFTER): raise Stop('the edit did not give the expected movie')
        runs = rewrite(read, chain, new, V21_TOKENS if undo else None)
        for at, old, b in runs: f.seek(at); f.write(b)
        f.flush()
        try:
            chain, movie = follow(read, size, where); e, box = chain[-1]
            packed = sha((read if box is None else reader(box))(e['off'], e['stored']))
            good = movie == new and os.fstat(f.fileno()).st_size == size
        except (ValueError, IndexError, zlib.error): good = False
        if not good:                        # should never happen: put everything back
            for at, old, b in runs: f.seek(at); f.write(old)
            raise Stop('the file did not read back right, so the old bytes were put back')
    done = 'fixed' if not undo else 'original restored, byte for byte' if packed in (V21_PACKED, BEFORE) else 'original movie restored, packed differently than before'
    print('%s: %d bytes differ, in %d stretch%s of the file; file size unchanged' % (
        done, sum(x != y for _, o, b in runs for x, y in zip(o, b)), len(runs), 'es' * (len(runs) != 1)))
    for at, old, b in runs: print('  file offset 0x%X..0x%X, %d bytes written' % (at, at + len(b) - 1, len(b)))
    return 0


def main(argv):
    try: return run(argv)
    except Stop as x: print('stopped, nothing changed: %s' % x)
    except OSError as x: print('stopped, nothing changed: %s' % x)
    return 3


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
