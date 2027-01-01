"""Build and explore a local SQLite index of lifted NCAA 14 v1.02 functions."""
import argparse
import csv
import tempfile
import collections
import hashlib
import json
import re
import sqlite3
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(Path(__file__).resolve().parent))
import name_functions
import code_facts
BUILD = ROOT / 'build'
DB = BUILD / 'functions.sqlite'
# EA's own v1.02 program, and the copy this project began with: the same code, ten texts of College Football Revamped.
ELF_SHA = ('741bef3cacbdcf63f8f13f3b5ee7f6fc7bd455748fef229b91cd8852e664b0e3', '7e91ba62d99f61e5da2aa05c3cd8879ad85ceaf5d464e3c42cf082fc238ca2ec')
DEFINITION = re.compile(rb'^void (\w*func_([0-9A-Fa-f]{8}))\((ppu|spu)_context\* ctx\) \{', re.M)
REFERENCE = re.compile(rb'func_([0-9A-Fa-f]{8})')
CALL = re.compile(rb'ctx->lr = 0x([0-9A-Fa-f]{8}); (?:\{ int ncaa_vt_guard[^\r\n]*?\} )?[^;\r\n]*?(?:func_([0-9A-Fa-f]{8})|ps3_indirect_call(?:_to)?)\(ctx\b')
IMPORT = re.compile(rb'ps3_hle_call\(0x([0-9a-fA-F]+)u?, ctx\)')


def scan(db, path, module):
    data = path.read_bytes()
    source = path.relative_to(ROOT).as_posix()
    defs = list(DEFINITION.finditer(data))
    line, prev = 1, 0
    for i, match in enumerate(defs):
        line += data.count(b'\n', prev, match.start())
        prev = match.start()
        addr = int(match[2], 16)
        end = defs[i+1].start() if i+1 < len(defs) else len(data)
        body = data[match.end():end].split(b'\n}', 1)[0]
        nid = IMPORT.search(body)
        indirect = body.count(b'ps3_indirect_call') if module == 'ppu' else None
        if module == 'ppu':
            db.executemany('insert into lifted_call values(?,?,?)',
                           ((addr, int(m[1],16)-4, int(m[2],16) if m[2] else None)
                            for m in CALL.finditer(body)))
        db.execute('insert into fn values(?,?,?,?,?,?,?)',
                   (module, addr, match[1].decode(), source, line, indirect, int(nid[1],16) if nid else None))
        refs = collections.Counter()
        for ref in REFERENCE.finditer(body):
            prefix = body[body.rfind(b'\n', 0, ref.start())+1:ref.start()]
            if b'trampoline_fn =' in prefix:
                kind = 'trampoline'
            elif b'SPU_DIRECT(' in prefix:
                kind = 'spu_direct'
            elif body.startswith(b'(ctx)', ref.end()):
                kind = 'call'
            else:
                kind = 'reference'
            refs[int(ref[1],16),kind] += 1
        db.executemany('insert into edge values(?,?,?,?,?)',
                       ((module,addr,target,k,n) for (target,k),n in refs.items()))


def decode_call(pc,word):
    """Decode linked PowerPC branches. Register targets remain unknown."""
    if not word & 1:
        return 'other', None
    opcode = word >> 26
    if opcode in (16,18):
        sign = 1 << (15 if opcode == 16 else 25)
        disp = (word & (sign*2-4)) ^ sign
        target = ((0 if word & 2 else pc) + disp - sign) & 0xFFFFFFFF
        return ('bc' if opcode == 16 else 'b') + 'l' + ('a' if word & 2 else ''), target
    if opcode == 19:
        return {528:'bcctrl',16:'bclrl'}.get((word >> 1) & 1023,'other'), None
    return 'other', None


def descriptor_runs(db,elf,segments):
    """Find adjacent descriptor pointers, without assuming a C++ type or table base."""
    db.execute('create table slot(location integer primary key,run_start integer,descriptor integer)')
    known = {r[0] for r in db.execute('select descriptor from opd')}
    for typ,_,off,va,_,size,_,_ in segments:
        if typ != 1:
            continue
        run = []
        for i,(word,) in enumerate(struct.iter_unpack('>I',memoryview(elf)[off:off+size-size%4])):
            if word in known:
                run.append((va+4*i,word))
            elif run:
                if len(run)>=3:
                    db.executemany('insert into slot values(?,?,?)',((loc,run[0][0],desc) for loc,desc in run))
                run.clear()
        if len(run)>=3:
            db.executemany('insert into slot values(?,?,?)',((loc,run[0][0],desc) for loc,desc in run))
    db.execute('create index slot_descriptor on slot(descriptor)')


