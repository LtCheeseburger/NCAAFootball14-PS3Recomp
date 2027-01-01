"""Translate our menu scripts (game/menus/*.as) for the game's menu player, and write game/menus/menus.inc.

  python -I tools/menu_script.py           write the file
  python -I tools/menu_script.py --check   say whether it is up to date

The game's menus are Flash movies in EA's APT format, with ActionScript 2. A script here is a small part of that language: functions,
var, if, else, while, for, return, calls, new, [..], {..: ..} and the usual operators. There are no closures: a function sees its
parameters, its own variables, this, _global and the game's classes. The program adds the result to one of the player's own menu files
when the game starts (game/menus.cpp). Nothing of EA's is in the scripts or in the output. How it fits together: docs/menus.md.
"""
import glob, os, re, struct, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOKEN = re.compile(r'''\s+|//[^\n]*|/\*.*?\*/|(?P<num>0x[0-9a-fA-F]+|\d+\.\d+|\d+)|(?P<str>"(?:[^"\\\n]|\\.)*")|(?P<name>[A-Za-z_$][\w$]*)|(?P<op>===|!==|==|!=|<=|>=|&&|\|\||\+\+|--|\+=|-=|[-+*/%<>=!?:;,.(){}\[\]])''', re.S)
RANK = {'||': 1, '&&': 2, '==': 3, '!=': 3, '===': 3, '!==': 3, '<': 4, '>': 4, '<=': 4, '>=': 4, '+': 5, '-': 5, '*': 6, '/': 6, '%': 6}
OPS = {'+': [0x47], '-': [0x0B], '*': [0x0C], '/': [0x0D], '%': [0x3F], '==': [0x49], '!=': [0x49, 0x12], '===': [0x66], '!==': [0x66, 0x12],
       '<': [0x48], '>=': [0x48, 0x12], '>': [0x67], '<=': [0x67, 0x12]}
VALUES = {'true': 0x73, 'false': 0x74, 'null': 0x75, 'undefined': 0x76, '_global': 0x71}


