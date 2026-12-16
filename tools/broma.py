#!/usr/bin/env python3
"""
broma.py - a small reader for the Geode bindings (Broma) files, shared by tools/verify_hooks.py and
tools/gdstub/gen.py.

It understands exactly what the mod needs:
  * `class Name : Base, Base2 { ... }` (attributes before `class` are ignored),
  * member functions: virtual / static, return type, parameter types (names and defaults dropped),
    the Windows binding (`win 0x...`, `win inline`, none = missing), in-place bodies, [[attributes]],
  * member variables `Type m_name;` (members inside platform blocks such as `android, ios { ... }` are skipped).

It is a reader for this project's checks, not a general Broma implementation. Everything it cannot read it
skips; callers that need a particular function treat "not found" as an error.
"""
import re

# ---------------------------------------------------------------------------------------------------------
# text helpers
# ---------------------------------------------------------------------------------------------------------

def strip_comments(s):
    s = re.sub(r'/\*.*?\*/', lambda m: re.sub(r'[^\n]', ' ', m.group(0)), s, flags=re.S)
    return re.sub(r'//[^\n]*', '', s)

def match_brace(s, i):
    """s[i] == '{' -> index of the matching '}'."""
    depth = 0
    for j in range(i, len(s)):
        if s[j] == '{':
            depth += 1
        elif s[j] == '}':
            depth -= 1
            if depth == 0:
                return j
    raise ValueError("unbalanced braces")

def split_top(s, sep=','):
    """Split on `sep` outside (), <>, []."""
    out, depth, cur = [], 0, ''
    for ch in s:
        if ch in '(<[':
            depth += 1
        elif ch in ')>]':
            depth -= 1
        if ch == sep and depth == 0:
            out.append(cur)
            cur = ''
        else:
            cur += ch
    if cur.strip():
        out.append(cur)
    return out

# ---------------------------------------------------------------------------------------------------------
# types
# ---------------------------------------------------------------------------------------------------------

TYPE_WORDS = {'int', 'float', 'char', 'bool', 'double', 'long', 'short', 'unsigned', 'signed', 'const',
              'void', 'uchar', 'uint', 'ushort', 'ulong', 'size_t', 'auto'}

def clean_type(t):
    """A parameter or return type as written, without the parameter name and default value, with tidy
    spacing: `std::string const&`, `cocos2d::CCPoint`, `GameObject*`."""
    t = re.sub(r'\s*=\s*.*$', '', t.strip(), flags=re.S)
    t = re.sub(r'\s+', ' ', t)
    m = re.match(r'^(?P<ty>.*[*&])\s*(?P<nm>[A-Za-z_]\w*)$', t)       # `T* name`, `T const& name`
    if m:
        t = m.group('ty')
    else:
        toks = t.split(' ')
        if len(toks) >= 2 and re.fullmatch(r'[A-Za-z_]\w*', toks[-1]) and toks[-1] not in TYPE_WORDS:
            toks = toks[:-1]                                         # `cocos2d::CCPoint position`
        t = ' '.join(toks)
    t = re.sub(r'\s*([*&])\s*', r'\1', t)
    t = re.sub(r'([*&])(?=[*&])', r'\1', t)
    t = re.sub(r'\s*::\s*', '::', t)
    t = re.sub(r'\s*<\s*', '<', t)
    t = re.sub(r'\s*>\s*', '>', t)
    t = re.sub(r'\s*,\s*', ', ', t)
    return t.strip()

def canon_type(t):
    """A comparison key: two spellings of the same C++ type give the same key.
    `const T&` == `T const&`; cocos2d:: / cocos2d::extension:: qualification is dropped (the glue writes
    `CCPoint` under `using namespace cocos2d`, the bindings write `cocos2d::CCPoint`)."""
    t = clean_type(t)
    t = re.sub(r'\bcocos2d::(extension::)?', '', t)
    t = re.sub(r'\bgd::string\b', 'std::string', t)
    m = re.match(r'^const\s+(.*?)([*&]*)$', t)                       # leading const -> trailing const
    if m and not re.search(r'\bconst\b', m.group(1)):
        t = m.group(1).strip() + ' const' + m.group(2)
    return re.sub(r'\s+', '', t)

# ---------------------------------------------------------------------------------------------------------
# class bodies
# ---------------------------------------------------------------------------------------------------------

def parse_statements(body, with_bodies=False):
    """Top-level statements of a class body. A statement ends at ';' or at the '}' that closes an in-place
    body / block. Yields (text_before_brace, brace_text_or_None)."""
    i, n, cur = 0, len(body), ''
    while i < n:
        ch = body[i]
        if ch == '{':
            j = match_brace(body, i)
            yield cur.strip(), body[i:j + 1]
            cur = ''
            i = j + 1
            if i < n and body[i] == ';':
                i += 1
            continue
        if ch == ';':
            yield cur.strip(), None
            cur = ''
            i += 1
            continue
        cur += ch
        i += 1
    if cur.strip():
        yield cur.strip(), None