def metadata(db):
    elf = (ROOT/'inputs/EBOOT.ELF').read_bytes()
    if hashlib.sha256(elf).hexdigest() not in ELF_SHA:
        raise ValueError('Unrecognized ELF. Keep address annotations version-specific.')
    folder = BUILD/'analysis/EBOOT'
    def load(key):
        return json.loads((folder/f'EBOOT.{key}.json').read_text())
    loader = load('loader')
    base = int(loader['opd_base'],16)
    segments = [struct.unpack_from('>IIQQQQQQ',elf,struct.unpack_from('>Q',elf,32)[0]+i*56)
                for i in range(struct.unpack_from('>H',elf,56)[0])]
    def offset(addr):
        for typ,_,off,va,_,size,_,_ in segments:
            if typ == 1 and va <= addr < va+size:
                return off+addr-va
        raise ValueError(hex(addr))
    def calls():
        for pc, in db.execute('select distinct pc from lifted_call'):
            word, = struct.unpack_from('>I',elf,offset(pc))
            kind,target = decode_call(pc,word)
            yield pc,kind,target
    db.execute('create index by_pc on lifted_call(pc)')
    db.executemany('insert into guest_call values(?,?,?)',calls())
    if struct.unpack_from('>Q',elf,24)[0] != int(loader['entry_opd'],16):
        raise ValueError('ELF entry mismatch')
    for addr in range(base,base+int(loader['opd_size'],16),8):
        code,toc = struct.unpack_from('>II',elf,offset(addr))
        db.execute('insert into opd values(?,?,?)',(addr,code,toc))
    descriptor_runs(db,elf,segments)
    sys.path.insert(0,str(ROOT/'external/ps3recomp/tools'))
    from nid_database import get_default_db
    names = get_default_db()
    for item in load('imports'):
        stub,nid = int(item['stub'],16),int(item['nid'],16)
        name = names.lookup_nid(nid)
        db.execute('insert into firmware values(?,?,?,?)',
                   (stub,nid,item['library'],name[1] if name else None))
    db.execute("""insert into label select 'ppu',addr,library||'.'||name,'import',
               printf('Loader and lifted stub agree on NID %08X',nid)
               from firmware join fn using(addr,nid) where module='ppu' and name is not null""")


def leaf_contract(first,second):
    """Recognize only complete one- and two-instruction entry paths."""
    if first == 0x4E800020:
        return 'ReturnImmediately'
    if second != 0x4E800020:
        return None
    opcode = first >> 16
    disp = ((first & 65535) ^ 32768) - 32768
    if opcode == 0x3860:
        return f'ReturnConstant_{disp}'
    action = {0x8863:'ReadU8',0x8063:'ReadU32',0xA063:'ReadU16',
              0x9883:'StoreR4Low8',0x9083:'StoreR4Low32',
              0xC023:'LoadFloatToF1',0xD023:'StoreFloatFromF1'}.get(opcode)
    if action:
        return f'{action}_R3{disp:+#x}'
    return None


def refresh(db):
    elf = (ROOT/'inputs/EBOOT.ELF').read_bytes()
    if hashlib.sha256(elf).hexdigest() not in ELF_SHA:
        raise ValueError('Unrecognized ELF')
    db.execute("delete from label where confidence not in ('import','entry')")
    for row in json.loads((ROOT/'docs/function-names.json').read_text()):
        module = row.get('module','ppu')
        if not db.execute("select 1 from fn where module=? and addr=?", (module,int(row['address'],16))).fetchone():
            raise ValueError(row)
        db.execute('insert into label values(?,?,?,?,?)',
                   (module,int(row['address'],16),row['name'],row['confidence'],row['evidence']))
    # File offset zero maps to 0x10000 in this SHA-pinned v1.02 ELF.
    for addr, in db.execute("select addr from fn where module='ppu' and addr between 0x10000 and 0x1BC26E0"):
        contract = leaf_contract(*struct.unpack_from('>II',elf,addr-0x10000))
        if contract:
            db.execute("insert or ignore into label values('ppu',?,?, 'leaf',?)",
                       (addr,'Leaf.'+contract,f'ELF entry {addr:08X} ends in blr within two instructions. Mechanical behavior only.'))
    if db.execute("select 1 from sqlite_master where name='method_hint'").fetchone():
        name_functions.derive(db,elf)
        code_facts.index(db,elf,ROOT/'inputs/EBOOT.ELF')
        insert = 'insert or ignore into claim values(?,?,?,?)'
        code_facts.index_states(db,elf)
        db.executemany(insert,list(code_facts.claims(db))+list(code_facts.state_claims(db)))
        methods = {a: n for a,n in db.execute('''select addr,min(name) from claim where rule in ('string_hint','method_tag')
                   group by addr having count(distinct name)=1''')}
        db.executemany(insert,list(code_facts.role_claims(db,methods)))
        name_functions.promote(db)
        strong = [r for r in name_functions.RULES if r not in name_functions.CONTEXT+('leaf','global_leaf','abi_helper','syscall_wrapper','db_query')]
        db.executemany(insert,list(code_facts.callers_claims(db,strong+['verified','observed','inferred'])))
        name_functions.promote(db,name_functions.WEAK_RULES)


