"""Read and write RPCS3 RSX frame captures (.rrc / .rrc.gz, format version 6).

The layout follows RPCS3's frame_capture_data and its utils::serial encoding
(rpcs3/Emu/RSX/Capture/rsx_replay.h, Utils/rsx_serde.hpp, util/serialization.hpp):

  u32 magic 'RRC\\0', u32 version (6), u32 little-endian flag (1)
  tile_map            vle n, n x (tile_state[432 bytes], u64 id)
  memory_map          vle n, n x (offset u32, location u32, data_id u64, u64 id)
  memory_data_map     vle n, n x (vle len, bytes, u64 id)
  display_buffers_map vle n, n x (8 x {w,h,pitch,offset u32}, count u32, u64 id)
  replay_commands     vle n, n x (header u32, value u32, vle m, m x u64 mem id,
                                  u64 tile id, u64 display id)
  rsx_state           transform_program, registers (raw u32 arrays, no length)

Everything is little-endian; RSX method words are stored as host u32.

  python rrc.py <file>                          summary
  python rrc.py fill <ours.rrc> <rpcs3.rrc[.gz]> <out.rrc[.gz]>
      registers the recomp never set (ours.rrc.written, from rsx_rrc.c) take
      their value from a capture RPCS3 made of the same title, where they
      still hold RPCS3's reset values; the replay rejects some zeros (front
      face, for one).
"""
import gzip, struct, sys

TILE_STATE = 15 * 16 + 8 * 24
DISPLAY_STATE = 8 * 16 + 4
REG_COUNT = 0x10000 // 4
TRANSFORM_PROGRAM_WORDS = 544 * 4


class Reader:
    def __init__(self, b): self.b, self.p = b, 0
    def raw(self, n):
        v = self.b[self.p:self.p + n]; self.p += n
        if len(v) != n: raise EOFError('truncated at %d' % self.p)
        return v
    def u32(self): return struct.unpack('<I', self.raw(4))[0]
    def u64(self): return struct.unpack('<Q', self.raw(8))[0]
    def vle(self):
        r = s = 0
        while True:
            c = self.raw(1)[0]; r |= (c & 0x7f) << s; s += 7
            if not c & 0x80: return r


class Writer:
    def __init__(self): self.out = bytearray()
    def raw(self, b): self.out += b
    def u32(self, v): self.out += struct.pack('<I', v & 0xffffffff)
    def u64(self, v): self.out += struct.pack('<Q', v)
    def vle(self, v):
        while True:
            c = v & 0x7f; v >>= 7
            self.out.append(c | (0x80 if v else 0))
            if not v: return


def load(path):
    data = open(path, 'rb').read()
    if data[:2] == b'\x1f\x8b': data = gzip.decompress(data)
    r = Reader(data)
    magic, ver, le = r.u32(), r.u32(), r.u32()
    assert magic == 0x00435252 and ver == 6 and le == 1, (hex(magic), ver, le)
    cap = {'tiles': [], 'mem': [], 'data': [], 'display': [], 'cmds': []}
    for _ in range(r.vle()): cap['tiles'].append((r.raw(TILE_STATE), r.u64()))
    for _ in range(r.vle()): cap['mem'].append((r.u32(), r.u32(), r.u64(), r.u64()))
    for _ in range(r.vle()):
        n = r.vle(); cap['data'].append((r.raw(n), r.u64()))
    for _ in range(r.vle()): cap['display'].append((r.raw(DISPLAY_STATE), r.u64()))
    for _ in range(r.vle()):
        hdr, val = r.u32(), r.u32()
        mems = [r.u64() for _ in range(r.vle())]
        cap['cmds'].append((hdr, val, mems, r.u64(), r.u64()))
    cap['rest'] = data[r.p:]
    return cap


def save(cap, path, transform_program, registers):
    """transform_program: TRANSFORM_PROGRAM_WORDS u32s, registers: REG_COUNT u32s."""
    w = Writer()
    w.u32(0x00435252); w.u32(6); w.u32(1)
    for name, fn in (('tiles', lambda e: (w.raw(e[0]), w.u64(e[1]))),
                     ('mem', lambda e: (w.u32(e[0]), w.u32(e[1]), w.u64(e[2]), w.u64(e[3]))),
                     ('data', lambda e: (w.vle(len(e[0])), w.raw(e[0]), w.u64(e[1]))),
                     ('display', lambda e: (w.raw(e[0]), w.u64(e[1])))):
        w.vle(len(cap[name]))
        for e in cap[name]: fn(e)
    w.vle(len(cap['cmds']))
    for hdr, val, mems, tile, disp in cap['cmds']:
        w.u32(hdr); w.u32(val); w.vle(len(mems))
        for m in mems: w.u64(m)
        w.u64(tile); w.u64(disp)
    w.raw(struct.pack('<%dI' % len(transform_program), *transform_program))
    w.raw(struct.pack('<%dI' % len(registers), *registers))
    open(path, 'wb').write(gzip.compress(bytes(w.out)) if path.endswith('.gz') else bytes(w.out))