FUNC_RE = re.compile(
    r'^(?P<pre>(?:(?:virtual|static|callback|inline)\s+)*)'
    r'(?P<ret>[^()=]+?)\s+(?P<name>~?[A-Za-z_]\w*)\s*\((?P<params>.*)\)\s*(?P<const>const)?\s*'
    r'(?:=\s*(?P<addrs>.*?))?\s*$', re.S)

FIELD_RE = re.compile(r'^(?P<type>[^=()]+?)\s+(?P<name>[A-Za-z_]\w*)\s*(?P<arr>\[[^\]]*\])?\s*$', re.S)

class Func:
    def __init__(self, name, ret, params, virtual, static, const, win, has_body, attrs):
        self.name = name
        self.ret = ret                  # clean_type
        self.params = params            # [clean_type]
        self.virtual = virtual
        self.static = static
        self.const = const
        self.win = win                  # '0x...' | 'inline' | 'inline-body' | None (no Windows binding)
        self.has_body = has_body
        self.attrs = attrs              # text of [[...]] in front of the function

    def key(self):
        return (self.name, tuple(canon_type(p) for p in self.params))

    @property
    def hookable_on_windows(self):
        return bool(self.win and self.win.startswith('0x')) and 'unhookable' not in self.attrs

    def sig(self, cls=None):
        head = f'{cls}::' if cls else ''
        return f"{self.ret} {head}{self.name}({', '.join(self.params)})"

class Field:
    def __init__(self, type_, name, array):
        self.type = type_
        self.name = name
        self.array = array or ''

class Klass:
    def __init__(self, name, bases):
        self.name = name
        self.bases = bases
        self.funcs = []
        self.fields = []

    def find(self, name, params):
        """The overload `name(params)`; `params` are compared with canon_type."""
        want = tuple(canon_type(p) for p in params)
        return [f for f in self.funcs if f.name == name and tuple(canon_type(p) for p in f.params) == want]

def parse_class_body(klass, body):
    for text, brace in parse_statements(body):
        attrs = ' '.join(re.findall(r'\[\[.*?\]\]', text, flags=re.S))
        text = re.sub(r'\[\[.*?\]\]', '', text, flags=re.S).strip()
        if not text:
            continue
        if '(' not in text:
            if brace is not None or '=' in text:
                continue                                          # PAD = ..., platform blocks `android, ios { ... }`
            m = FIELD_RE.match(text)
            if m and m.group('name') not in ('PAD',):
                klass.fields.append(Field(clean_type(m.group('type')), m.group('name'), m.group('arr')))
            continue
        m = FUNC_RE.match(text)
        if not m:
            continue                                              # constructors have no return type
        if m.group('name').startswith('~') or m.group('ret').strip() in ('virtual', 'static', 'inline', 'callback'):
            continue                                              # `virtual ~X()`: the regex takes `virtual` for the return type
        raw = m.group('params').strip()
        params = [clean_type(p) for p in split_top(raw)] if raw else []
        params = [p for p in params if p != 'void']
        addrs = m.group('addrs') or ''
        w = re.search(r'\bwin\s+(0x[0-9a-fA-F]+|inline)', addrs)
        win = w.group(1) if w else None
        has_body = brace is not None
        if win is None and has_body:
            win = 'inline-body'                                   # defined in place, for every platform
        elif win is None and re.fullmatch(r'\s*inline\s*', addrs):
            win = 'inline'                                        # `= inline;` : inline on every platform
        pre = m.group('pre')
        klass.funcs.append(Func(m.group('name'), clean_type(m.group('ret')), params, 'virtual' in pre, 'static' in pre,
                                bool(m.group('const')), win, has_body, attrs))

def load_classes(path):
    """{class name: Klass}. Classes that appear twice are merged."""
    src = strip_comments(open(path, encoding='utf-8', errors='replace').read())
    classes = {}
    for m in re.finditer(r'\b(?:class|struct)\s+([A-Za-z_][\w:]*)\s*(?::([^{;]*))?\{', src):
        start = m.end() - 1
        end = match_brace(src, start)
        name = m.group(1)
        bases = []
        if m.group(2):
            for b in split_top(m.group(2)):
                b = re.sub(r'\b(public|private|protected|virtual)\b', '', b).strip()
                if b:
                    bases.append(b)
        k = classes.setdefault(name, Klass(name, bases))
        if not k.bases:
            k.bases = bases
        parse_class_body(k, src[start + 1:end])
    return classes

def class_chain(classes, name):
    """name and all its bases that are Broma classes, derived first."""
    out, seen, todo = [], set(), [name]
    while todo:
        n = todo.pop(0)
        if n in seen:
            continue
        seen.add(n)
        out.append(n)
        k = classes.get(n)
        if k:
            todo.extend(k.bases)
    return out