def spu_facts(body):
    """Count generated operations and local backward jumps, never execution counts."""
    operations = collections.Counter(x.decode() for x in re.findall(rb'\bspu_(\w+)\(',body))
    for op,channel in re.findall(rb'\bspu_(rdch|wrch|rchcnt)\(ctx,\s*(\w+)',body):
        operations[op.decode()+':'+channel.decode()] += 1
    labels = {m[1]:m.start() for m in re.finditer(rb'^loc_([0-9A-Fa-f]+):',body,re.M)}
    for jump in re.finditer(rb'goto loc_([0-9A-Fa-f]+);',body):
        if jump[1] in labels and labels[jump[1]] < jump.start():
            operations['local_backedge'] += 1
    return operations


def index_spu(db):
    db.execute('create table if not exists spu_op(module text,addr integer,op text,sites integer,primary key(module,addr,op)) without rowid')
    db.execute('delete from spu_op')
    for mod,path in db.execute("select distinct module,file from fn where module!='ppu'"):
        data = (ROOT/path).read_bytes()
        for match in DEFINITION.finditer(data):
            end = data.index(b'\n}',match.end())
            facts = spu_facts(data[match.end():end])
            addr = int(match[2],16)
            db.executemany('insert into spu_op values(?,?,?,?)',
                           ((mod,addr,op,n) for op,n in facts.items()))
    db.execute('create index if not exists spu_op_kind on spu_op(op,sites)')


def classify_spu(db):
    db.execute("""create table if not exists spu_role(
        module text,addr integer,role text,primary key(module,addr))""")
    db.execute('delete from spu_role')
    for mod,path in db.execute("select distinct module,file from fn where module!='ppu'"):
        file = ROOT / path
        data = file.read_bytes()
        source = set(db.execute('select addr,symbol from fn where module=?',(mod,)))
        source = {(a,n) for a,n in source}
        table = {(int(a,16),n.decode()) for a,n in
                 re.findall(rb'\{ 0x([0-9A-Fa-f]+)u, (\w+), "',data)}
        header = {n.decode() for n in re.findall(rb'^void (\w+func_\w+)\(',file.with_suffix('.h').read_bytes(),re.M)}
        if not table or not table <= source or header != {n for _,n in source}:
            raise ValueError(f'SPU header or table disagreement in {mod}')
        for addr,name in source:
            role = 'registered'
            if (addr,name) not in table:
                body = data.split(b'void '+name.encode()+b'(',1)[1].split(b'\n}',1)[0]
                role = ('dispatch_stub' if b'g_spu_trampoline_fn = spu_indirect_branch;' in body
                        and len(body.splitlines()) == 2 else 'unregistered_body')
            db.execute('insert into spu_role values(?,?,?)',(mod,addr,role))


