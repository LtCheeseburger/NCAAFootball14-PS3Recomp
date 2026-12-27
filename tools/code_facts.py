"""Follow constants through whole functions and record what each function refers to.

name_functions.py reads short straight-line sequences. This module walks every
path of a function, so an address kept in a saved register across calls is still
known. It fills these tables, used for naming and searching:

  fn_text   text a function forms the address of
  fn_query  database statements a function runs, decoded to readable form
  fn_code   four-letter database codes a function passes to other functions
  glossary  the game's own long names for those codes
  play_state, fn_state  on-field player states, and which functions use them

Used by function_map.py (index-refs, facts, search, field, state). Reads the ELF only.
"""
import collections
import multiprocessing
import os
import re
import struct

import name_functions

CODE_START, CODE_END = 0x10000, name_functions.CODE[1]
RUN_QUERY = 0x00A691B0             # r6 = statement, r7 to r10 = its first four parameters
# On-field behaviour ("assignment") states. Each player has a stack of them; see docs/gameplay-states.md.
STATE_MARK = (0x30, 0x00BCBAE8)    # every state table has this function in slot +30
STATE_BY_ID = 0x00CA4D00           # r4 = state number, returns the shared state object
CREATE_STATES = 0x00CA5588         # looks each number up and builds the missing ones
STATE_ACTIONS = {0x00801BFC: 'Checks', 0x008016F0: 'Starts', 0x00801848: 'Starts', 0x00801A24: 'Starts',
                 0x00801B1C: 'Starts', 0x00801360: 'Removes'}
# Roles read from the stack code that calls each slot: 0080121C, 008014AC, 008016F0, 00801360 and 00801C64.
STATE_ROLES = {0x00: 'Destroy', 0x04: 'DestroyAndFree', 0x08: 'Enter', 0x10: 'Update', 0x14: 'EarlyUpdate',
               0x18: 'CanInterrupt', 0x1C: 'HandleEvent', 0x20: 'Exit', 0x38: 'GetName'}
VOLATILE = (0, *range(3, 13))      # registers a call may change
STORES_AND_TESTS = {2, 3, 4, 10, 11, 17, 36, 38, 44, 48, 50, 52, 54, 59, 60, 61, 63}
# Extended opcode 31 forms that write no general register: compares, stores, cache operations, FP and vector loads.
NO_RESULT = {0, 32, 4, 68, 467, 144, 151, 149, 215, 407, 150, 214, 598, 854, 86, 54, 278, 246, 1014, 982,
             103, 7, 39, 71, 359, 135, 167, 199, 231, 487, 663, 727, 535, 599}
STORE_UPDATE = {183, 181, 247, 439}

SCHEMA = """
create table if not exists fn_text(addr integer,pc integer,value integer,text text,primary key(addr,value)) without rowid;
create table if not exists fn_query(addr integer,pc integer primary key,verb text,tables text,fields text,statement text);
create table if not exists fn_code(addr integer,pc integer,callee integer,reg integer,code text,primary key(pc,reg)) without rowid;
create table if not exists glossary(code text,name text,location integer,primary key(code,name)) without rowid;
create table if not exists play_state(base integer primary key,number integer,name text);
create table if not exists fn_state(addr integer,pc integer primary key,number integer,action text);
delete from play_state; delete from fn_state;
delete from fn_text; delete from fn_query; delete from fn_code; delete from glossary;
create index if not exists fn_query_addr on fn_query(addr);
create index if not exists fn_code_addr on fn_code(addr);
"""


def signed(value, bits=16):
    return ((value & ((1 << bits)-1)) ^ (1 << (bits-1)))-(1 << (bits-1))


