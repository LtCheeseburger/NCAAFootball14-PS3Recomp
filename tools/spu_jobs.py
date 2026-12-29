"""Which SPU jobs ran, for how long, and how long the game's queue took from one to the next.

    python -I tools/spu_jobs.py <file> [--program 0194A6A0] [--burst 10] [--from <s>] [--top 15]

<file> is what the game wrote with NCAA_SPU_JOBS=<file> (game/spu_idle.c). With --program it looks at the bursts of that job: runs
of at least --burst of them that each start within 3 ms of the last one's end. When the match was played with NCAA_SPU_IDLE=ab, the
two ways to wait are shown side by side: "polls" are the turns in which no worker sleeps.
"""
import argparse, collections, struct


def read(path):
    d = open(path, 'rb').read(); hz = struct.unpack_from('<q', d, 0)[0]
    rows = [r for r in struct.iter_unpack('<qqIIHHI', d[8:8 + (len(d) - 8) // 32 * 32])]
    t0 = min(r[0] for r in rows)
    # start and end in ms, program, record, queue, worker, polls
    return hz, t0, sorted(((r[0] - t0) * 1e3 / hz, (r[1] - t0) * 1e3 / hz, *r[2:]) for r in rows)


def bursts(rows, least, gap=3.0):
    out, cur = [], []
    for r in rows:
        if cur and r[0] - cur[-1][1] > gap: out.append(cur); cur = []
        cur.append(r)
    if cur: out.append(cur)
    return [b for b in out if len(b) >= least]


def median(v): v = sorted(v); return v[len(v) // 2] if v else 0.0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('file'); ap.add_argument('--program'); ap.add_argument('--burst', type=int, default=10)
    ap.add_argument('--from', dest='start', type=float, default=0); ap.add_argument('--top', type=int, default=15)
    a = ap.parse_args(); hz, t0, rows = read(a.file); rows = [r for r in rows if r[0] >= a.start * 1000]
    if not rows: raise SystemExit('no jobs in the file')
    span = (rows[-1][1] - rows[0][0]) / 1000
    print(f'{len(rows)} jobs in {span:.0f} s; {len({r[5] for r in rows})} workers; first job at counter {t0 * 1e3 / hz:.1f} ms')
    if not a.program:
        by = collections.defaultdict(list)
        for r in rows: by[r[4], r[2]].append(r[1] - r[0])
        print('queue program     jobs  total s  median us  slowest 5% us')
        for (q, p), v in sorted(by.items(), key=lambda x: -sum(x[1]))[:a.top]:
            print(f'{q:5} {p:08X} {len(v):8} {sum(v) / 1000:8.1f} {median(v) * 1000:10.0f} {sorted(v)[int(.95 * len(v))] * 1000:14.0f}')
        return
    p = int(a.program, 16); B = bursts([r for r in rows if r[2] == p], a.burst)
    print(f'{len(B)} bursts of {a.program}')
    for polls in (0, 1):
        b = [x for x in B if x[0][6] == x[-1][6] == polls]
        if not b: continue
        n = sum(len(x) for x in b); whole = sum(x[-1][1] - x[0][0] for x in b); run = sum(r[1] - r[0] for x in b for r in x)
        gaps = [s[0] - r[1] for x in b for r, s in zip(x, x[1:])]
        print(f'  {"polls " if polls else "sleeps"}: {len(b)} bursts, {n} jobs, {whole / n * 1000:.0f} us a job from start to start, of it {run / n * 1000:.0f} running; '
              f'gap median {median(gaps) * 1000:.0f} us, slowest 5% {sorted(gaps)[int(.95 * len(gaps))] * 1000:.0f} us; longest burst {max(x[-1][1] - x[0][0] for x in b):.0f} ms')


if __name__ == '__main__':
    main()