def build():
    with tempfile.NamedTemporaryFile(dir=BUILD, suffix='.sqlite', delete=False) as f:
        tmp = Path(f.name)
    with sqlite3.connect(tmp) as db:
        db.executescript("""
        create table fn(module text,addr integer,symbol text,file text,line integer,indirect integer,nid integer,primary key(module,addr));
        create table edge(module text,src integer,dst integer,kind text,sites integer);
        create table lifted_call(src integer,pc integer,dst integer);
        create table guest_call(pc integer primary key,kind text,dst integer);
        create table opd(descriptor integer primary key,addr integer,toc integer);
        create table firmware(addr integer primary key,nid integer,library text,name text);
        create table label(module text,addr integer,name text,confidence text,evidence text,primary key(module,addr));
        create table job(module text primary key,entry integer,kind text,expected integer);
        """)
        ppu = BUILD/'gen/ppu_v102'
        for path in sorted(ppu.glob('ppu_recomp_*.cpp')):
            scan(db,path,'ppu')
        header = set(int(x,16) for x in re.findall(rb'^void func_([0-9A-F]{8})\(', (ppu/'ppu_recomp.h').read_bytes(),re.M))
        if not header or header != {r[0] for r in db.execute('select addr from fn')}:
            raise ValueError('PPU header and definitions differ')
        spu = BUILD/'gen/spu_all'
        for job in json.loads((spu/'lift_manifest.json').read_text()):
            db.execute('insert into job values(?,?,?,?)',(job['name'],job['entry'],job['kind'],job['funcs']))
        for path in sorted(spu.rglob('spu_recomp.c')):
            scan(db,path,path.parent.relative_to(spu).as_posix())
        metadata(db)
        index_syscalls(db)
        index_references(db)
        classify_spu(db)
        index_spu(db)
        db.execute("create table image(module text primary key,image_id integer unique)")
        registry = (spu/'spu_workloads.c').read_text()+(spu/'jobmods_register.c').read_text()
        for image,mod in re.findall(r'spu_begin_image[(]([0-9]+)[)]; +([a-zA-Z0-9_]+)_spu_recomp_register',registry):
            db.execute("insert into image values(?,?)",(mod,int(image)))
        for mod,entry in re.findall(r'spu_workload_register_img[(][^,]+, (\w+)_spu_func_([0-9A-F]+),',registry):
            db.execute("insert or ignore into job values(?,?,'workload',null)",(mod,int(entry,16)))
        db.execute("""insert into label select module,addr,module||'.entry','entry',
                   'SPU module entry from manifest or workload registration'
                   from job join fn using(module) where addr=entry""")
        db.executescript("""
        create index incoming on edge(module,dst);
        create index outgoing on edge(module,src);
        create index descriptors on opd(addr);
        create index call_target on guest_call(dst);
        create index call_owner on lifted_call(src);
        create view catalog as select fn.*,name,confidence,evidence from fn left join label using(module,addr);
        """)
        if db.execute("select count(*) from label left join fn using(module,addr) where symbol is null").fetchone()[0]:
            raise ValueError("Dangling label")
        for row in db.execute("select module='ppu',count(*),count(name),count(nid) from catalog group by 1"):
            print('PPU' if row[0] else 'SPU',row[1:])
    db.close()
    tmp.replace(DB)


def report(db):
    checks = {
        'PPU definitions': "select count(*) from fn where module='ppu'",
        'SPU definitions': "select count(*) from fn where module!='ppu'",
        'SPU registered images': 'select count(*) from image',
        'Source modules missing registration': "select count(distinct module) from fn left join image using(module) where module!='ppu' and image_id is null",
        'Manifest vs registered discrepancies': "select count(*) from job where expected!=(select count(*) from spu_role where spu_role.module=job.module and role='registered')",
        'OPD rows / distinct targets': 'select count(*),count(distinct addr) from opd',
        'Unmapped OPD targets': "select count(*) from opd where addr not in (select addr from fn where module='ppu')",
        'Imports / named': 'select count(*),count(name) from firmware',
        'Import mismatches': "select count(*) from firmware left join fn on fn.addr=firmware.addr and fn.nid=firmware.nid and module='ppu' where symbol is null",
        'Unmapped static targets': 'select count(*) from edge left join fn on fn.module=edge.module and fn.addr=edge.dst where symbol is null',
        'PPU indirect sites / containing functions': 'select sum(indirect),sum(indirect>0) from fn',
        'Linked call occurrences / distinct guest PCs': 'select count(*),count(distinct pc) from lifted_call',
        'Descriptor pointer runs / slots': 'select count(distinct run_start),count(*) from slot',
        'Unverified linked calls': """select count(*) from lifted_call l join guest_call g using(pc)
            where g.kind='other' or g.dst is not l.dst""",
    }
    for key,sql in checks.items():
        print(key,*db.execute(sql).fetchone())
    for row in db.execute('select confidence,count(*) from label group by confidence'):
        print(*row)
    for row in db.execute('select role,count(*) from spu_role group by role'):
        print(*row)


def lookup(db,module,addr,limit):
    row = db.execute('select * from catalog where module=? and addr=?',(module,addr)).fetchone()
    if not row:
        raise SystemExit('No definition at that entry address')
    print(row['symbol'],row['name'] or 'unidentified',row['confidence'] or '')
    print(f"{row['file']}:{row['line']}")
    if row['evidence']:
        print(row['evidence'])
    if module == 'ppu':
        print('Indirect sites',row['indirect'])
        for descriptor,toc in db.execute('select descriptor,toc from opd where addr=?',(addr,)):
            print(f'OPD {descriptor:08X} TOC {toc:08X}')
    else:
        print('Image',*db.execute('select image_id,role from image join spu_role using(module) where module=? and addr=?',(module,addr)).fetchone())
        if db.execute("select 1 from sqlite_master where name='spu_op'").fetchone():
            print('Static operations',*(f'{op} x{n}' for op,n in db.execute(
                'select op,sites from spu_op where module=? and addr=? order by sites desc,op',(module,addr))))
    for title,here,other in [('Incoming','dst','src'),('Outgoing','src','dst')]:
        print(title)
        rows = db.execute(f"""select {other},kind,sites,name from edge e left join label l
                on e.module=l.module and e.{other}=l.addr where e.module=? and {here}=?
                order by sites desc,{other} limit ?""",(module,addr,limit+1))
        for i,(target,kind,sites,name) in enumerate(rows):
            if i == limit:
                print('  ... use --limit for more')
                break
            print(f'  {target:08X} {kind} x{sites} {name or ""}')


