"""List the draws in an .rrc with chosen registers' values at each draw.

    python rrc_draws.py <capture.rrc> [reg,reg,...]   (hex byte offsets)

Draws are SET_BEGIN_END with a non-zero primitive; each row gives its index
within its colour target (SURFACE_COLOR_AOFFSET 0x0210) so it lines up with
RenderDoc's per-pass draw numbering.
"""
import sys
from collections import Counter, defaultdict
import rrc

cap = rrc.load(sys.argv[1])
regs_shown = [int(x, 16) for x in (sys.argv[2] if len(sys.argv) > 2 else '183c,144c,1450,1d88').split(',')]
_, regs = rrc.split_state(cap)
R = list(regs)
count = 0
per_rt = defaultdict(int)
rows = []
for hdr, val, mems, tile, disp in cap['cmds']:
    if count == 0:
        count = (hdr >> 18) & 0x7FF
        reg = hdr & 0xFFFC; step = 0 if hdr & 0x40000000 else 4
        if not count: continue
    else:
        reg += step
    R[reg >> 2] = val
    count -= 1
    if reg == 0x1808 and val:
        rt = R[0x210 >> 2]
        rows.append((rt, per_rt[rt], val, [R[r >> 2] for r in regs_shown]))
        per_rt[rt] += 1
for rt, k, prim, vals in rows:
    print('rt %08x draw %3d prim %d  ' % (rt, k, prim) + '  '.join('%04x=%08x' % (r, v) for r, v in zip(regs_shown, vals)))