def split_state(cap):
    n = TRANSFORM_PROGRAM_WORDS
    words = struct.unpack('<%dI' % (n + REG_COUNT), cap['rest'])
    return list(words[:n]), list(words[n:])


def fill(ours_path, ref_path, out_path):
    ours, ref = load(ours_path), load(ref_path)
    written = open(ours_path + '.written', 'rb').read()
    tp, regs = split_state(ours)
    _, ref_regs = split_state(ref)
    n = 0
    for i in range(REG_COUNT):
        if not (written[i >> 3] >> (i & 7)) & 1 and regs[i] != ref_regs[i]:
            regs[i] = ref_regs[i]; n += 1
    # The title leaves texture units enabled as null textures its shaders never
    # sample: offset 0xFFFFFFFF, format byte 0, dimension 0, 0x0 image. Hardware ignores
    # them; RPCS3 resolves them and stops (rsx::get_address 0x7fffffff: Local
    # RSX offset out of range; unimplemented block size for format 0; bad
    # texture_dimension). Make each a valid 2D 1x1 A8R8G8B8 texture at offset 0.
    bases = [0x1A00 + u * 0x20 for u in range(16)] + [0x0900 + u * 0x20 for u in range(4)]
    tex_offsets = set(bases)
    tex_formats = {b + 4 for b in bases}
    tex_rects = {b + 0x18 for b in bases}
    def fix(reg, val):
        if reg in tex_offsets and val == 0xFFFFFFFF: return 0
        if reg in tex_formats and (not (val >> 8) & 0xFF or not (val >> 4) & 0xF): return 0x29 | (0x85 << 8) | (1 << 16)
        if reg in tex_rects and (not val >> 16 or not val & 0xFFFF): return 0x00010001
        return val
    nulls = 0
    for off in tex_offsets | tex_formats | tex_rects:
        v = fix(off, regs[off >> 2])
        if v != regs[off >> 2]: regs[off >> 2] = v; nulls += 1
    cmds, count = [], 0
    for hdr, val, mems, tile, disp in ours['cmds']:
        if count == 0:
            count = (hdr >> 18) & 0x7FF; reg = hdr & 0xFFFC; step = 0 if hdr & 0x40000000 else 4
        elif count: reg += step
        if count:
            v2 = fix(reg, val)
            if v2 != val: val = v2; nulls += 1
        if count: count -= 1
        cmds.append((hdr, val, mems, tile, disp))
    ours['cmds'] = cmds
    # The stream has no flip command and RPCS3 presents display buffer 1 whatever
    # the frame drew into, so half of all captures replayed as a black window.
    # Put the buffer this frame rendered (last colour offset, 0x0210) at index 1.
    for i, (state, did) in enumerate(ours['display']):
        bufs = [state[16 * k:16 * k + 16] for k in range(8)]
        offs = [struct.unpack('<I', b[12:])[0] for b in bufs]
        drawn = [v for h, v, *_ in cmds if h & 0xFFFC == 0x0210 and v and v in offs]
        if drawn and offs.index(drawn[-1]) != 1:
            k = offs.index(drawn[-1]); bufs[k], bufs[1] = bufs[1], bufs[k]
            ours['display'][i] = (b''.join(bufs) + state[128:], did)
    save(ours, out_path, tp, regs)
    print('filled %d unwritten registers, fixed %d null-texture values -> %s' % (n, nulls, out_path))


if __name__ == '__main__':
    if sys.argv[1] == 'fill':
        fill(*sys.argv[2:5]); sys.exit(0)
    c = load(sys.argv[1])
    print('tiles %d  mem blocks %d  data blocks %d (%.1f MB)  display %d  cmds %d  rest %d bytes'
          % (len(c['tiles']), len(c['mem']), len(c['data']), sum(len(d) for d, _ in c['data']) / 1e6,
             len(c['display']), len(c['cmds']), len(c['rest'])))
    print('rest / 4 =', len(c['rest']) / 4, ' expected program+regs =', TRANSFORM_PROGRAM_WORDS + REG_COUNT)
    for hdr, val, mems, tile, disp in c['cmds'][:12]:
        print('  hdr %08x (method %04x count %d)  val %08x  mem %s  tile %d disp %d'
              % (hdr, hdr & 0xfffc, (hdr >> 18) & 0x7ff, val, mems, tile, disp))
