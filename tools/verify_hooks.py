#!/usr/bin/env python3
"""
verify_hooks.py - check everything the mod hooks against the Broma bindings it is built with
(Geode 6.0.0, Geometry Dash 2.2091).

    python tools/verify_hooks.py [--bro PATH/GeometryDash.bro] [--root PROJECT_DIR]
                                 [--no-table] [--no-spec] [--no-glue] [-q]

If --bro is not given, $GEODE_SDK is searched for .../2.2091/GeometryDash.bro.

Three checks, all on by default:

  table  tools/hook_table.json - the candidate list of Phase 0: the class and a method with that name AND those
         parameter types exist; hookable=true needs a concrete `win 0x...` address (not `inline`, not missing),
         hookable=false is checked the other way round.
  spec   src/core/rec/hook_spec.hpp (kHookSpecs and kLifecycleHooks) - the same for every function the mod hooks.
  glue   src/gd/*.cpp - every `$modify` method must be a row of that table with the same class, function name,
         parameter types and return type as the bindings (Geode does NOT hook a `$modify` method whose signature
         differs from the bindings - it is silently ignored), it must open the scope of ITS OWN Hook id
         (LTL_SCOPE, or LTL_BOUNDARY for a Boundary row), and it must call the original exactly once. Every row of
         the table must have a method.

Exit code: 0 = no FAIL line, 1 = at least one FAIL, 2 = bindings not found.
"""
import argparse
import glob
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import broma  # noqa: E402
from broma import canon_type, clean_type, split_top  # noqa: E402

DEFAULT_VERSION = '2.2091'

class Report:
    def __init__(self, quiet):
        self.quiet = quiet
        self.ok = self.warn = self.fail = 0

    def good(self, msg):
        self.ok += 1
        if not self.quiet:
            print(f'OK    {msg}')

    def warning(self, msg):
        self.warn += 1
        print(f'WARN  {msg}')

    def bad(self, msg):
        self.fail += 1
        print(f'FAIL  {msg}')

def find_bro(version):
    sdk = os.environ.get('GEODE_SDK', '')
    hits = glob.glob(os.path.join(sdk, '**', version, 'GeometryDash.bro'), recursive=True) if sdk else []
    return hits[0] if hits else None

def types_of(params_text):
    raw = params_text.strip()
    return [clean_type(p) for p in split_top(raw) if clean_type(p) != 'void'] if raw else []

def fmt(cls, name, params):
    return f"{cls}::{name}({', '.join(params)})"

# ---------------------------------------------------------------------------------------------------------
# one function against the bindings
# ---------------------------------------------------------------------------------------------------------

def lookup(classes, cls, name, params, rep, tag):
    """The Broma function `cls::name(params)`, or None after reporting why not."""
    if cls not in classes:
        rep.bad(f'{tag}: class not found in the bindings')
        return None
    cands = classes[cls].find(name, params)
    if not cands:
        same = [f.params for f in classes[cls].funcs if f.name == name]
        hint = f' (same name, other parameter lists: {same})' if same else ''
        rep.bad(f'{tag}: no such method{hint}')
        return None
    if len(cands) > 1:
        rep.bad(f'{tag}: {len(cands)} overloads match; the parameter list does not tell them apart')
        return None
    return cands[0]

# ---------------------------------------------------------------------------------------------------------
# check 1: tools/hook_table.json
# ---------------------------------------------------------------------------------------------------------

def check_table(classes, path, rep):
    print(f'-- table: {path}')
    entries = json.load(open(path, encoding='utf-8'))['entries']
    for e in entries:
        tag = fmt(e['cls'], e['name'], e['params'])
        f = lookup(classes, e['cls'], e['name'], e['params'], rep, tag)
        if f is None:
            continue
        concrete = f.win is not None and f.win.startswith('0x')
        if e['hookable'] and not f.hookable_on_windows:
            rep.bad(f'{tag}: table says hookable but the Windows binding is {f.win!r}')
        elif not e['hookable'] and concrete:
            rep.warning(f'{tag}: table says NOT hookable but the bindings now give {f.win} - update the table')
        elif e.get('ret') and canon_type(e['ret']) != canon_type(f.ret):
            rep.warning(f'{tag}: return type {f.ret!r} in the bindings, {e["ret"]!r} in the table')
        elif concrete and e.get('win') and e['win'].lower() != f.win.lower():
            rep.warning(f'{tag}: address {f.win} differs from the docs snapshot {e["win"]} (signature OK; other bindings build)')
        else:
            rep.good(f'{tag}  win={f.win}')

# ---------------------------------------------------------------------------------------------------------
# check 2: src/core/rec/hook_spec.hpp
# ---------------------------------------------------------------------------------------------------------

SPEC_ROW = re.compile(
    r'\{\s*Hook::(\w+)\s*,\s*"(\w+)"\s*,\s*"(\w+)"\s*,\s*"([^"]*)"\s*,\s*Role::(\w+)\s*,\s*[^,]+?\s*,\s*Gesture::(\w+)\s*,\s*[^}]+?\s*\}')