def sites(db, target, limit):
    """Group lifted callers by the actual branch address, including shared code."""
    for pc,kind,owners in db.execute("""
        select g.pc,g.kind,group_concat(distinct printf('%08X',l.src))
        from guest_call g join lifted_call l using(pc)
        where g.dst=? and l.dst=g.dst group by g.pc order by g.pc limit ?""",(target,limit)):
        print(f'{pc:08X} {kind} -> {target:08X}  return {pc+4:08X}  owners {owners}')


def handlers(db,path):
    """Map observed registration requests. A request does not prove execution."""
    pattern = re.compile(rb'\[cellGcmSys\] Set(\w+Handler)\(opd=0x([a-fA-F0-9]+)\)')
    with path.open('rb') as stream:
        for number,line in enumerate(stream,1):
            match = pattern.search(line)
            if not match:
                continue
            desc = int(match[2],16)
            row = db.execute("""select o.addr,toc,name from opd o left join label l
                on l.addr=o.addr and l.module='ppu' where descriptor=?""",(desc,)).fetchone()
            result = 'clear' if desc == 0 else 'unresolved'
            if row:
                result = f'{row[0]:08X} TOC {row[1]:08X} {row[2] or "unidentified"}'
            print(f'{number} {match[1].decode()} OPD {desc:08X} -> {result}')


def import_trace(db, path):
    """Load a finished diagnostic capture without modifying static edges."""
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    db.execute("""create table if not exists dispatch(
        capture text, tid integer, lr integer, target integer, toc integer, explicit_target integer,
        primary key(capture,tid,lr,target,toc,explicit_target)) without rowid""")
    db.execute("""create view if not exists dispatch_map as
        select d.*,d.lr-4 as candidate_pc,g.kind,f.symbol,l.name,
        case when g.kind=case d.explicit_target when 1 then 'bclrl' else 'bcctrl' end
        then 1 else 0 end as linked,
        exists(select 1 from opd o where o.addr=d.target and o.toc=d.toc) as descriptor_match
        from dispatch d left join guest_call g on g.pc=d.lr-4
        left join fn f on f.module='ppu' and f.addr=d.target
        left join label l on l.module='ppu' and l.addr=d.target""")
    with path.open(newline='', encoding='ascii') as stream:
        reader = csv.reader(stream)
        if next(reader,None) != ['tid','lr','target','toc','explicit_target']:
            raise ValueError('Expected an NCAA_CALL_TRACE CSV')
        for row in reader:
            if len(row)!=5 or not re.fullmatch(r'[0-9]+',row[0]) or row[4] not in ('0','1') or not all(
                    re.fullmatch('[0-9A-Fa-f]{8}',x) for x in row[1:4]):
                raise ValueError(f'Invalid trace record at line {reader.line_num}')
            db.execute('insert or ignore into dispatch values(?,?,?,?,?,?)',
                       (digest,int(row[0]),*(int(x,16) for x in row[1:4]),int(row[4])))
    print('Capture',digest)
    for row in db.execute("""select linked,count(*),count(distinct candidate_pc),
            count(distinct target),count(symbol),sum(descriptor_match)
            from dispatch_map where capture=? group by linked""",(digest,)):
        print('Linked candidates' if row[0] else 'Other requests',
              'rows, PCs, targets, mapped rows, OPD matches',*tuple(row)[1:])


def targets(db,pc,limit):
    if not db.execute("select 1 from sqlite_master where name='dispatch_map'").fetchone():
        raise SystemExit('Import a completed trace first')
    for target,toc,name,threads,matched in db.execute("""
            select target,toc,coalesce(name,symbol,'unmapped'),group_concat(distinct tid),descriptor_match
            from dispatch_map where linked and candidate_pc=?
            group by target,toc order by target,toc limit ?""",(pc,limit)):
        print(f'{target:08X} TOC {toc:08X} {name} threads {threads} OPD match {bool(matched)}')


def table_candidates(db,spec):
    """Intersect OPD pointer locations minus byte offsets for each dispatch site."""
    bases = None
    for pair in spec.split(','):
        pc,offset = (int(x,16) for x in pair.split('+'))
        if offset < 0 or offset % 4:
            raise ValueError('Expected a nonnegative aligned byte offset')
        options = {loc-offset:target for loc,target in db.execute("""
            select distinct s.location,d.target from dispatch_map d
            join opd o on o.addr=d.target and o.toc=d.toc
            join slot s using(descriptor)
            where d.linked and d.candidate_pc=?""",(pc,))}
        if bases is None:
            bases = {base:[target] for base,target in options.items()}
        else:
            bases = {base:values+[options[base]] for base,values in bases.items() if base in options}
    return bases


