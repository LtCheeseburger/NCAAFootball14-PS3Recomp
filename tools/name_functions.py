"""Derive PPU function names from evidence inside the pinned v1.02 executable.

Every rule writes claims. A claim keeps its rule and evidence, so conflicts stay
visible. Only the best non-conflicting claim per address becomes a label.
Used by function_map.py (refresh, names, coverage, subsystems). Reads the ELF only.
"""
import bisect
import collections
import re
import struct

# ELF section bounds of the SHA-pinned executable.
CODE = (0x10230, 0x16D501C)        # .text
STUBS_END = 0x16D9F00              # firmware stubs end here; read-only data follows
DATA = ((0x16DA63C, 0x1943C80), (0x1BD0000, 0x1CBB164))  # excludes embedded SPU images
SCRIPT_INVOKE = 0x0056D39C         # r5 = implementation OPD, r6 = class, r7 = method
BLR = 0x4E800020
IDENT = re.compile(r'[A-Za-z_]\w*(?:::[A-Za-z_]\w*)*')

# Strongest first. Names below the reviewed tier are machine derived.
RULES = ('script_impl', 'script_stub', 'lua_library', 'abi_helper', 'syscall_wrapper', 'type_getter', 'command_getter',
         'state_slot', 'string_hint', 'method_tag', 'slot_role', 'state_query', 'db_query', 'class_install', 'class_slot', 'state_user', 'db_user', 'member_tag', 'db_codes', 'global_leaf')
WEAK_RULES = ('used_by', 'text_clue')      # applied last, to functions nothing else could name
# These describe where a function sits or what one instruction does, not its purpose.
MECHANICAL = ('leaf', 'class_slot', 'class_install', 'global_leaf')
# These describe what a function works on or who uses it, not what it does.
CONTEXT = ('state_user', 'db_user', 'db_codes', 'member_tag', 'used_by', 'text_clue')

SCHEMA = """
create table if not exists claim(addr integer,name text,rule text,evidence text,primary key(addr,rule,name));
create table if not exists class_table(base integer primary key,name text,basis text,getter integer,slots integer);
create table if not exists entry_kind(addr integer primary key,kind text);
delete from claim; delete from class_table; delete from entry_kind;
"""


class Image:
    """Read-only view of the ELF's file-backed addresses."""
    def __init__(self, elf):
        self.elf = elf

    def word(self, addr):
        offset = addr-0x10000
        return struct.unpack_from('>I', self.elf, offset)[0] if 0 <= offset <= len(self.elf)-4 else None

    def text(self, addr):
        if addr is None or not any(lo <= addr < hi for lo, hi in DATA):
            return None
        raw = self.elf[addr-0x10000:addr-0x10000+256].split(b'\0', 1)
        if len(raw) < 2 or len(raw[0]) < 2 or not all(32 <= c < 127 for c in raw[0]):
            return None
        return raw[0].decode('ascii')


def constants(words):
    """Yield (index, word, registers) while following constant loads in straight-line code.

    Stops at the first branch. Unknown writes drop the register they change.
    """
    regs = {}
    for i, w in enumerate(words):
        yield i, w, regs
        op, rt, ra, imm = w >> 26, (w >> 21) & 31, (w >> 16) & 31, w & 65535
        signed = (imm ^ 32768)-32768
        if op in (16, 17, 18, 19):
            return
        if op in (36, 38, 44, 52, 54) or (op == 62 and not w & 1) or op in (10, 11):
            continue                                   # stores and compares
        if op == 15 and not ra:
            regs[rt] = imm << 16
        elif op == 14 and not ra:
            regs[rt] = signed & 0xFFFFFFFF
        elif op in (12, 14) and ra in regs:
            regs[rt] = (regs[ra]+signed) & 0xFFFFFFFF
        elif op == 24 and rt in regs:
            regs[ra] = regs[rt] | imm
        elif op == 31 and (w >> 1) & 1023 == 444 and rt == (w >> 11) & 31:   # mr
            regs.pop(ra, None)
            if rt in regs:
                regs[ra] = regs[rt]
        elif op in (7, 8, 12, 13, 14, 15, 32, 34, 40, 42) or (op == 58 and not w & 3):
            regs.pop(rt, None)
        elif op in (20, 21, 23, 24, 25, 26, 27, 28, 29, 30):
            regs.pop(ra, None)
        elif op in (48, 50):
            pass                                       # floating-point loads
        elif op in (62, 37, 39, 45, 53, 55, 33, 35, 41, 43):
            regs.pop(ra, None)                         # update forms
            regs.pop(rt, None)
        elif op == 31:
            regs.pop(rt, None)
            regs.pop(ra, None)
        else:
            return                                     # unsupported: give up