LIFE_ROW = re.compile(r'\{\s*"(\w+)"\s*,\s*"(\w+)"\s*,\s*"([^"]*)"\s*,\s*"([^"]*)"\s*\}')

class Row:
    def __init__(self, kind, cls, name, params, hook_id=None, role=None):
        self.kind = kind          # 'spec' | 'life'
        self.cls, self.name, self.params = cls, name, params
        self.hook_id, self.role = hook_id, role
        self.matched = []         # glue methods

    def tag(self):
        return fmt(self.cls, self.name, self.params)

def read_spec(path):
    src = broma.strip_comments(open(path, encoding='utf-8').read())
    a = src.index('kHookSpecs')
    b = src.index('kLifecycleHooks')
    rows = []
    for m in SPEC_ROW.finditer(src[a:b]):
        rows.append(Row('spec', m.group(2), m.group(3), types_of(m.group(4)), hook_id=m.group(1), role=m.group(5)))
    for m in LIFE_ROW.finditer(src[b:]):
        rows.append(Row('life', m.group(1), m.group(2), types_of(m.group(3))))
    return rows

def check_spec(classes, rows, rep):
    print('-- spec: src/core/rec/hook_spec.hpp')
    seen = set()
    for r in rows:
        key = (r.cls, r.name, tuple(canon_type(p) for p in r.params))
        if key in seen:
            rep.bad(f'{r.tag()}: listed twice')
            continue
        seen.add(key)
        f = lookup(classes, r.cls, r.name, r.params, rep, r.tag())
        if f is None:
            continue
        if not f.hookable_on_windows:
            rep.bad(f'{r.tag()}: no concrete Windows address in the bindings (win={f.win!r}, attributes={f.attrs!r}); Geode cannot hook it')
        else:
            rep.good(f'{r.tag()}  win={f.win}  returns {f.ret}')

# ---------------------------------------------------------------------------------------------------------
# check 3: src/gd/*.cpp
# ---------------------------------------------------------------------------------------------------------

MODIFY_RE = re.compile(r'\bclass\s+\$modify\(\s*(\w+)\s*,\s*(\w+)\s*\)\s*\{')
SCOPE_RE = re.compile(r'\bLTL_(SCOPE|BOUNDARY)\(\s*(\w+)\s*\)')

class GlueMethod:
    def __init__(self, path, derived, base, name, ret, params, body):
        self.path, self.derived, self.base, self.name = path, derived, base, name
        self.ret, self.params = ret, params
        self.scopes = SCOPE_RE.findall(body)                                     # [(SCOPE|BOUNDARY, HookId)]
        self.original_calls = len(re.findall(rf'\b{re.escape(base)}::{re.escape(name)}\s*\(', body))

    def tag(self):
        return f'{os.path.basename(self.path)}: {self.derived}::{self.name}'

# Statements in a $modify class body that are not data members.
NOT_A_MEMBER = re.compile(r'^(using|typedef|friend|static_assert|public|private|protected)\b')

def read_glue(src_dir):
    """The $modify methods of src/gd/*.cpp. Data members of a $modify class are collected in `methods.members`
    (a $modify class is NOT a real class: it is laid over the game's object, so a member would read memory that
    belongs to something else; per-object data goes into `struct Fields`)."""
    methods = []
    methods_members = []
    for path in sorted(glob.glob(os.path.join(src_dir, 'gd', '*.cpp'))):
        src = broma.strip_comments(open(path, encoding='utf-8').read())
        src = re.sub(r'(?m)^[ \t]*#.*$', '', src)  # platform guards (#ifndef GEODE_IS_IOS) are not part of a signature
        for m in MODIFY_RE.finditer(src):
            end = broma.match_brace(src, m.end() - 1)
            for text, brace in broma.parse_statements(src[m.end():end]):
                if brace is None:
                    t = re.sub(r'\b(public|private|protected)\s*:', '', text).strip()
                    if t and '(' not in t and not NOT_A_MEMBER.match(t):
                        methods_members.append((path, m.group(1), t))
                    continue
                fm = broma.FUNC_RE.match(text)
                if not fm:
                    continue
                params = types_of(fm.group('params'))
                methods.append(GlueMethod(path, m.group(1), m.group(2), fm.group('name'), clean_type(fm.group('ret')), params, brace))
    result = GlueMethods(methods)
    result.members = methods_members
    return result

class GlueMethods(list):
    members = []

# Hooks that are not recorder hooks (no row in the table, no scope): they are only checked against the bindings.
# hooks that are not recorder rows: a safety fix, and the pause-menu button (UI only)
SAFETY_HOOK_FILES = {'song_layer_guard.cpp', 'editor_button.cpp'}