def step(w, regs):
    """Apply one non-branch instruction to regs. Returns False for an unknown opcode."""
    op, rt, ra, imm = w >> 26, (w >> 21) & 31, (w >> 16) & 31, w & 65535
    if op in STORES_AND_TESTS:
        return True
    if op in (12, 13, 14, 15):
        add = signed(imm) if op != 15 else imm << 16
        if ra == 0 and op in (14, 15):
            regs[rt] = add & 0xFFFFFFFF
        elif ra in regs:
            regs[rt] = (regs[ra]+add) & 0xFFFFFFFF
        else:
            regs.pop(rt, None)
    elif op in (24, 25):
        if rt in regs:
            regs[ra] = regs[rt] | (imm if op == 24 else imm << 16)
        else:
            regs.pop(ra, None)
    elif op in (7, 8, 32, 34, 40, 42, 46):
        regs.pop(rt, None)
        if op == 46:                                   # lmw loads rt to r31
            for r in range(rt, 32):
                regs.pop(r, None)
    elif op in (20, 21, 23, 26, 27, 28, 29, 30, 37, 39, 45, 49, 51, 53, 55):
        regs.pop(ra, None)
    elif op in (33, 35, 41, 43):
        regs.pop(rt, None)
        regs.pop(ra, None)
    elif op == 58:
        regs.pop(rt, None)
        if w & 3 == 1:
            regs.pop(ra, None)
    elif op == 62:
        if w & 3 == 1:
            regs.pop(ra, None)
    elif op == 31:
        extended = (w >> 1) & 1023
        if extended == 444 and rt == (w >> 11) & 31 and rt in regs:   # mr
            regs[ra] = regs[rt]
        elif extended in STORE_UPDATE:
            regs.pop(ra, None)
        elif extended not in NO_RESULT:
            regs.pop(rt, None)
            regs.pop(ra, None)
    else:
        return False
    return True


def flow(word, entry, end, limit=60000):
    """Return {pc: known registers before pc} for code reachable from entry.

    Where paths meet, only values equal on every path survive. If the step limit
    is reached the result is empty, because the states may not have settled.
    """
    states, work, steps = {entry: {}}, [entry], 0
    seen = set()

    def join(pc, regs):
        old = states.get(pc)
        if old is None:
            states[pc] = dict(regs)
        else:
            both = {r: v for r, v in old.items() if regs.get(r) == v}
            if len(both) == len(old) and pc in seen:
                return
            states[pc] = both
        work.append(pc)

    while work:
        pc = work.pop()
        seen.add(pc)
        regs = dict(states[pc])
        steps += 1
        if steps > limit:
            return {}
        w = word(pc)
        op, following = w >> 26, True
        if op in (16, 18):
            bits = 16 if op == 16 else 26
            target = (signed(w & ~3, bits)+(0 if w & 2 else pc)) & 0xFFFFFFFF
            if w & 1:
                for r in VOLATILE:
                    regs.pop(r, None)
            else:
                following = op == 16
                if entry <= target < end:
                    join(target, regs)
        elif op == 19 and (w >> 1) & 1023 in (16, 528):
            if w & 1:
                for r in VOLATILE:
                    regs.pop(r, None)
            else:
                following = (w >> 21) & 20 != 20       # conditional return or jump
        elif op != 19:
            following = step(w, regs)
        if following and pc+4 < end:
            join(pc+4, regs)
    return states


def database_code(value):
    """Database codes are four characters stored in reverse. DIGP in memory is PGID."""
    raw = struct.pack('>I', value)[::-1]
    return raw.decode() if re.fullmatch(rb'[A-Za-z0-9_]{4}', raw) and not raw.isdigit() else None


def statement_text(elf, addr):
    """Text that may contain the database's parameter bytes, 80 to 9F."""
    if not any(lo <= addr < hi for lo, hi in name_functions.DATA):
        return None
    raw = elf[addr-CODE_START:addr-CODE_START+2000].split(b'\0', 1)[0]
    if len(raw) < 3 or not all(32 <= c < 127 or c in (9, 10, 13) or 0x80 <= c < 0xA0 for c in raw):
        return None
    return raw.decode('latin1')


def starts_text(elf, addr):
    """True if addr is not in the middle of a longer string.

    Text normally follows a NUL. Aligned text can also follow binary data, such as a float.
    """
    if not CODE_START < addr < CODE_START+len(elf):
        return False
    before = elf[addr-CODE_START-1]
    return before == 0 or (addr % 4 == 0 and not (32 <= before < 0xA0 or before in (9, 10, 13)))


VERB = re.compile(r'\s*(?:use\s+\S+\s+)?(select|insert|update|delete|fetch|declare|create|close|open|drop)\b')


