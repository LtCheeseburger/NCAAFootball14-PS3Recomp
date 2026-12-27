"""Merge the pipeline lists of several runs into tools/pipelines.txt.

  python tools/pipeline_list.py <pipelines.txt or a shader cache folder> ... [--programs disc_programs.bin] [--out tools/pipelines.txt]

A run writes what it needed to <shader cache>/pipelines.txt (external/ps3recomp/libs/video/rsx_d3d12_pipelines.h).
The merged list comes with the release: the game builds those pipelines during the intro and the menus, so a scene
that is shown for the first time does not stop for them. It holds hashes and drawing state, no game code. Pipelines
that more runs needed come first. --programs (written by game/shader_programs.cpp) leaves out the ones whose programs
are not on the disc: another PC could not build them ahead of time.
"""
import collections, os, struct, sys


def disc_hashes(path):
    """The renderer's hashes of the programs in disc_programs.bin: FNV-1a, for fragment programs without constants."""
    d = open(path, 'rb').read()
    if d[:8] != b'NCAAPRG1': raise SystemExit(f'{path}: not a disc_programs.bin')
    n, = struct.unpack_from('<I', d, 24); at = 32; out = (set(), set())
    for _ in range(n):
        kind, size = struct.unpack_from('<II', d, at); code = d[at + 8:at + 8 + size]; at += 8 + size
        if kind:
            kept, q = b'', 0
            while q < size:
                w = struct.unpack_from('>4I', code, q); kept += code[q:q + 16]
                q += 32 if any((v >> 16 & 3) == 2 for v in w[1:]) else 16
            code = kept
        h = 2166136261
        for b in code: h = (h ^ b) * 16777619 & 0xffffffff
        out[kind].add('%08x' % h)
    return out


def main():
    a = sys.argv[1:]; opt = {'--out': 'tools/pipelines.txt', '--programs': None}
    for k in opt:
        if k in a: i = a.index(k); opt[k] = a[i + 1]; del a[i:i + 2]
    if not a: raise SystemExit(__doc__)
    runs, order, lines = collections.Counter(), {}, {}
    for p in a:
        p = os.path.join(p, 'pipelines.txt') if os.path.isdir(p) else p
        keys = [' '.join(l.split()) for l in open(p) if l.strip() and l[0] != '#']
        for i, k in enumerate(dict.fromkeys(keys)):
            runs[k] += 1; order.setdefault(k, len(order)); lines[k] = k
    keys = sorted(lines, key=lambda k: (-runs[k], order[k])); left = 0
    if opt['--programs']:
        vs, fs = disc_hashes(opt['--programs']); n = len(keys)
        keys = [k for k in keys if k.split()[0] in vs and k.split()[1] in fs]; left = n - len(keys)
    with open(opt['--out'], 'w', newline='\n') as f:
        f.write('# Pipelines NCAA Football 14 needs: numbers only (tools/pipeline_list.py makes this file).\n'
                '# vs fs zs blend rtfmt ctrl cull cube zb_scale zb_bias nrt cmask gamma expand shadow unnorm [w,h,d ...]\n')
        f.write(''.join(k + '\n' for k in keys))
    print(f'{len(a)} lists, {len(keys)} pipelines, {left} left out (programs not on the disc)')


if __name__ == '__main__': main()
