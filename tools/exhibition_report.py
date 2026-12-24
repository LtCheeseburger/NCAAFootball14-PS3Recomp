"""Summarize exhibition progress from run_game logs. Stalls stay separate from FPS."""
import argparse
import csv
import json
import math
import re
import statistics
from pathlib import Path


def summarize(prefix, elapsed=None):
    def read(ext):
        return Path(str(prefix)+ext).read_text(encoding='utf8',errors='replace')
    err, out = read('.err'),read('.out')
    with Path(str(prefix)+'.csv').open(newline='') as file:
        rows = list(csv.DictReader(file))
    if rows and any(x in ('',None) for x in rows[-1].values()):
        rows.pop()
    anchors = re.findall(r'KEY_AFTER: frame with (\d+) draws at (\d+)',err)
    anchor = int(anchors[0][1]) if anchors else None
    parks = [(int(ms),how) for ms,how in re.findall(r'\[park\] io=\w+ held (\d+) ms, (released|abandoned)',err)]
    presses = re.findall(r'PAD_SCRIPT t=([+]?[0-9.]+)s press',out)
    relative = [int(float(t)) for t in presses if t.startswith('+')]
    resync = re.findall(r'FIFO resync \(([^)]+)\)',err)
    presented = [int(v) for v in re.findall(r'\[PRESENTS\].*?presented=(\d+)',err)]
    frames = []
    for x,y in zip(rows,rows[1:]):
        gap = float(y['t'])-float(x['t'])
        if gap < 0:
            raise ValueError('Non-monotonic frame clock')
        frames.append((gap,int(y['flips']),int(y['draws']),float(y['hold']),float(y['vtx'])))
    measured = sum(r[0] for r in frames)/1000
    report = dict(anchor_flip=anchor, relative_presses=relative,press_count=len(presses),
                  resyncs=resync,long_parks=len(parks),longest_park_ms=max((p[0] for p in parks),default=0),
                  parks_abandoned=sum(p[1]=='abandoned' for p in parks),timeout_messages=err.count('gave up after'),
                  logged_presented=max(presented,default=0),
                  last_complete_flip=int(rows[-1]['flips']) if rows else None,
                  logged_seconds=round(measured,3),
                  max_gap_ms=round(max((r[0] for r in frames),default=0),3),
                  bands={})
    if elapsed is not None:
        # Includes startup and shutdown. Never attribute all missing time to a single stall.
        report['unobserved_seconds']=round(elapsed-measured,3)
    if anchor is None:
        report['status']='invalid: relative presses without a draw anchor' if relative else 'no draw anchor'
        return report
    report['status']='relative sequence incomplete' if relative != [600,4100,5600,7100] else 'relative presses recorded'
    for label,lo,hi in [('pre-anchor',0,anchor),('early',anchor,anchor+4100),
                        ('middle',anchor+4100,anchor+7100),('late',anchor+7100,math.inf)]:
        section = [r for r in frames if lo<=r[1]<hi]
        if not section:
            continue
        total = sum(r[0] for r in section)
        report['bands'][label] = dict(frames=len(section),seconds=round(total/1000,2),
            fps=round(1000*len(section)/total,2) if total else None,
            p95_ms=round(sorted(r[0] for r in section)[math.ceil(.95*len(section))-1],2),
            mean_draws=round(statistics.mean(r[2] for r in section)),
            mean_hold_ms=round(statistics.mean(r[3] for r in section),3),
            mean_vertex_ms=round(statistics.mean(r[4] for r in section),3))
    return report


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('prefix',type=Path)
    parser.add_argument('--elapsed',type=float,help='total runtime in seconds')
    args=parser.parse_args()
    print(json.dumps(summarize(args.prefix,args.elapsed),indent=2))