def materialized_addresses(words, start):
    """Follow lis through a short straight-line sequence to a low half and optional stw."""
    high, resolved = {}, {}
    for index,(w,) in enumerate(words):
        pc = start + 4*index
        op,rt,ra = w>>26,(w>>21)&31,(w>>16)&31
        imm = ((w & 65535) ^ 32768) - 32768
        if op in (10,11,36,38,44,52,54):
            if op == 36 and ra and rt in resolved:
                origin,low,value = resolved[rt]
                if pc-low <= 48:
                    yield origin,low,value,pc,ra,imm
            continue
        if op in (7,8,12,13,14,15,32,34,40,42):
            dest = rt
        elif op in (24,25,26,27,28,29):
            dest = ra
        else:
            high.clear()
            resolved.clear()
            continue
        source = rt if op == 24 else ra
        pair = high.get(source)
        high.pop(dest,None)
        resolved.pop(dest,None)
        if op == 15 and not ra:
            high[rt] = pc,(w & 65535)<<16
        elif pair and pc-pair[0] <= 48 and (op in (12,13,24) or (op == 14 and ra)):
            origin,upper = pair
            value = (upper | (w & 65535)) if op == 24 else (upper+imm)&0xFFFFFFFF
            resolved[dest] = origin,pc,value
            yield origin,pc,value,None,None,None


def index_references(db):
    import bisect
    elf = (ROOT/'inputs/EBOOT.ELF').read_bytes()
    if hashlib.sha256(elf).hexdigest() not in ELF_SHA:
        raise ValueError('Address scan requires the pinned v1.02 ELF')
    entries = [a for a, in db.execute("select addr from fn where module='ppu' order by addr")]
    tables = {a for a, in db.execute('select distinct run_start from slot')}
    strings = {}
    # Printable, terminated text in file-backed data. Read-only data starts right after the stubs.
    for lo,hi in name_functions.DATA:
        for m in re.finditer(rb'[ -~]{4,256}\x00',elf[lo-65536:hi-65536]):
            strings[lo+m.start()] = m[0][:-1].decode('ascii')
    db.execute('create table if not exists xref(origin integer,pc integer,near_entry integer,value integer,kind text,detail text,store_pc integer,base_reg integer,disp integer)')
    db.execute('delete from xref')
    def records():
        for origin,pc,value,store,reg,disp in materialized_addresses(
                struct.iter_unpack('>I',memoryview(elf)[:name_functions.CODE[1]-0x10000]),0x10000):
            if value in tables:
                kind,detail = 'table',None
            elif value in strings and store is None:
                kind,detail = 'text',strings[value]
            else:
                continue
            idx = bisect.bisect_right(entries,origin)-1
            if idx<0 or pc >= (entries[idx+1] if idx+1<len(entries) else name_functions.CODE[1]):
                continue
            if store and idx+1<len(entries) and store>=entries[idx+1]:
                continue
            yield origin,pc,entries[idx],value,kind,detail,store,reg,disp
    db.executemany('insert into xref values(?,?,?,?,?,?,?,?,?)',records())
    db.execute('create index if not exists xref_value on xref(value)')
    db.execute('create index if not exists xref_entry on xref(near_entry)')
    db.execute('create table if not exists method_hint(near_entry integer,pc integer,value integer,method text)')
    db.execute('delete from method_hint')
    for entry,pc,value,detail in db.execute("select near_entry,pc,value,detail from xref where instr(detail,'::')"):
        hint = re.match(r'^\s*(?:=+\s*)?((?:[A-Za-z_]\w*::)+)\s*(~?\w+)\s*\(',detail)
        if hint:
            db.execute('insert into method_hint values(?,?,?,?)',(entry,pc,value,''.join(hint.groups())))
    db.execute('create index if not exists hint_entry on method_hint(near_entry)')
    db.execute('create table if not exists table_hint(base integer primary key,owner text,methods integer,entries integer)')
    db.execute('delete from table_hint')
    hints = collections.defaultdict(set)
    for base,addr,method in db.execute("""select run_start,addr,method from slot
            join opd using(descriptor) join method_hint on near_entry=addr"""):
        owner,member = method.rsplit('::',1)
        hints[base].add((owner,member,addr))
    for base,rows in hints.items():
        owners = {r[0] for r in rows}
        methods = {r[1] for r in rows}
        entries = {r[2] for r in rows}
        if len(owners)==1 and min(len(methods),len(entries))>=2:
            db.execute('insert into table_hint values(?,?,?,?)',
                       (base,owners.pop(),len(methods),len(entries)))
    refresh(db)
    for row in db.execute('select kind, count(distinct value),count(distinct near_entry),count(store_pc) from xref group by kind'):
        print('Distinct addresses, nearby entries, stores',*row)