def returned_text(image, entry):
    """Text returned by a function whose whole body loads r3 and returns."""
    words = []
    for i in range(5):
        words.append(image.word(entry+4*i))
        if words[-1] == BLR:
            break
    else:
        return None
    if any(w >> 26 not in (12, 14, 15, 24) for w in words[:-1]):
        return None
    for _, w, regs in constants(words):
        if w == BLR:
            return image.text(regs.get(3))


def script_call(image, entry, opd):
    """Decode the arguments of a script bridge call reached without a branch."""
    words = (image.word(entry+4*i) for i in range(40))
    for i, w, regs in constants(words):
        if w >> 26 != 18:
            continue
        disp = ((w & 0x03FFFFFC) ^ 0x2000000)-0x2000000
        if w & 3 != 1 or entry+4*i+disp != SCRIPT_INVOKE:
            return None
        owner, method = image.text(regs.get(6)), image.text(regs.get(7))
        if regs.get(5) in opd and owner and method and IDENT.fullmatch(owner) and IDENT.fullmatch(method):
            return regs[5], owner, method, entry+4*i
    return None


def abi_helper(image, entry):
    """Recognize the ABI's shared register save and restore ladders, which end at r31 or f31."""
    kinds, bases, regs = set(), set(), []
    for i in range(24):
        w = image.word(entry+4*i)
        if w == BLR:
            break
        op, rt, ra, imm = w >> 26, (w >> 21) & 31, (w >> 16) & 31, ((w & 65535) ^ 32768)-32768
        if w in (0xF8010010, 0xE8010010, 0x7C0803A6):      # std/ld r0,0x10(r1); mtlr r0
            continue
        kind = {62: 'SaveGpr', 58: 'RestoreGpr', 54: 'SaveFpr', 50: 'RestoreFpr'}.get(op)
        if not kind or (op in (58, 62) and w & 3) or ra not in (1, 12) or imm != -8*(32-rt):
            return None
        kinds.add(kind)
        bases.add(ra)
        regs.append(rt)
    else:
        return None
    if len(kinds) != 1 or len(bases) != 1 or sorted(regs) != list(range(min(regs), 32)):
        return None
    return f'Abi.{kinds.pop()}_{min(regs)}_31_via_r{bases.pop()}'


def global_leaf(image, entry):
    """Recognize lis, one load or address add, blr."""
    first, second, third = (image.word(entry+4*i) for i in range(3))
    if third != BLR or first >> 26 != 15 or (first >> 16) & 31:
        return None
    op, rt, ra = second >> 26, (second >> 21) & 31, (second >> 16) & 31
    action = {32: 'ReadU32', 34: 'ReadU8', 40: 'ReadU16', 12: 'AddressOf', 14: 'AddressOf'}.get(op)
    if not action or rt != 3 or ra != (first >> 21) & 31 or ra == 0:
        return None
    addr = (((first & 65535) << 16)+((second & 65535) ^ 32768)-32768) & 0xFFFFFFFF
    return f'Global.{action}_{addr:08X}'


def syscall_wrapper(image, entry, sites):
    """Recognize a branch-free body containing exactly one identified system call."""
    found = []
    for i in range(24):
        pc = entry+4*i
        w = image.word(pc)
        if w == BLR:
            return found[0] if len(found) == 1 else None
        if w == 0x44000002:
            found.append((sites.get(pc), pc))
        elif w >> 26 in (16, 17, 18, 19):
            return None
    return None


def lua_tables(image, opd):
    """Find NULL-terminated {name, function} rows, the layout of Lua's luaL_reg."""
    lo, hi = DATA[0]
    addr = (lo+3) & ~3
    while addr < hi-8:
        rows, pos = [], addr
        while pos < hi-8 and image.word(pos+4) in opd:
            name = image.text(image.word(pos))
            if not name or not re.fullmatch(r'[a-z_]\w*', name):
                break
            rows.append((pos, name, opd[image.word(pos+4)]))
            pos += 8
        if len(rows) >= 5 and image.word(pos) == 0 and image.word(pos+4) == 0:
            yield rows
        addr = pos if rows else addr+4


def class_name(getters):
    """Choose a class name from [(offset, text)] unique to one table."""
    names = [text for _, text in getters if IDENT.fullmatch(text)]
    for name in names:
        if '::' in name and name.rsplit('::', 1)[1] in names:
            return name, 'short and qualified names agree'
    # A lone lowercase word or ALL_CAPS token is more likely a tag or a text ID than a class.
    if len(getters) == 1 and names and names[0][0].isupper() and not names[0].isupper() \
            and not re.match(r'[A-Z]+_[A-Z]', names[0]):
        return names[0], 'one self-reported name'
    return None