class Parser:
    """Text to a tree: tuples of (kind, line, ...)."""
    def __init__(self, text, name):
        self.name, self.tokens, self.i, at = name, [], 0, 0
        while at < len(text):
            m = TOKEN.match(text, at); line = text.count('\n', 0, at) + 1
            if not m: raise SystemExit(f'{name}:{line}: cannot read {text[at:at + 20]!r}')
            if m.lastgroup: self.tokens.append((m.lastgroup, m.group(m.lastgroup), line))
            at = m.end()
        self.tokens.append(('end', 'the end', text.count('\n') + 1))

    def line(self): return self.tokens[self.i][2]
    def fail(self, why): raise SystemExit(f'{self.name}:{self.line()}: {why}')
    def at(self, *values): return self.tokens[self.i][0] in ('op', 'name') and self.tokens[self.i][1] in values

    def take(self, want):
        if not self.at(want): self.fail(f'{want!r} expected, not {self.tokens[self.i][1]!r}')
        self.i += 1

    def maybe(self, want):
        found = self.at(want); self.i += found; return found

    def word(self):
        kind, value, _ = self.tokens[self.i]
        if kind != 'name': self.fail(f'a name expected, not {value!r}')
        self.i += 1; return value

    def listed(self, end, item):
        out = []
        while not self.maybe(end):
            out.append(item())
            if not self.at(end): self.take(',')
        return out

    def program(self):
        out = []
        while self.tokens[self.i][0] != 'end': out.append(self.statement())
        return ('block', 1, out)

    def statement(self):
        line = self.line()
        if self.maybe('{'):
            out = []
            while not self.maybe('}'): out.append(self.statement())
            return ('block', line, out)
        if self.maybe(';'): return ('block', line, [])
        if self.maybe('if'):
            self.take('('); test = self.expression(); self.take(')'); yes = self.statement()
            return ('if', line, test, yes, self.statement() if self.maybe('else') else None)
        if self.maybe('while'):
            self.take('('); test = self.expression(); self.take(')'); return ('while', line, test, self.statement(), None)
        if self.maybe('for'):
            self.take('('); first = self.simple(); self.take(';'); test = self.expression(); self.take(';'); step = self.simple(); self.take(')')
            return ('block', line, [first, ('while', line, test, self.statement(), step)])
        if self.maybe('return'): out = ('return', line, None if self.at(';') else self.expression())
        else: out = self.simple()
        self.take(';'); return out

    def simple(self):
        line = self.line()
        if self.maybe('var'): name = self.word(); return ('var', line, name, self.expression() if self.maybe('=') else ('name', line, 'undefined'))
        to = self.expression()
        for op in ('=', '+=', '-=', '++', '--'):
            if self.maybe(op):
                if to[0] not in ('name', 'member'): self.fail('nothing that can be assigned to')
                value = ('num', line, 1) if op in ('++', '--') else self.expression()
                return ('set', line, to, value if op == '=' else ('two', line, op[0], to, value))
        return ('do', line, to)

    def expression(self, least=0):
        line = self.line(); left = self.single()
        while self.tokens[self.i][0] == 'op' and RANK.get(self.tokens[self.i][1], 0) > least:
            op = self.tokens[self.i][1]; self.i += 1; left = ('two', line, op, left, self.expression(RANK[op]))
        if least == 0 and self.maybe('?'):
            yes = self.expression(); self.take(':'); left = ('choice', line, left, yes, self.expression())
        return left

    def single(self):
        kind, value, line = self.tokens[self.i]
        if self.maybe('!'): return ('not', line, self.single())
        if self.maybe('-'):
            of = self.single(); return ('num', line, -of[2]) if of[0] == 'num' else ('two', line, '-', ('num', line, 0), of)
        if kind == 'num': self.i += 1; return ('num', line, float(value) if '.' in value else int(value, 0))
        if kind == 'str':
            self.i += 1; out = ('str', line, re.sub(r'\\(.)', lambda m: {'n': '\n', 't': '\t'}.get(m[1], m[1]), value[1:-1]))
        elif self.maybe('('): out = self.expression(); self.take(')')
        elif self.maybe('['): out = ('array', line, self.listed(']', self.expression))
        elif self.maybe('{'): out = ('object', line, self.listed('}', self.pair))
        elif self.maybe('function'): self.take('('); names = self.listed(')', self.word); out = ('function', line, names, self.statement())
        elif self.maybe('new'):
            of = ('name', line, self.word())
            while self.maybe('.'): of = ('member', line, of, ('str', line, self.word()))
            self.take('('); out = ('new', line, of, self.listed(')', self.expression))
        else: out = ('name', line, self.word())
        while True:
            line = self.line()
            if self.maybe('.'): out = ('member', line, out, ('str', line, self.word()))
            elif self.maybe('['): out = ('member', line, out, self.expression()); self.take(']')
            elif self.maybe('('): out = ('call', line, out, self.listed(')', self.expression))
            else: return out

    def pair(self):
        name = self.word(); self.take(':'); return name, self.expression()