def references(db,term,limit):
    if not db.execute("select 1 from sqlite_master where name='xref'").fetchone():
        raise SystemExit('Run index-refs first')
    if term.startswith('0x'):
        clause,args = 'value=?',(int(term,16),)
    elif term.startswith('@'):
        clause,args = 'near_entry=?',(int(term[1:],16),)
    else:
        clause,args = 'instr(lower(detail),lower(?))',(term,)
    rows = db.execute('select near_entry,pc,value,detail,store_pc,base_reg,disp from xref where '+clause+
                      ' order by pc,store_pc limit ?',(*args,limit))
    for entry,pc,value,detail,store,reg,disp in rows:
        extra = f' store {store:08X} [r{reg}{disp:+#x}]' if store else ''
        print(f'near {entry:08X} PC {pc:08X} -> {value:08X} {detail or "descriptor run"}{extra}')



def class_tables(db,term,limit):
    if not db.execute("select 1 from sqlite_master where name='table_hint'").fetchone():
        raise SystemExit('Run index-refs first')
    for base,owner,methods,entries in db.execute("""select * from table_hint
            where instr(lower(owner),lower(?)) order by entries desc,base limit ?""",(term,limit)):
        print(f'{base:08X} {owner}  {methods} method hints across {entries} entries')
        for loc,addr,name in db.execute("""select location,addr,method from slot
                join opd using(descriptor) join method_hint on near_entry=addr
                where run_start=? group by location,addr,method order by location""",(base,)):
            print(f'  +{loc-base:04X} {addr:08X} {name}')


def syscall_number(read_word,pc):
    """Look back for li r11,N. Stop on control transfers, unknown writes and updates."""
    for delta in range(4,65,4):
        word=read_word(pc-delta)
        opcode,rt,ra=word>>26,(word>>21)&31,(word>>16)&31
        if word>>16==0x3960:
            return word&65535,pc-delta
        if opcode in (10,11,36,38,50,54,63) or (opcode==62 and word&3==0):
            continue
        if opcode in (7,12,13,14,15,32,34) or (opcode==58 and word&3==0):
            dest=rt
        elif opcode in (21,24,27,30):
            dest=ra
        elif opcode==31 and (word>>1)&1023 in (986,444,824,316):
            dest=ra
        elif opcode==31 and (word>>1)&1023 in (10,8,21,339,40):
            dest=rt
        else:
            break
        if dest==11:
            break
    return None,None


def index_syscalls(db):
    import bisect
    elf=(ROOT/'inputs/EBOOT.ELF').read_bytes()
    if hashlib.sha256(elf).hexdigest() not in ELF_SHA:
        raise ValueError('System call scan requires the pinned v1.02 ELF')
    directory=ROOT/'external/ps3recomp/runtime/syscalls'
    header='\n'.join((directory/file).read_text(encoding='utf8')
                     for file in ('lv2_syscall_table.h','sys_vm.h'))
    names=collections.defaultdict(set)
    for name,number in re.findall(r'^#define[ \t]+(SYS_\w+)[ \t]+(\d+)\b',header,re.M):
        names[int(number)].add(name)
    if re.search(r'lv2_syscall_register\(tbl,\s*988,\s*sys_tty_write\);',
                 (directory/'lv2_register.c').read_text(encoding='utf8')):
        names[988].add('SYS_TTY_WRITE')
    db.execute('create table if not exists syscall_site(pc integer primary key, near_entry integer, load_pc integer, number integer, name text)')
    db.execute('delete from syscall_site')
    entries=[a for a, in db.execute("select addr from fn where module='ppu' order by addr")]
    def read(pc):
        return struct.unpack_from('>I',elf,pc-0x10000)[0]
    for m in re.finditer(rb'\x44\x00\x00\x02',elf[:0x17f0000]):
        if m.start()%4:
            continue
        pc=m.start()+0x10000
        number,load=syscall_number(read,pc)
        idx=bisect.bisect_right(entries,pc)-1
        near=entries[idx] if idx>=0 else None
        if load is not None and (near is None or load<near):
            load=number=None
        name=' | '.join(sorted(names.get(number,()))) or None
        db.execute('insert into syscall_site values(?,?,?,?,?)',(pc,near,load,number,name))