def decode_statement(text, params):
    """Return (verb, tables, fields, readable statement), or None if this is not a statement.

    params maps a parameter's position to a known value. A parameter byte stands
    for a value, an address, or a table or field code. Only codes are filled in.
    """
    if not VERB.match(text):
        return None
    position = -1

    def fill(_):
        nonlocal position
        position += 1
        code = database_code(params[position]) if position in params else None
        return f"'{code[::-1]}'" if code else '?'
    text = re.sub(r'[\x80-\x9f]', fill, text)
    text = ' '.join(re.sub(r"'([^']{4})'", lambda m: "'"+m[1][::-1]+"'", text).split())
    verb = VERB.match(text)[1]
    name = r"'(\w{4})'"
    tables = re.findall(r"\b(?:from|join|into|update|index on|delete from)\s+"+name, text)
    if verb in ('select', 'declare', 'fetch'):          # "into" precedes a result address here
        tables = re.findall(r"\b(?:from|join)\s+"+name, text)
    tables = list(dict.fromkeys(tables))
    if verb in ('select', 'declare', 'fetch'):
        head = re.split(r'\bfrom\s+(?!\?\s+\')', text, maxsplit=1)[0]
        fields = re.findall(name+r"\s+into\b", head)
    elif verb in ('update', 'insert'):
        head = re.split(r'\bwhere\b', text, maxsplit=1)[0]
        fields = re.findall(name+r'\s*=', head)
    else:
        fields = []
    return verb, tables, list(dict.fromkeys(f for f in fields if f not in tables)), text.replace("'", '')


def examine(elf, entry, end):
    """Collect text, statements and codes from one function."""
    def word(pc):
        return struct.unpack_from('>I', elf, pc-CODE_START)[0]
    texts, statements, codes = {}, [], []
    for pc, regs in sorted(flow(word, entry, end).items()):
        for value in set(regs.values()):
            # A value ending in 0000 is normally the upper half of an address still being formed.
            if value >= name_functions.DATA[0][0] and value & 65535 and value not in texts and starts_text(elf, value):
                text = statement_text(elf, value)
                if text and re.search(r'[A-Za-z]{2}|%', text):
                    texts[value] = pc, text
        w = word(pc)
        if w >> 26 != 18 or w & 3 != 1:
            continue
        callee = (pc+signed(w & ~3, 26)) & 0xFFFFFFFF
        found = None
        if callee == RUN_QUERY and starts_text(elf, regs.get(6, 0)):
            text = statement_text(elf, regs[6])
            found = text and decode_statement(text, {r-7: regs[r] for r in range(7, 11) if r in regs})
        if callee == RUN_QUERY:                        # an undecoded one still counts
            statements.append((pc, *(found or ('unknown', [], [], ''))))
            continue
        for r in range(3, 11):
            if r in regs and (code := database_code(regs[r])):
                codes.append((pc, callee, r, code))
    return texts, statements, codes


_elf = None


def _start(path):
    global _elf
    with open(path, 'rb') as stream:
        _elf = stream.read()


def _work(span):
    return span[0], examine(_elf, *span)


def glossary(elf):
    """Yield (code, name, location) from the game's tables of long field names.

    A row is code, small number, name. Requiring three consecutive rows in ascending
    code order rejects chance neighbours.
    """
    lo, hi = name_functions.DATA[1]
    words = struct.unpack_from(f'>{(hi-lo)//4}I', elf, lo-CODE_START)
    long_name = re.compile(r'[A-Z][A-Z0-9]*(?:_[A-Z0-9]+)+')

    def row(i):
        if i+2 >= len(words) or words[i+1] > 16:
            return None
        code = database_code(words[i])
        name = statement_text(elf, words[i+2]) if code and code.isupper() else None
        return (code, name) if name and long_name.fullmatch(name) else None
    i = 0
    while i < len(words):
        rows = []
        while (found := row(i+3*len(rows))) and (not rows or found[0] >= rows[-1][0]):
            rows.append(found)
        if len(rows) >= 3:
            for n, (code, name) in enumerate(rows):
                yield code, name, lo+4*(i+3*n)
        i += max(1, 3*len(rows))