class Script:
    """The translation. code: instructions and what belongs to them, from a place divisible by four. pointers: the places in it that hold an
    offset from its start. texts: the texts it uses, for the table that the first instruction names (its place is filled in by the program)."""
    def __init__(self, text, name='script'):
        self.name, self.code, self.pointers, self.texts, self.behind, self.regs = name, bytearray(), [], [], [], None
        self.put(0x88); self.align(); self.code += bytes(8)
        self.statement(Parser(text, name).program()); self.put(0); self.align(); struct.pack_into('>I', self.code, 4, len(self.texts))
        for place, what in self.behind:                                     # names and lists of parameters, behind the instructions
            self.align(); struct.pack_into('>I', self.code, place, len(self.code)); self.pointers.append(place)
            if isinstance(what, str): self.code += what.encode('latin-1') + b'\0'
            else:
                at = len(self.code); self.code += bytes(8 * len(what))
                for i, n in enumerate(what): struct.pack_into('>I', self.code, at + 8 * i, i + 2); self.behind.append((at + 8 * i + 4, n))
        self.align(); self.pointers.sort()

    def fail(self, node, why): raise SystemExit(f'{self.name}:{node[1]}: {why}')
    def put(self, *b): self.code += bytes(b)
    def align(self): self.code += bytes(-len(self.code) % 4)

    def text(self, t):
        if t not in self.texts: self.texts.append(t)
        return self.texts.index(t)

    def push_text(self, t):
        n = self.text(t); self.put(*([0xA2, n] if n < 256 else [0xA3, n >> 8, n & 255]))

    def named(self, short, long, t):
        """An instruction that names its text in one byte, or the longer way for a text with a higher number."""
        n = self.text(t)
        if n < 256: self.put(short, n)
        else: self.push_text(t); self.put(long)

    def number(self, v):
        if isinstance(v, float): self.put(0xB4); self.code += struct.pack('>f', v)
        elif v in (0, 1): self.put(0x59 + v)
        elif -128 <= v < 128: self.put(0xB5, v & 255)
        elif -32768 <= v < 32768: self.put(0xB6); self.code += struct.pack('>h', v)
        else: self.put(0xB7); self.code += struct.pack('>i', v)

    def jump(self, op, to=None):
        self.put(op); self.align(); p = len(self.code); self.code += struct.pack('>i', 0 if to is None else to - p - 4); return p

    def land(self, p): struct.pack_into('>i', self.code, p, len(self.code) - p - 4)
    def unless(self, test): self.value(test); self.put(0x12); return self.jump(0x9D)
    def keep(self, register): self.put(0x87); self.align(); self.code += struct.pack('>I', register); self.put(0x17)

    def statement(self, s):
        kind = s[0]
        if kind == 'block':
            for x in s[2]: self.statement(x)
        elif kind == 'if':
            no = self.unless(s[2]); self.statement(s[3])
            if s[4]: end = self.jump(0x99); self.land(no); self.statement(s[4]); self.land(end)
            else: self.land(no)
        elif kind == 'while':
            top = len(self.code); no = self.unless(s[2]); self.statement(s[3])
            if s[4]: self.statement(s[4])
            self.jump(0x99, top); self.land(no)
        elif kind == 'return':
            if self.regs is None: self.fail(s, 'return outside a function')
            self.value(s[2] or ('name', s[1], 'undefined')); self.put(0x3E)
        elif kind == 'var':
            if self.regs is None: self.fail(s, 'var outside a function: use _global')
            self.value(s[3]); self.keep(self.regs.setdefault(s[2], len(self.regs) + 1))
        elif kind == 'set':
            to = s[2]
            if to[0] == 'member': self.value(to[2]); self.value(to[3]); self.value(s[3]); self.put(0x4F)
            elif self.regs and to[2] in self.regs and to[2] != 'this': self.value(s[3]); self.keep(self.regs[to[2]])
            else: self.fail(s, f'{to[2]} is not a variable here: use var or _global.{to[2]}')
        else: self.value(s[2]); self.put(0x17)

    def arguments(self, values):
        for v in reversed(values): self.value(v)
        self.number(len(values))

    def value(self, e):
        kind = e[0]
        if kind == 'num': self.number(e[2])
        elif kind == 'str': self.push_text(e[2])
        elif kind == 'name':
            if self.regs and e[2] in self.regs: self.put(0xB9, self.regs[e[2]])
            elif e[2] in VALUES: self.put(VALUES[e[2]])
            else: self.named(0xAE, 0x1C, e[2])
        elif kind == 'member':
            self.value(e[2])
            if e[3][0] == 'str': self.named(0xAF, 0x4E, e[3][2])
            else: self.value(e[3]); self.put(0x4E)
        elif kind == 'call':
            self.arguments(e[3]); of = e[2]
            if of[0] == 'member': self.value(of[2]); self.value(of[3]); self.put(0x52)
            elif of[0] == 'name' and not (self.regs and of[2] in self.regs): self.push_text(of[2]); self.put(0x3D)
            else: self.fail(e, 'only a member or a global function can be called')
        elif kind == 'new':
            self.arguments(e[3]); of = e[2]
            if of[0] == 'member': self.value(of[2]); self.value(of[3]); self.put(0x53)
            else: self.push_text(of[2]); self.put(0x40)
        elif kind == 'array':
            self.arguments(e[2]); self.put(0x42)
        elif kind == 'object':
            for name, v in e[2]: self.push_text(name); self.value(v)
            self.number(len(e[2])); self.put(0x43)
        elif kind == 'not': self.value(e[2]); self.put(0x12)
        elif kind == 'choice':
            no = self.unless(e[2]); self.value(e[3]); end = self.jump(0x99); self.land(no); self.value(e[4]); self.land(end)
        elif kind == 'two' and e[2] in ('&&', '||'):
            self.value(e[3]); self.put(*([0x4C, 0x12] if e[2] == '&&' else [0x4C])); end = self.jump(0x9D); self.put(0x17); self.value(e[4]); self.land(end)
        elif kind == 'two': self.value(e[3]); self.value(e[4]); self.put(*OPS[e[2]])
        elif kind == 'function':
            outer, self.regs = self.regs, {'this': 1}
            for n in e[2]: self.regs[n] = len(self.regs) + 1
            self.put(0x8E); self.align(); head = len(self.code); self.code += bytes(28); self.statement(e[3])
            struct.pack_into('>7I', self.code, head, 0, len(e[2]), len(self.regs) + 1 << 16 | 0x29, 0, len(self.code) - head - 28, 0x98765432, 0x12345678)
            self.behind += [(head, ''), (head + 12, e[2])]; self.regs = outer