def check_safety_hook(classes, g, rep):
    problems = []
    f = classes.get(g.base).find(g.name, g.params) if g.base in classes else []
    if len(f) != 1:
        problems.append(f'{fmt(g.base, g.name, g.params)} is not exactly one function of the bindings')
    else:
        if canon_type(f[0].ret) != canon_type(g.ret):
            problems.append(f'returns {g.ret!r} but the bindings say {f[0].ret!r} (Geode would silently not hook it)')
        if not f[0].hookable_on_windows:
            problems.append(f'the bindings have no concrete Windows address (win={f[0].win!r})')
    if g.scopes:
        problems.append(f'is a safety hook but opens a recorder scope: {g.scopes}')
    if g.original_calls != 1:
        problems.append(f'calls {g.base}::{g.name} {g.original_calls} times (must be exactly once)')
    if problems:
        for p in problems:
            rep.bad(f'{g.tag()}({", ".join(g.params)}): {p}')
    else:
        rep.good(f'{g.tag()}({", ".join(g.params)}) -> {g.ret}   safety / UI hook (not a recorder row)')

def check_glue(classes, rows, methods, rep):
    print('-- glue: src/gd/*.cpp ($modify classes)')
    for path, derived, text in getattr(methods, 'members', []):
        rep.bad(f'{os.path.basename(path)}: $modify class {derived} declares a data member ({text!r}): not allowed, use `struct Fields`')
    for g in methods:
        if os.path.basename(g.path) in SAFETY_HOOK_FILES:
            check_safety_hook(classes, g, rep)
            continue
        key = (g.base, g.name, tuple(canon_type(p) for p in g.params))
        row = next((r for r in rows if (r.cls, r.name, tuple(canon_type(p) for p in r.params)) == key), None)
        if row is None:
            rep.bad(f'{g.tag()}({", ".join(g.params)}): hooks {fmt(g.base, g.name, g.params)}, which is not a row of hook_spec.hpp')
            continue
        row.matched.append(g)
        problems = []
        f = classes.get(g.base).find(g.name, g.params) if g.base in classes else []
        if len(f) != 1:
            problems.append(f'{fmt(g.base, g.name, g.params)} is not exactly one function of the bindings')
        else:
            if canon_type(f[0].ret) != canon_type(g.ret):
                problems.append(f'returns {g.ret!r} but the bindings say {f[0].ret!r} (Geode would silently not hook it)')
            if not f[0].hookable_on_windows:
                problems.append(f'the bindings have no concrete Windows address (win={f[0].win!r})')
        if row.kind == 'spec':
            want_kind = 'BOUNDARY' if row.role == 'Boundary' else 'SCOPE'
            if g.scopes != [(want_kind, row.hook_id)]:
                problems.append(f'must open exactly one LTL_{want_kind}({row.hook_id}), found {g.scopes}')
        elif g.scopes:
            problems.append(f'is a lifecycle hook but opens a scope: {g.scopes}')
        if g.original_calls != 1:
            problems.append(f'calls {g.base}::{g.name} {g.original_calls} times (must be exactly once)')
        if problems:
            for p in problems:
                rep.bad(f'{g.tag()}({", ".join(g.params)}): {p}')
        else:
            rep.good(f'{g.tag()}({", ".join(g.params)}) -> {g.ret}   row {row.hook_id or "lifecycle"}')
    for r in rows:
        if len(r.matched) == 0:
            rep.bad(f'{r.tag()}: row has no $modify method in src/gd')
        elif len(r.matched) > 1:
            rep.bad(f'{r.tag()}: hooked by {len(r.matched)} methods: {[m.tag() for m in r.matched]}')

# ---------------------------------------------------------------------------------------------------------

def main():
    ap = argparse.ArgumentParser(description='Check the hooks of the mod against the Geode bindings.')
    ap.add_argument('--bro', help='path to GeometryDash.bro (default: search $GEODE_SDK for .../%s/GeometryDash.bro)' % DEFAULT_VERSION)
    ap.add_argument('--root', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'), help='project directory')
    ap.add_argument('--no-table', action='store_true')
    ap.add_argument('--no-spec', action='store_true')
    ap.add_argument('--no-glue', action='store_true')
    ap.add_argument('-q', '--quiet', action='store_true', help='print only WARN / FAIL lines')
    args = ap.parse_args()

    bro = args.bro or find_bro(DEFAULT_VERSION)
    if not bro or not os.path.exists(bro):
        print(f'Cannot find GeometryDash.bro for {DEFAULT_VERSION}. Pass --bro PATH or set GEODE_SDK.')
        return 2
    root = os.path.abspath(args.root)
    classes = broma.load_classes(bro)
    print(f'bindings: {bro}\nclasses parsed: {len(classes)}\nproject: {root}\n')

    rep = Report(args.quiet)
    if not args.no_table:
        check_table(classes, os.path.join(root, 'tools', 'hook_table.json'), rep)
    rows = read_spec(os.path.join(root, 'src', 'core', 'rec', 'hook_spec.hpp'))
    if not args.no_spec:
        check_spec(classes, rows, rep)
    if not args.no_glue:
        methods = read_glue(os.path.join(root, 'src'))
        check_glue(classes, rows, methods, rep)
        print(f'   {len(rows)} table rows, {len(methods)} $modify methods')
    print(f'\n{rep.ok} OK, {rep.warn} WARN, {rep.fail} FAIL')
    return 1 if rep.fail else 0

if __name__ == '__main__':
    sys.exit(main())
