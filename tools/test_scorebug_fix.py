"""tools/scorebug_fix.py: the 30-byte score bar fix inside nested BGFA archives. Made-up archives and a
made-up movie; no game files needed."""
import contextlib, io, os, random, struct, sys, tempfile, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scorebug_fix as tool


def archive(items, spare=0):
    """A BGFA archive of (bytes, packed?) entries, each on an 8-byte boundary with `spare` bytes after it."""
    at, body, records = 64 + 4 + 21 * len(items), b'', b''
    for n, (data, packed) in enumerate(items):
        body += bytes(-(at + len(body)) % 8); stored = zlib.compress(data, 9) if packed else data
        records += struct.pack('<BQIII', 16 | packed, n, at + len(body), len(stored), len(data) - len(stored))
        body += stored + bytes(spare)
    head = b'BGFA1.05' + struct.pack('<IIQQ', len(items) + 1, len(items), 64, 4 + len(records)) + bytes([0, 0, 8, 4, 4, 4, 0, 0])
    return head + struct.pack('<II', 1, 0) + bytes(16) + b'TAG0' + records + body


def run(*args):
    with contextlib.redirect_stdout(io.StringIO()) as out: code = tool.main(list(args))
    return code, out.getvalue()


def differ(a, b):
    return [i for i in range(max(len(a), len(b))) if a[i:i + 1] != b[i:i + 1]]


# A movie that packs like real data: repeats with small changes, and every byte value somewhere.
r = random.Random(14); piece = r.randbytes(700); movie = b''
while len(movie) < 0xD000: movie += piece[r.randrange(600):][:r.randrange(4, 90)] + r.randbytes(r.randrange(6))
movie = tool.edit(tool.edit(movie[:0xD000]), undo=True)           # the original 30 bytes in their places
tool.BEFORE, tool.AFTER, tool.SIZE, tool.V21_TOKENS = tool.sha(movie), tool.sha(tool.edit(movie)), len(movie), {}
assert len(differ(movie, tool.edit(movie))) == 30 and tool.edit(tool.edit(movie), undo=True) == movie

# Deflate: reading the tokens and writing them again gives the same stream, bit for bit.
for data, level in ((movie, 9), (movie, 1), (b'hello hello hello', 9), (bytes(5000), 6)):
    s = zlib.compress(data, level)
    assert s[:2] + tool.write_blocks(tool.read_blocks(s)) + s[-4:] == s
s = zlib.compress(movie, 9); fixed = tool.repair(s, tool.edit(movie), 1 << 30)
assert zlib.decompress(fixed) == tool.edit(movie) and abs(len(fixed) - len(s)) < 200
known, at = {}, 0                           # back again: the same movie, and with the old tokens the same stream
for block in tool.read_blocks(s): known[at] = block[3]; at += sum(map(tool.size, block[3]))
assert zlib.decompress(tool.repair(fixed, movie, 1 << 30)) == movie and tool.repair(fixed, movie, 1 << 30, known) == s
try: shorter = tool.repair(s, tool.edit(movie), len(fixed) - 1)   # less room: more tokens are done again
except ValueError: shorter = None
assert shorter is None or len(shorter) < len(fixed) and zlib.decompress(shorter) == tool.edit(movie)
for bad in (lambda: tool.repair(s, tool.edit(movie), 100), lambda: tool.repair(s, movie[1:], 1 << 30),
            lambda: tool.read_blocks(zlib.compress(movie, 0))):
    try: bad(); assert False
    except ValueError: pass

other = movie[:3000]
with tempfile.TemporaryDirectory() as t:
    def nest(packed, spare, middle=False, m=movie):
        inner = archive([(other, packed), (m, packed), (other[:999], packed)], spare)
        return archive([(other, 0), (archive([(other, 1), (inner, middle)], spare if middle else 0), 0), (other, 1)])

    # Nothing packed: exactly the 30 bytes change, and --undo gives the same file back.
    p = os.path.join(t, 'plain.ast'); before = nest(0, 0); open(p, 'wb').write(before)
    assert run(p, '--check')[0] == 1 and open(p, 'rb').read() == before
    code, out = run(p); after = open(p, 'rb').read()
    assert code == 0 and len(differ(before, after)) == 30 and len(after) == len(before), out
    assert run(p, '--check')[0] == 0 and run(p)[0] == 0 and open(p, 'rb').read() == after
    assert run(p, '--undo')[0] == 0 and open(p, 'rb').read() == before and run(p, '--undo')[0] == 0

    # The movie packed, with a little room after it; then the archive around it packed as well.
    for name, middle in (('packed.ast', False), ('packed_twice.ast', True)):
        p = os.path.join(t, name); before = nest(1, 40, middle); open(p, 'wb').write(before)
        code, out = run(p); after = open(p, 'rb').read()
        assert code == 0 and len(after) == len(before) and after != before, out
        assert run(p, '--check')[0] == 0 and run(p, '--undo')[0] == 0 and run(p, '--check')[0] == 1
        if not middle:                      # only the movie's own slot and its two size fields may differ
            size = len(before); read = tool.reader(after); chain, got = tool.follow(read, size, (1, 1, 1))
            assert got == tool.edit(movie)
            e = chain[-1][0]; base = chain[0][0]['off'] + chain[1][0]['off']
            allowed = set(range(base + e['off'], base + e['off'] + e['slot']))
            for at, w in (e['stored_at'], e['diff_at']): allowed |= set(range(base + at, base + at + w))
            assert set(differ(before, after)) <= allowed

    # No room: a movie of one repeated byte packs to almost nothing, and the fix cannot fit. Nothing changes.
    flat = b'\xff' * 0xD000; tool.BEFORE, tool.AFTER = tool.sha(flat), tool.sha(tool.edit(flat))
    p = os.path.join(t, 'tight.ast'); before = nest(1, 0, m=flat); open(p, 'wb').write(before)
    code, out = run(p)
    assert code == 3 and 'does not fit' in out and open(p, 'rb').read() == before, out
    tool.BEFORE, tool.AFTER = tool.sha(movie), tool.sha(tool.edit(movie))

    # Not the movie, not an archive, the encrypted file: reported, never written.
    for name, data in (('other.ast', nest(1, 0, m=movie[::-1])), ('junk.ast', other), ('enc.edat', b'NPD\0' + other)):
        p = os.path.join(t, name); open(p, 'wb').write(data)
        for args in ((p, '--check'), (p,), (p, '--undo')):
            code, out = run(*args)
            assert code == 2 and out.startswith('unknown') and open(p, 'rb').read() == data, out

    # A file inside an RPCS3 folder is only written with --force.
    os.mkdir(os.path.join(t, 'RPCS3-test')); p = os.path.join(t, 'RPCS3-test', 'q.ast'); before = nest(0, 0); open(p, 'wb').write(before)
    assert run(p)[0] == 3 and run(p, '--undo')[0] == 3 and open(p, 'rb').read() == before and run(p, '--check')[0] == 1
    assert run(p, '--force')[0] == 0 and run(p, '--check')[0] == 0
print('ok')