def same_names(text, name):
    """The game's player does not tell capitals from small letters in a name, so recomp.popup = ... would replace recomp.Popup."""
    seen = {}
    for m in re.finditer(r'\brecomp\.(\w+)', re.sub(r'//[^\n]*', '', text)):
        if seen.setdefault(m[1].lower(), m[1]) != m[1]: raise SystemExit(f'{name}: recomp.{m[1]} and recomp.{seen[m[1].lower()]} are one name for the game')


def built():
    """The text of menus.inc."""
    out = ['/* Made by tools/menu_script.py from the scripts beside it. Do not change it by hand. */\n']
    for path in sorted(glob.glob(os.path.join(ROOT, 'game', 'menus', '*.as'))):
        name = os.path.splitext(os.path.basename(path))[0]
        with open(path, encoding='utf-8') as f: text = f.read()
        same_names(text, os.path.basename(path))
        s = Script(text, os.path.basename(path))
        quoted = ['"' + t.encode('latin-1').decode('latin-1').replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n').replace('\t', '\\t') + '"' for t in s.texts]
        out.append(f'static const unsigned char {name}_code[] = {{')
        out += ['    ' + ','.join(str(b) for b in s.code[i:i + 40]) + ',' for i in range(0, len(s.code), 40)]
        out.append(f'}};\nstatic const unsigned {name}_pointers[] = {{{",".join(map(str, s.pointers))}}};')
        out.append(f'static const char* const {name}_texts[] = {{\n    ' + ',\n    '.join(quoted) + '};\n')
    return '\n'.join(out)


if __name__ == '__main__':
    target = os.path.join(ROOT, 'game', 'menus', 'menus.inc'); new = built()
    old = open(target, encoding='utf-8').read() if os.path.exists(target) else ''
    if '--check' in sys.argv:
        if new != old: raise SystemExit('game/menus/menus.inc is out of date: run tools/menu_script.py')
        print('menus.inc is up to date')
    else:
        with open(target, 'w', encoding='utf-8', newline='\n') as f: f.write(new)
        print(f'{target}: {len(new)} characters')