def command_name(getters):
    """Recognize a console command: its name, then help text starting with that name."""
    for _, name in getters:
        for _, help_text in getters:
            if re.fullmatch(r'[a-z_]\w+', name) and re.match(re.escape(name)+r'\s+[-\[(]', help_text):
                return name
    return None


def derive(db, elf):
    """Populate claim, class_table and entry_kind."""
    image = Image(elf)
    db.executescript(SCHEMA)
    opd = dict(db.execute('select descriptor,addr from opd'))
    entries = [a for a, in db.execute("select addr from fn where module='ppu' order by addr")]
    called = {a for a, in db.execute("select distinct dst from guest_call where dst is not null")}
    targets = set(opd.values())
    db.executemany('insert into entry_kind values(?,?)', (
        (a, 'data' if a >= STUBS_END else 'stub' if a >= CODE[1] else
         'descriptor' if a in targets else 'called' if a in called else 'block') for a in entries))
    roots = {a for a in entries if a < CODE[1] and (a in targets or a in called)}
    claims = []

    # 1. Script bridge. Evidence is the call itself, independent of the data tables.
    implementations = collections.defaultdict(set)
    for entry, in db.execute("""select distinct src from edge
            where module='ppu' and dst=? and kind='call'""", (SCRIPT_INVOKE,)).fetchall():
        call = script_call(image, entry, opd)
        if call:
            desc, owner, method, pc = call
            name = f'{owner}::{method}'
            claims.append((entry, name+'.ScriptStub', 'script_stub',
                           f'Calls the script bridge 0056D39C at {pc:08X} with r5=OPD {desc:08X}, r6 and r7 naming this method.'))
            implementations[opd[desc]].add((name, pc))
    for addr, rows in implementations.items():
        for name, pc in rows:
            claims.append((addr, name, 'script_impl',
                           f'Its descriptor is r5 of the script bridge call at {pc:08X}, which passes this class and method name.'))

    # 2. Lua's own library tables.
    for rows in lua_tables(image, opd):
        for location, name, addr in rows:
            claims.append((addr, f'Lua.{name}', 'lua_library',
                           f'Row {location:08X} of the NULL-terminated name and function table at {rows[0][0]:08X}.'))

    # 3. Functions that only return a string, and other short mechanical bodies.
    text = {a: t for a in roots if (t := returned_text(image, a))}
    sites = {}
    if db.execute("select 1 from sqlite_master where name='syscall_site'").fetchone():
        sites = {pc: n for pc, n in db.execute('select pc,name from syscall_site') if n and '|' not in n}
    for addr in roots:
        if name := abi_helper(image, addr):
            claims.append((addr, name, 'abi_helper', 'Whole body saves or restores consecutive registers at their ABI stack offsets.'))
        elif addr not in text and (name := global_leaf(image, addr)):
            claims.append((addr, name, 'global_leaf', 'Whole body is lis, one access, blr. Meaning of the global is not established.'))
        elif (call := syscall_wrapper(image, addr, sites)) and call[0]:
            claims.append((addr, f'Lv2.{call[0].lower()}_{addr:08X}', 'syscall_wrapper',
                           f'Branch-free body with one system call, {call[0]}, at {call[1]:08X}. Arguments are set by the wrapper.'))

    # 4. Class tables. GCC puts two zero words before a primary table.
    runs = collections.defaultdict(dict)
    for location, start, desc in db.execute('select location,run_start,descriptor from slot'):
        runs[start][location-start] = opd[desc]
    uses = collections.defaultdict(set)
    for start, slots in runs.items():
        for addr in slots.values():
            uses[addr].add(start)
    classes = {}
    for start, slots in runs.items():
        if image.word(start-8) != 0 or image.word(start-4) != 0:
            continue
        getters = [(o, text[a]) for o, a in sorted(slots.items()) if a in text and len(uses[a]) == 1]
        found = class_name(getters)
        command = None if found else command_name(getters)
        if command:
            found = 'ConsoleCommand_'+command, 'command name and its help text agree'
        if found:
            classes[start] = found
            getter = next(a for o, a in sorted(slots.items()) if a in text and len(uses[a]) == 1)
            db.execute('insert into class_table values(?,?,?,?,?)', (start, *found, getter, len(slots)))
    repeated = {n for n, c in collections.Counter(n for n, _ in classes.values()).items() if c > 1}
    shown = {b: n+f'@{b:08X}' if n in repeated else n for b, (n, _) in classes.items()}

    installs = collections.defaultdict(set)
    for near, base, pc in db.execute("""select near_entry,value,store_pc from xref
            where kind='table' and store_pc is not null and disp=0"""):
        installs[near].add((base, pc))
    for base, name in shown.items():
        for offset, addr in sorted(runs[base].items()):
            if len(uses[addr]) != 1:
                continue                               # inherited or folded: owner unknown
            if addr in text:
                rule = 'command_getter' if name.startswith('ConsoleCommand_') else 'type_getter'
                role = 'GetQualifiedName' if '::' in text[addr] else 'GetName' if IDENT.fullmatch(text[addr]) else 'GetText'
                claims.append((addr, f'{name}.{role}', rule,
                               f'Whole body returns "{text[addr][:80]}". Slot +{offset:02X} of table {base:08X}.'))
            else:
                restores = any(b == base for b, _ in installs.get(addr, ()))
                suffix = f'Destructor_vf{offset:02X}' if restores and offset <= 4 else f'vf{offset:02X}'
                role = ('Writes that table back into the object, as a destructor does.' if suffix[0] == 'D'
                        else 'Role not established.')
                claims.append((addr, f'{name}.{suffix}', 'class_slot',
                               f'Only in slot +{offset:02X} of table {base:08X} ({classes[base][1]}). {role}'))
    for near, stores in installs.items():
        bases = {b for b, _ in stores}
        if near in roots and near not in uses and len(bases) == 1 and bases <= classes.keys():
            base, pc = min(stores)
            claims.append((near, f'{shown[base]}.InstallsTable_{near:08X}', 'class_install',
                           f'Stores table {base:08X} at {pc:08X}. Constructor, destructor, or code with one inlined.'))

    # 5. Method names in diagnostic text, recorded by index_references.
    for addr, method, pc, value in db.execute("""select near_entry,min(method),min(pc),min(value)
            from method_hint group by near_entry having count(distinct method)=1"""):
        claims.append((addr, method, 'string_hint',
                       f'Name in diagnostic text at {value:08X} materialized at {pc:08X}. Nearest entry only. Check inlining and shared diagnostics.'))
    known = set(entries)
    db.executemany('insert or ignore into claim values(?,?,?,?)', (c for c in claims if c[0] in known))