def index(db, elf, path):
    """Fill the fact tables. Needs entry_kind, so run name_functions.derive first."""
    db.executescript(SCHEMA)
    entries = [a for a, in db.execute(
        "select addr from entry_kind where kind in ('descriptor','called') and addr<? order by addr", (CODE_END,))]
    spans = list(zip(entries, entries[1:]+[CODE_END]))
    workers = max(1, min(12, (os.cpu_count() or 2)//2))
    with multiprocessing.Pool(workers, _start, (str(path),)) as pool:
        results = pool.map(_work, spans, chunksize=400)
    vocabulary = set()
    for addr, (_, statements, _) in results:
        for _, _, tables, fields, _ in statements:
            vocabulary.update(tables, fields)
    names = list(glossary(elf))
    vocabulary.update(code for code, _, _ in names)
    db.executemany('insert or ignore into glossary values(?,?,?)', names)
    for addr, (texts, statements, codes) in results:
        db.executemany('insert into fn_text values(?,?,?,?)',
                       ((addr, pc, value, text) for value, (pc, text) in texts.items()))
        db.executemany('insert or ignore into fn_query values(?,?,?,?,?,?)',
                       ((addr, pc, verb, ' '.join(tables), ' '.join(fields), text)
                        for pc, verb, tables, fields, text in statements))
        # A code counts only if the game's own statements or name tables use it too.
        db.executemany('insert or ignore into fn_code values(?,?,?,?,?)',
                       ((addr, pc, callee, r, code) for pc, callee, r, code in codes if code in vocabulary))


def slot_tables(db):
    """Return {table base: {offset: function}}."""
    tables = collections.defaultdict(dict)
    for location, start, addr in db.execute('select location,run_start,addr from slot join opd using(descriptor)'):
        tables[start][location-start] = addr
    return tables


def index_states(db, elf):
    """Fill play_state and fn_state."""
    image = name_functions.Image(elf)
    entries = [a for a, in db.execute(
        "select addr from entry_kind where kind in ('descriptor','called') and addr<? order by addr", (CODE_END,))]
    ends = dict(zip(entries, entries[1:]+[CODE_END]))
    states = {b: t for b, t in slot_tables(db).items() if t.get(STATE_MARK[0]) == STATE_MARK[1]}

    def events(addr):
        """Yield (pc, callee, registers) for calls and (pc, None, table) for stored state tables."""
        for pc, regs in sorted(flow(image.word, addr, ends[addr]).items()):
            w = image.word(pc)
            if w >> 26 == 18 and w & 3 == 1:
                yield pc, (pc+signed(w & ~3, 26)) & 0xFFFFFFFF, regs
            elif w >> 26 == 36 and regs.get((w >> 21) & 31) in states:
                yield pc, None, regs[(w >> 21) & 31]
    number, built = None, {}        # a derived constructor writes its table after its base's, so the last write counts
    for _, callee, data in events(CREATE_STATES) if CREATE_STATES in ends else ():
        if callee == STATE_BY_ID:
            number = data.get(4)
        elif callee is None:
            built[number] = data
        elif callee in ends:                           # the state's constructor
            for _, inner, table in events(callee):
                if inner is None:
                    built[number] = table
    numbers = {base: n for n, base in built.items() if n is not None}
    names = {}
    for base, table in states.items():
        text = name_functions.returned_text(image, table.get(0x38, 0)) if 0x38 in table else None
        names[base] = ''.join(w[:1].upper()+w[1:] for w in re.findall(r'\w+', text or '')) or f'Unnamed_{base:08X}'
    repeated = collections.Counter(names.values())
    for base, name in names.items():                   # the numbered table keeps the plain name
        if repeated[name] > 1 and base not in numbers:
            names[base] = f'{name}@{base:08X}'
    db.executemany('insert into play_state values(?,?,?)', ((b, numbers.get(b), n) for b, n in names.items()))
    for addr, in db.execute("select distinct src from edge where module='ppu' and dst=?", (STATE_BY_ID,)).fetchall():
        found = None
        for pc, callee, data in events(addr) if addr in ends else ():
            if callee == STATE_BY_ID:
                if data.get(4) is not None:
                    found = data[4]
                    db.execute('insert or ignore into fn_state values(?,?,?,?)', (addr, pc, found, 'Looks up'))
                    at = pc
            elif callee in STATE_ACTIONS and found is not None and pc-at <= 64:
                db.execute('update fn_state set action=? where pc=?', (STATE_ACTIONS[callee], at))
                found = None


def state_claims(db):
    """Name the handlers of each on-field state, and short functions that work with one state."""
    tables, names = slot_tables(db), dict(db.execute('select base,name from play_state'))
    numbers = {n: name for n, name in db.execute('select number,name from play_state where number is not null')}
    uses = collections.defaultdict(set)
    for base, table in tables.items():
        for offset, addr in table.items():
            uses[addr].add((base, offset))
    for addr, places in uses.items():
        offsets = {o for _, o in places}
        if len(offsets) != 1 or not {b for b, _ in places} <= names.keys():
            continue                                   # used elsewhere too, so no single role
        offset, owners = offsets.pop(), sorted(names[b] for b, _ in places)
        if offset in STATE_ROLES:
            owner = owners[0] if len(owners) == 1 else f'SharedBy{len(owners)}'
            yield (addr, f'PlayState.{owner}.{STATE_ROLES[offset]}'+('' if len(owners) == 1 else f'_{addr:08X}'), 'state_slot',
                   f"Slot +{offset:02X} of {', '.join(owners[:4])}. "
                   +('Returns the name.' if offset == 0x38 else 'Role read from the assignment stack code that calls this slot.'))
    rows = collections.defaultdict(list)
    for addr, number, action in db.execute('select addr,number,action from fn_state order by pc'):
        rows[addr].append((numbers.get(number, f'State{number:02X}'), action))
    sizes = function_sizes(db)
    for addr, found in rows.items():
        distinct = list(dict.fromkeys(found))
        text = ', '.join(f'{a} {n}' for n, a in distinct[:8])
        if len(distinct) == 1 and distinct[0][1] != 'Looks up' and sizes[addr] <= 60:
            yield addr, f'PlayState.{distinct[0][1]}_{distinct[0][0]}_{addr:08X}', 'state_query', f'Short function. Its only state operation: {text}.'
        else:
            states = list(dict.fromkeys(n for n, _ in found))
            yield addr, f"PlayState.Uses_{'_'.join(states[:3])}{'_etc' if len(states) > 3 else ''}_{addr:08X}", 'state_user', f'State operations: {text}.'


def function_sizes(db):
    """Words from each entry to the next. Includes padding and constants after the code."""
    entries = [a for a, in db.execute(
        "select addr from entry_kind where kind in ('descriptor','called') and addr<? order by addr", (CODE_END,))]
    return {a: (b-a)//4 for a, b in zip(entries, entries[1:]+[CODE_END])}


def role_claims(db, methods):
    """Carry a method name to the same slot of sibling classes.

    methods maps an address to its known Class::Method. Tables are siblings if they have
    the same length and share a function in at least two slots. Three named siblings must
    agree and none may differ.
    """
    tables, sizes = slot_tables(db), function_sizes(db)
    owners = dict(db.execute('select base,name from class_table'))
    uses = collections.defaultdict(set)
    for base, table in tables.items():
        for offset, addr in table.items():
            uses[addr].add((base, offset))
    for base, table in tables.items():
        shared = collections.Counter(b for o, a in table.items() if len(uses[a]) < 400 for b, p in uses[a] if p == o and b != base)
        siblings = [b for b, n in shared.items() if n >= 2 and len(tables[b]) == len(table)]
        for offset, addr in table.items():
            if len(uses[addr]) != 1 or sizes.get(addr, 0) < 3 or addr in methods:
                continue
            seen = collections.Counter(methods[tables[b][offset]].rsplit('::', 1)[1] for b in siblings if tables[b].get(offset) in methods)
            if len(seen) == 1 and sum(seen.values()) >= 3:
                role = next(iter(seen))
                owner = owners.get(base) or f'Class_{base:08X}'
                if owner.rsplit('::', 1)[-1] != role and not role.startswith('~'):
                    yield addr, f'{owner}::{role}', 'slot_role', f'Slot +{offset:02X} of table {base:08X}. {sum(seen.values())} sibling classes name this slot {role} and none disagrees.'


def owner_of(name):
    """Class or subsystem part of a name."""
    if '::' in name:
        return name.split('.', 1)[0].rsplit('::', 1)[0]
    if name.startswith('PlayState.'):                  # only a handler of one state belongs to it
        return name.rsplit('.', 1)[0] if name.count('.') == 2 and '.SharedBy' not in name else None
    return name.split('.', 1)[0]


METHOD = re.compile(r'\W*((?:[A-Za-z_]\w*::)+~?[A-Za-z_]\w*)\s*(?=\(|-(?!\w)|:(?!:)|\[|=|>)')
WHOLE = re.compile(r'(?:[A-Za-z_]\w*::)+[A-Za-z_]\w*')
ACTION = re.compile(r'(?:Start|Stop|Get|Set|Create|Destroy|Process|Load|Unload|Init|Initialize|Shutdown|Update|Add|Remove|'
                    r'Acquire|Release|Resolve|Allocate|Clear|Reset|Send|Receive|Handle|Build|Read|Write|Open|Close|Request|'
                    r'Register|Unregister|Submit|Render|Draw|Play|Queue|Copy|Parse|Find|Compute|Calc|Calculate|Generate|'
                    r'Begin|End|Fill|Setup|Apply|Decode|Encode|Run|Execute|Flush|Lock|Unlock)(?=[A-Z]|$)\w*')


def method_in(text):
    """Return a Class::Method that begins a diagnostic message. Members (mName, aName) are not methods."""
    found = METHOD.match(text)
    if not found:
        return None
    member = found[1].rsplit('::', 1)[1]
    return None if re.match(r'm_|[ma][A-Z]', member) else found[1]


def statement_name(verb, tables, fields, statement, names):
    """Name one statement by its table, effect, fields and key."""
    def long(code):
        return names.get(code, code)
    table = tables[0] if tables else 'AnyTable'
    total = re.search(r'\b(count|maximum|minimum|sum)\b', statement)
    if verb == 'select' and total:
        action = total[1].capitalize()
    else:
        action = {'select': 'Get', 'update': 'Set', 'insert': 'Insert', 'delete': 'Delete', 'fetch': 'FetchRow',
                  'declare': 'OpenCursor', 'create': 'CreateIndex'}.get(verb, verb.capitalize())
    if verb == 'fetch':
        table = 'Cursor'
    shown = [long(f) for f in fields[:2]]+(['etc'] if len(fields) > 2 else [])
    where = re.search(r'\bwhere\b(.*?)(?:\border by\b|$)', statement)
    keys = list(dict.fromkeys(re.findall(r'(\w{4}) ==? \?', where[1])))[:2] if where else []
    return f"Db.{table}.{'_'.join([action]+(shown if verb != 'insert' else []))}"+(f"_by_{'_'.join(keys)}" if keys else '')


def claims(db):
    """Yield (address, name, rule, evidence) from the fact tables."""
    sizes = function_sizes(db)

    # Diagnostic text and allocation tags.
    texts, users = collections.defaultdict(set), collections.defaultdict(set)
    for addr, text in db.execute('select addr,text from fn_text'):
        texts[addr].add(text)
        users[text].add(addr)
    for addr, found in texts.items():
        methods = {m: t for t in sorted(found) if (m := method_in(t))}
        if len(methods) == 1:
            (method, text), = methods.items()
            yield addr, method, 'string_hint', f'Diagnostic text in this function begins with the name: "{text.strip()[:90]}". Can be inlined from another method.'
        # An allocation tag used once, whose last word is an action, is normally the method that allocates.
        tags = {t for t in found if WHOLE.fullmatch(t) and len(users[t]) == 1 and not t.startswith('Blaze::')
                and ACTION.fullmatch(t.rsplit('::', 1)[1])}
        if len(tags) == 1:
            yield addr, min(tags), 'method_tag', f'Only this function uses the tag "{min(tags)}". Tags of this form name the allocating method.'
        members = collections.defaultdict(set)
        for t in found:
            if WHOLE.fullmatch(t) and re.match(r'm_?[A-Z]', t.rsplit('::', 1)[1]):
                members[t.rsplit('::', 1)[0]].add(t.rsplit('::', 1)[1])
        if len(members) == 1:
            (owner, fields), = members.items()
            yield addr, f'{owner}.SetsUp_{min(fields)}_{addr:08X}', 'member_tag', f"Names containers inside the class: {', '.join(sorted(fields)[:6])}. Usually a constructor or a loader."
        clue = sorted((t for t in found if len(users[t]) == 1 and re.fullmatch(r"[A-Za-z][\w :.'-]{4,40}", t)), key=lambda t: (-len(t), t))
        if clue:
            yield addr, f"Text.{re.sub(r'[^A-Za-z0-9]+', '_', clue[0]).strip('_')}_{addr:08X}", 'text_clue', f'Only this function refers to the text "{clue[0]}". Topic only.'

    # Database statements.
    names = dict(db.execute('select code,name from glossary'))
    statements = collections.defaultdict(list)
    for addr, pc, verb, tables, fields, text in db.execute(
            'select addr,pc,verb,tables,fields,statement from fn_query order by pc'):
        statements[addr].append((pc, verb, tables.split(), fields.split(), text))
    single, repeated = {}, collections.Counter()
    for addr, rows in statements.items():
        if len(rows) == 1 and rows[0][1] != 'unknown' and sizes[addr] <= 80:
            single[addr] = statement_name(*rows[0][1:], names)
            repeated[single[addr]] += 1
    for addr, name in single.items():
        yield (addr, name if repeated[name] == 1 else f'{name}_{addr:08X}', 'db_query',
               f'Short function with one database statement, at {statements[addr][0][0]:08X}: {statements[addr][0][4]}')
    for addr, rows in statements.items():
        if addr in single:
            continue
        written = list(dict.fromkeys(t for _, v, ts, _, _ in rows if v in ('update', 'insert', 'delete') for t in ts[:1]))
        read = [t for t in dict.fromkeys(t for _, v, ts, _, _ in rows for t in ts) if t not in written]
        parts = [label+'_'.join(ts[:3])+('_etc' if len(ts) > 3 else '') for label, ts in (('Writes_', written), ('Reads_', read)) if ts]
        if parts:
            yield addr, f"Data.{'_'.join(parts)}_{addr:08X}", 'db_user', f'Runs {len(rows)} database statements, the first at {rows[0][0]:08X}. Says what data it uses, not why.'
    tables = {t for rows in statements.values() for _, _, ts, _, _ in rows for t in ts}
    codes = collections.defaultdict(list)
    for addr, code in db.execute('select addr,code from fn_code order by pc'):
        codes[addr].append(code)
    for addr, found in codes.items():
        used = [c for c in dict.fromkeys(found) if c in tables]
        if used and addr not in statements:
            yield addr, f"Data.Uses_{'_'.join(used[:3])}{'_etc' if len(used) > 3 else ''}_{addr:08X}", 'db_codes', f"Passes these database codes to other functions: {' '.join(dict.fromkeys(found))[:120]}"


def callers_claims(db, strong):
    """Yield names for functions whose every direct caller belongs to one named class.

    This records who uses a function, not who owns it: with known names hidden, the
    caller's class matched the real one only a little more than half the time.
    """
    real = {a for a, in db.execute("select addr from entry_kind where kind in ('descriptor','called')")}
    marks = ','.join('?'*len(strong))
    named = {a for a, in db.execute("select addr from label where module='ppu'")}
    owner = {a: owner_of(n) for a, n in db.execute(
        f"select addr,name from label where module='ppu' and confidence in ({marks})", strong) if '.' in n or '::' in n}
    callers = collections.defaultdict(set)
    for src, dst in db.execute("select distinct src,dst from edge where module='ppu' and kind in ('call','reference','trampoline')"):
        if src in real and dst in real and src != dst:
            callers[dst].add(src)
    for depth in range(1, 5):
        found = {}
        for addr, sources in callers.items():
            owners = {owner.get(s) for s in sources}
            if addr not in named and addr not in owner and len(owners) == 1 and None not in owners:
                found[addr] = owners.pop()
        owner.update(found)
        for addr, name in found.items():
            yield (addr, f'UsedBy.{name}_{addr:08X}', 'used_by',
                   f'All {len(callers[addr])} direct callers belong to {name}'+(f', at up to {depth} steps.' if depth > 1 else '.')+' Indirect callers are not visible. Not proof of ownership.')


def show_facts(db, addr, limit=30):
    """Print everything recorded about one function."""
    name = db.execute("select name,confidence,evidence from label where module='ppu' and addr=?", (addr,)).fetchone()
    print(f'{addr:08X}', f'{name[0]} [{name[1]}]\n  {name[2]}' if name else 'unnamed')
    numbers = dict(db.execute('select number,name from play_state where number is not null'))
    for title, sql, show in (
            ('Player states', 'select pc,action,number from fn_state where addr=? order by pc limit ?',
             lambda r: f'{r[1]} {numbers.get(r[2], "unknown")} ({r[2]:02X})'),
            ('Database statements', 'select pc,statement from fn_query where addr=? order by pc limit ?', lambda r: r[1]),
            ('Database codes passed on', 'select pc,code,callee from fn_code where addr=? order by pc limit ?',
             lambda r: f'{r[1]} to {r[2]:08X}' if r[2] else r[1]),
            ('Text', 'select pc,text from fn_text where addr=? order by pc limit ?', lambda r: repr(r[1][:110]))):
        rows = db.execute(sql, (addr, limit)).fetchall()
        if rows:
            print(title)
            for row in rows:
                print(f'  {row[0]:08X} {show(row)}')


def search(db, term, limit=30):
    """Print functions whose name, text or database statements contain term."""
    names = dict(db.execute("select addr,name from label where module='ppu'"))
    for title, sql in (('Names', "select addr,confidence from label where module='ppu' and instr(lower(name),lower(?)) order by name limit ?"),
                       ('Text', 'select addr,text from fn_text where instr(lower(text),lower(?)) order by addr limit ?'),
                       ('Database statements', 'select addr,statement from fn_query where instr(lower(statement),lower(?)) order by addr limit ?')):
        rows = db.execute(sql, (term, limit+1)).fetchall()
        print(f"{title}: {len(rows) if len(rows) <= limit else f'first {limit}, more with --limit'}")
        for addr, detail in rows[:limit]:
            print(f'  {addr:08X} {names.get(addr, "-")}  {detail[:110]!r}')


def show_code(db, code, limit=30):
    """Print the meaning of a database table or field code and the functions that use it."""
    names = dict(db.execute("select addr,name from label where module='ppu'"))
    known = [n for n, in db.execute('select name from glossary where code=?', (code,))]
    print(code, ', '.join(known) or 'has no long name in the executable')
    writes, reads = {}, {}
    for addr, verb, tables, fields, text in db.execute('select addr,verb,tables,fields,statement from fn_query order by pc'):
        if code in tables.split()+fields.split() or re.search(rf'\b{re.escape(code)}\b', text):
            changed = verb in ('update', 'insert', 'delete') and (code in tables.split()[:1] or code in fields.split())
            (writes if changed else reads).setdefault(addr, text)
    passed = {a: 'passed as an argument' for a, in db.execute('select distinct addr from fn_code where code=?', (code,))}
    for title, rows in (('Written by', writes), ('Read or matched by', reads), ('Also mentioned by', passed)):
        rows = {a: t for a, t in rows.items() if title[0] != 'A' or (a not in writes and a not in reads)}
        print(f'{title}: {len(rows)}')
        for addr, text in list(rows.items())[:limit]:
            print(f'  {addr:08X} {names.get(addr, "-")}  {text[:110]}')


def show_state(db, term, limit=30):
    """Print the handlers and users of the on-field states whose name contains term, or all states for '?'."""
    names = dict(db.execute("select addr,name from label where module='ppu'"))
    rows = db.execute('select base,number,name from play_state order by number is null,number,name').fetchall()
    if term == '?':
        for base, number, name in rows:
            print(f"{'--' if number is None else f'{number:02X}'} {base:08X} {name}")
        return
    tables = slot_tables(db)
    for base, number, name in rows:
        if term.lower() not in name.lower():
            continue
        print(f"{name}  number {'none' if number is None else f'{number:02X}'}  table {base:08X}")
        for offset, addr in sorted(tables[base].items()):
            print(f"  +{offset:02X} {STATE_ROLES.get(offset, 'role unknown'):<14} {addr:08X} {names.get(addr, '-')}")
        users = db.execute('select addr,group_concat(distinct action) from fn_state where number=? group by addr order by addr', (number,)).fetchall()
        print(f'  Used by {len(users)}')
        for addr, actions in users[:limit]:
            print(f'    {addr:08X} {names.get(addr, "-")}  {actions}')