def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=['build','refresh','report','find','show','sites','handlers','trace','targets','tables','index-refs','refs','classes','index-spu','op','index-syscalls','syscall','coverage','subsystems','worklist','claims','export','facts','search','field','state'])
    parser.add_argument('term',nargs='?')
    parser.add_argument('--module',default='ppu')
    parser.add_argument('--limit',type=int,default=30)
    args = parser.parse_args()
    if args.action == 'build':
        build()
    if not DB.exists():
        parser.error('Run build first')
    if args.action in ('show','find','sites','handlers','trace','targets','tables','refs','classes','op','syscall','claims','facts','search','field','state') and not args.term:
        parser.error('Supply an address, search text or log path')
    with sqlite3.connect(DB) as db:
        db.row_factory = sqlite3.Row
        if args.action == 'index-refs':
            index_references(db)
        elif args.action == 'index-syscalls':
            index_syscalls(db)
            print('Sites, numbers, names',*db.execute('select count(*),count(number),count(name) from syscall_site').fetchone())
        elif args.action == 'coverage':
            for row in name_functions.coverage(db):
                print(f"{row['kind']:<11} entries {row['entries']:>6}  named {row['named']:>6}  purpose {row['purpose']:>6}  context {row['context']:>6}  mechanical {row['mechanical']:>6}")
        elif args.action == 'subsystems':
            for start,total,named,names in name_functions.subsystems(db):
                print(f'{start:08X} entries {total:>5} named {named:>5} ',', '.join(f'{n} {c}' for n,c in names))
        elif args.action == 'worklist':
            for addr,callers,clue in name_functions.worklist(db,args.limit):
                print(f'{addr:08X} callers {callers:>5}  {clue or ""}')
        elif args.action == 'claims':
            for name,rule,evidence in db.execute('select name,rule,evidence from claim where addr=? order by rule,name',(int(args.term,16),)):
                print(f'{rule}: {name}\n  {evidence}')
        elif args.action == 'facts':
            code_facts.show_facts(db,int(args.term,16),args.limit)
        elif args.action == 'search':
            code_facts.search(db,args.term,args.limit)
        elif args.action == 'field':
            code_facts.show_code(db,args.term.upper(),args.limit)
        elif args.action == 'state':
            code_facts.show_state(db,args.term,args.limit)
        elif args.action == 'export':
            path = Path(args.term) if args.term else BUILD/'function-names.csv'
            with path.open('w',newline='',encoding='utf8') as stream:
                out = csv.writer(stream)
                out.writerow(['address','symbol','entry_kind','name','confidence','evidence'])
                out.writerows(db.execute("""select printf('%08X',addr),symbol,kind,name,confidence,evidence
                    from entry_kind join catalog using(addr) where module='ppu' and kind!='data' order by addr"""))
            print('Wrote',path)
        elif args.action == 'syscall':
            for pc,near,num,name in db.execute('''select pc,near_entry,number,name from syscall_site
                where cast(number as text)=? or instr(lower(name),lower(?)) or (?='?' and name is null)
                order by pc limit ?''',(args.term,args.term,args.term,args.limit)):
                print(f'{pc:08X} near {near:08X} {num} {name or "unresolved"}')
        elif args.action == 'index-spu':
            index_spu(db)
        elif args.action == 'op':
            for mod,addr,n in db.execute("""select module,addr,sites from spu_op
                    where op=? and (?='ppu' or module=?) order by sites desc,module,addr limit ?""",
                    (args.term,args.module,args.module,args.limit)):
                print(f'{mod} {addr:08X} x{n}')
        elif args.action == 'refs':
            references(db,args.term,args.limit)
        elif args.action == 'classes':
            class_tables(db,args.term,args.limit)
        elif args.action == 'show':
            lookup(db,args.module,int(args.term,16),args.limit)
        elif args.action == 'sites':
            sites(db,int(args.term,16),args.limit)
        elif args.action == 'handlers':
            handlers(db,Path(args.term))
        elif args.action == 'trace':
            import_trace(db,Path(args.term))
        elif args.action == 'targets':
            targets(db,int(args.term,16),args.limit)
        elif args.action == 'tables':
            if not db.execute("select 1 from sqlite_master where name='dispatch_map'").fetchone():
                parser.error('Import a completed trace first')
            matches = table_candidates(db,args.term)
            print('Candidate bases',len(matches))
            for base,values in sorted(matches.items())[:args.limit]:
                print(f'{base:08X}',*(f'{v:08X}' for v in values))
        elif args.action == 'find':
            for row in db.execute("""select module,printf('%08X',addr),name,confidence
                     from label where instr(lower(name),lower(?)) order by name limit ?""",(args.term,args.limit)):
                print(*row)
        else:
            if args.action == 'refresh':
                refresh(db)
            report(db)


if __name__ == '__main__':
    main()
