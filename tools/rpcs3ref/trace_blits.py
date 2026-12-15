"""Trace NV3062 destination writes and scaled-image NV3089 launches in RRC v6."""
import sys
import rrc


def trace(cap):
    _, regs = rrc.split_state(cap)
    regs = list(regs)
    remaining = 0
    last = {}
    for index, (header, value, *_) in enumerate(cap['cmds']):
        if not remaining:
            remaining = (header >> 18) & 2047
            method = header & 0xfffc
            step = 0 if header & 0x40000000 else 4
            if not remaining:
                continue
        regs[method // 4] = value
        last[method] = index
        if method in (0xc40c, 0xe40c):
            base = method & 0xe000
            if regs[(base + 0x314)//4]:
                src = regs[(base + 0x408)//4]
                writes = ' '.join(f'{m:04x}={regs[m//4]:08x}@{last.get(m, "initial")}'
                                  for m in (0x430c, 0x630c))
                print(f'{index} size={regs[(base+0x314)//4]:08x} src={src:08x} pitch={regs[(base+0x404)//4]&65535} dstpitch={regs[0x6304//4]>>16} {writes}')
        method += step
        remaining -= 1
    if remaining:
        raise ValueError('incomplete packet')


if __name__ == '__main__':
    trace(rrc.load(sys.argv[1]))