def promote(db, rules=RULES):
    """Add at most one label per unnamed address. A rule that disagrees with itself is skipped."""
    for rule in rules:
        db.execute("""insert or ignore into label
            select 'ppu',addr,min(name),rule,min(evidence) from claim where rule=?
            group by addr having count(distinct name)=1""", (rule,))


def coverage(db):
    """Named share of real entries. Data decoded as code is excluded from the total."""
    def marks(rules):
        return ','.join(f"'{r}'" for r in rules)
    return [dict(zip(('kind', 'entries', 'named', 'purpose', 'context', 'mechanical'), row)) for row in db.execute(f"""
        select kind,count(*),count(l.name),
               count(l.name)-coalesce(sum(l.confidence in ({marks(CONTEXT+MECHANICAL)})),0),
               coalesce(sum(l.confidence in ({marks(CONTEXT)})),0),
               coalesce(sum(l.confidence in ({marks(MECHANICAL)})),0)
        from entry_kind k left join label l on l.module='ppu' and l.addr=k.addr
        group by kind order by count(*) desc""")]


def worklist(db, limit):
    """Unnamed real functions, most distinct callers first, with a text clue if one exists."""
    return db.execute("""
        select k.addr,count(distinct l.src) as callers,
               (select group_concat(t,' | ') from (select distinct substr(detail,1,40) as t from xref
                where near_entry=k.addr and kind='text' limit 3)) as clue
        from entry_kind k join lifted_call l on l.dst=k.addr
        left join label n on n.module='ppu' and n.addr=k.addr
        where k.kind in ('descriptor','called') and n.name is null
        group by k.addr order by callers desc,k.addr limit ?""", (limit,)).fetchall()


def subsystems(db, size=0x20000, top=3):
    """Dominant owner names per address window. Linkers usually keep related code together."""
    windows = collections.defaultdict(collections.Counter)
    for addr, name in db.execute("""select addr,name from label where module='ppu'
            and confidence not in ('leaf','import','global_leaf','abi_helper','syscall_wrapper') and addr<?""", (CODE[1],)):
        owner = re.split(r'\.|::(?=[^:]*$)', name, maxsplit=1)[0] if '::' in name or '.' in name else name
        parts = owner.split('::')
        windows[addr//size*size]['::'.join(parts[:2]) if parts[0] == 'Blaze' else parts[0]] += 1
    entries = [a for a, in db.execute("select addr from entry_kind where kind in ('descriptor','called') order by addr")]
    for start in range(CODE[0]//size*size, CODE[1], size):
        total = bisect.bisect_left(entries, start+size)-bisect.bisect_left(entries, start)
        names = windows[start]
        yield start, total, sum(names.values()), names.most_common(top)
