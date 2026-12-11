"""Phase 0 inventory: hash/identify EBOOTs, parse PARAM.SFO, map .ast vs .ast.og. Read-only."""
import sys, os, struct, hashlib, json
DISC = os.environ.get("NCAA14_DISC", r"path\to\dev_hdd0\disc\BLUS31159")
GAME = os.environ.get("NCAA14_GAME", r"path\to\dev_hdd0\game\BLUS31159")

def sha(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for c in iter(lambda: f.read(1 << 20), b''): h.update(c)
    return h.hexdigest()

def sfo(p):
    b = open(p, 'rb').read(); _, _, kt, dt, n = struct.unpack('<4sIIII', b[:20]); out = {}
    for i in range(n):
        ko, fmt, ln, mx, do = struct.unpack('<HHIII', b[20+i*16:36+i*16])
        k = b[kt+ko:b.index(b'\0', kt+ko)].decode(); v = b[dt+do:dt+do+ln]
        out[k] = struct.unpack('<I', v)[0] if fmt == 0x404 else v.rstrip(b'\0').decode(errors='replace')
    return out

def ident(p):
    b = open(p, 'rb').read(0x400)
    if b[:4] == b'SCE\0':
        ver, kt, ht, hl, dl = struct.unpack('>IHHIQ', b[4:24])
        return {'kind': 'SELF', 'key_rev': kt, 'header_type': ht, 'header_len': hl, 'data_len': dl}
    if b[:4] == b'\x7fELF':
        et, em = struct.unpack('>HH', b[16:20]); entry, phoff, shoff = struct.unpack('>QQQ', b[24:48])
        phnum, = struct.unpack('>H', b[56:58]); shnum, = struct.unpack('>H', b[60:62])
        return {'kind': 'ELF', 'os_abi': b[7], 'e_type': et, 'machine': em, 'entry': hex(entry), 'phnum': phnum, 'shnum': shnum}
    return {'kind': 'unknown', 'magic': b[:4].hex()}

def elf_segments(p):
    with open(p, 'rb') as f:
        h = f.read(64); phoff, = struct.unpack('>Q', h[32:40]); phnum, = struct.unpack('>H', h[56:58])
        f.seek(phoff); segs = []
        for i in range(phnum):
            t, fl, off, va, pa, fs, ms, al = struct.unpack('>IIQQQQQQ', f.read(56))
            segs.append(dict(type=hex(t), flags=fl, off=hex(off), vaddr=hex(va), filesz=fs, memsz=ms))
    return segs

res = {'sfo': {}, 'eboots': [], 'ast': [], 'other': []}
for tag, root in (('disc', os.path.join(DISC, 'PS3_GAME')), ('game', GAME)):
    res['sfo'][tag] = sfo(os.path.join(root, 'PARAM.SFO'))
eb = [os.path.join(DISC, r'PS3_GAME\USRDIR\EBOOT.BIN'), os.path.join(GAME, r'USRDIR\EBOOT.BIN'), os.path.join(GAME, r'USRDIR\EBOOT.BIN.bak-14600')]
for p in eb:
    d = {'path': p, 'size': os.path.getsize(p), 'sha256': sha(p), **ident(p)}
    if d['kind'] == 'ELF': d['segments'] = elf_segments(p)
    res['eboots'].append(d)
for tag, root in (('disc', DISC), ('game', GAME)):
    for dp, dn, fn in os.walk(root):
        for f in fn:
            low = f.lower(); p = os.path.join(dp, f)
            if low.endswith(('.ast', '.og', '.edat', '.bin', '.sprx', '.self')) and 'EBOOT' not in f:
                if (os.sep + 'DLC' + os.sep) in p and low.endswith('.edat'):
                    continue  # DLC counted separately
                res['ast'].append({'root': tag, 'rel': os.path.relpath(p, root), 'size': os.path.getsize(p), 'sha256': sha(p)})
dlc = {}
for dp, dn, fn in os.walk(os.path.join(GAME, 'USRDIR', 'DLC')):
    if fn: dlc[os.path.relpath(dp, GAME)] = (len(fn), sum(os.path.getsize(os.path.join(dp, f)) for f in fn))
res['dlc'] = dlc
json.dump(res, open(sys.argv[1], 'w'), indent=1)
