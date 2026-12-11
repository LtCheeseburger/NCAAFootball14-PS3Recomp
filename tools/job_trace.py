"""Summarise EA job-record activity from a run log with
PPU_WWATCH=0x198FC000 PPU_WWATCH_LEN=0x1100 PPU_WWATCH_OFF=18 (binary per record) and
SPU_ATOM_RANGE=198FC000-198FD100 (SPU release/claim/complete atomics), plus the
watchdog's NCAA_WD_STACK job dump. Usage: python tools/job_trace.py <run.log.err>"""
import re, sys, collections

binof, last, stuck = {}, [], None
rel, comp = collections.Counter(), collections.Counter()
for line in open(sys.argv[1], errors='replace'):
    m = re.match(r'\[ww\] 0x([0-9A-F]+) <- 0x([0-9A-F]+)', line)
    if m:
        binof[int(m.group(1), 16) & ~0x7F] = int(m.group(2), 16)
        continue
    m = re.match(r'\[atom-range\] t=(\d+) spu=(\d) cmd=0x\w+ pc=0x(\w+) ea=0x(\w+):(.*)', line)
    if m:
        ea = int(m.group(4), 16); d = m.group(5); b = binof.get(ea, 0)
        if '+00:' in d: comp[hex(b)] += 1
        if '+20:00000001->00000000' in d: rel[hex(b)] += 1
        last.append((int(m.group(1)), m.group(2), m.group(3), hex(ea), hex(b), d.strip()[:70]))
        continue
    m = re.search(r'\*\(r25\+4\)=(\w+)', line)
    if m: stuck = m.group(1)
print('stuck record', stuck, 'binary', hex(binof.get(int(stuck, 16), 0)) if stuck else '-')
print('completions by binary', comp.most_common(8))
print('releases by binary', rel.most_common(8))
print('last atom t', last[-1][0] if last else None)
for e in last[-16:]:
    print('  ', e)
