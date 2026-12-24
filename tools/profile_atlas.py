"""Cross-reference local CPU profiles and PS3_FTRACE records with the function atlas."""
import argparse
import collections
import json
import re
import sqlite3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
KINDS = {1:'syscall', 2:'sleep_run', 3:'spu_wait', 4:'spu_busy', 5:'acquire',
         6:'expired', 7:'drain', 8:'fifo_flip', 9:'requested_flip', 10:'present',
         11:'encode', 12:'gpu_wait', 13:'readback', 14:'gpu_execution', 15:'import'}


def profile(db, path):
    data = json.loads(path.read_text())
    if not data['symbols']:
        raise ValueError('A symbolized profile is required')
    symbols = {s:(mod,addr,name) for s,mod,addr,name in db.execute(
        'select symbol,module,addr,name from catalog')}
    rows = collections.defaultdict(collections.Counter)
    for sample in data['samples']:
        rows[str(sample['tid'])][sample['symbol']] += sample['count']
    threads = []
    guest = collections.Counter()
    for tid,seconds in sorted(data['cpu_seconds'].items(),key=lambda x:-x[1]):
        samples = rows[tid]
        for sym,count in samples.items():
            if sym in symbols:
                guest[sym] += count
        threads.append(dict(tid=tid,core_share=round(seconds/data['seconds'],4),
                            samples=sum(samples.values()),top=samples.most_common(8)))
    mapped = []
    for sym,count in guest.most_common():
        module,addr,name = symbols[sym]
        mapped.append(dict(module=module,addr=f'{addr:08X}',symbol=sym,name=name,
                           samples=count,threads=sum(sym in counts for counts in rows.values())))
    return dict(seconds=data['seconds'],rounds=data['rounds'],threads=threads,guest=mapped)


def parse_spans(stream):
    header = next(stream,'')
    fields = dict(re.findall(r'(\w+)=([0-9.]+)', header))
    if not header.startswith('# ps3_ftrace '):
        raise ValueError('Expected a PS3_FTRACE capture')
    start,end = float(fields['start_us']),float(fields['end_us'])
    totals = collections.defaultdict(lambda:[0,0.0,0.0,0])
    kinds = collections.Counter()
    names = {}
    for line in stream:
        if line.startswith('T '):
            parts = line.strip().split(maxsplit=2)
            if len(parts)==3:
                names[int(parts[1])] = parts[2]
            continue
        k,t,a,b,x,y = line.split()
        k,t,a,b = int(k),int(t),int(a,16),int(b,16)
        kinds[k] += 1
        left,right = max(start,float(x)),min(end,float(y))
        if right < left:
            continue
        if k not in (1,2,3,4,5,6,7,15):
            continue
        # Sleep runs merge several calls, and drain records can contain arbitrary payloads.
        key = (k,t,0 if k==2 else a,0 if k==7 else b)
        agg = totals[key]
        agg[0] += 1
        agg[1] += right-left
        agg[2] = max(agg[2],right-left)
        if k==2:
            agg[3] += a
    if sum(kinds.values()) != int(fields['spans']):
        raise ValueError('Incomplete trace file')
    return fields, names, kinds, totals


def timeline(db,path):
    with path.open(encoding='utf8',errors='replace') as stream:
        fields,names,kinds,totals = parse_spans(stream)
    groups = collections.defaultdict(list)
    calls = collections.defaultdict(list)
    if db.execute("select 1 from sqlite_master where name='syscall_site'").fetchone():
        for entry,num,pc,name in db.execute("select near_entry,number,pc,name from syscall_site where number is not null"):
            calls[entry,num].append((pc,name))
    for (k,t,a,b),(count,total,longest,polls) in sorted(totals.items(),key=lambda row:-row[1][1]):
        rec = dict(thread=t,count=count,total_ms=round(total/1000,3),max_ms=round(longest/1000,3))
        if k in (1,2,15):
            rec.update(lr=f'{b:08X}',thread_name=names.get(t))
            # A syscall does not itself set LR. It can still refer to a prologue helper.
            owners = list(db.execute(
                """select distinct src,name from lifted_call left join label
                   on src=addr and module='ppu' where pc=?""",(b-4,)))
            rec['lr_owners'] = [name or f'{addr:08X}' for addr,name in owners]
            branch = db.execute('select kind,dst from guest_call where pc=?',(b-4,)).fetchone()
            if branch:
                kind,dst = branch
                rec['lr_branch'] = dict(kind=kind,target=f'{dst:08X}' if dst is not None else None)
            if k in (1,2):
                nearby = {addr for addr,_ in owners}
                if branch and branch[1] is not None:
                    nearby.add(branch[1])
                rec['syscall_candidates'] = [
                    dict(pc=f'{pc:08X}',name=name,entry=f'{entry:08X}')
                    for entry in sorted(nearby) for pc,name in calls.get((entry,141 if k==2 else a),())]
            if k==1:
                rec['syscall'] = a
            elif k==2:
                rec['merged_calls'] = polls
            else:
                rec['nid'] = f'{a:08X}'
                rec['imports'] = [r[0] for r in db.execute('select name from firmware where nid=?',(a,))]
        elif k in (5,6):
            rec.update(offset=f'{a:X}',expected=f'{b:08X}')
        elif k==3:
            rec.update(channel=a,local_pc=f'{b:08X}')
        elif k==4:
            rec.update(image=a,workload=b)
            rec['modules'] = [r[0] for r in db.execute('select module from image where image_id=?',(a,))]
        else:
            rec['ended_blocked'] = bool(a)
        groups[KINDS[k]].append(rec)
    return dict(header=fields,counts={KINDS.get(k,str(k)):v for k,v in kinds.items()},groups=groups)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('files',type=Path,nargs='+')
    parser.add_argument('--db',type=Path,default=ROOT/'build/functions.sqlite')
    parser.add_argument('--json',type=Path)
    args = parser.parse_args()
    db = sqlite3.connect(args.db.resolve().as_uri()+'?mode=ro',uri=True)
    result = {}
    for path in args.files:
        print(path)
        if path.suffix.lower()=='.json':
            info = profile(db,path)
            for item in info['guest'][:6]:
                print(item['samples'],item['symbol'],item['name'] or '')
        else:
            info = timeline(db,path)
            print(info['header'],info['counts'])
            for kind in ('acquire','expired','sleep_run','spu_busy','syscall'):
                for item in info['groups'].get(kind,[])[:3]:
                    print(kind,item)
        result[str(path)] = info
    db.close()
    if args.json:
        args.json.write_text(json.dumps(result,indent=2))


if __name__ == '__main__':
    main()
