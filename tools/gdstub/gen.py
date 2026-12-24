#!/usr/bin/env python3
"""
gdstub/gen.py - compile the Geometry Dash glue (src/gd/*.cpp, src/main.cpp) WITHOUT the game or the Geode build.

Why: the real Geode build needs the Windows SDK, the Geode CLI and a network. What can still be checked, and is
the part where a mistake costs the most (a hook that is silently not installed; a wrong member name), is this:

  * Geode decides whether a `$modify` method overrides a game function with Resolve / Unique from
    geode/modify/Traits.hpp. A method whose parameter or return types differ from the bindings by one token is
    NOT hooked and nothing says so. This script compiles the glue against the REAL Traits.hpp (symlinked, not
    copied) and asserts for every `$modify` method that Geode's own test says "different" for exactly the
    intended overload and for no other overload of that name.
  * The class declarations come from the REAL 2.2091 Broma file: every member function with its exact parameter
    and return types, plus the member variables the glue reads - so a misspelt or mistyped `m_xxx`, a wrong
    function call or a wrong base class is a compile error here.
  * The generated per-class `modify` headers contain the same macros the real generated ones use
    (GEODE_APPLY_MODIFY_FOR_FUNCTION and the *_ERROR_INLINE / _DEFINED / _UNHOOKABLE variants), so "hooking an
    inline function" is a compile error here exactly as it is in a real build.
  * The real Prelude.hpp (the `geode::prelude` using-directives) and the real Enums.hpp are used as they are.

What is NOT checked: anything that needs the game running; the stand-ins for cocos2d and Geode in
tests/gdstub/include are written by hand from the v6.0.0 headers (each signature carries the header line it was
copied from), so a wrong stand-in could hide an error or invent one.

    python3 tools/gdstub/gen.py [--sdk DIR] [--cxx clang++] [--out build/gdstub] [--keep-going]

Exit code 0 = everything compiled and every assertion held.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
import broma  # noqa: E402
import verify_hooks as vh  # noqa: E402
from broma import canon_type  # noqa: E402

BRO_VERSION = '2.2091'

# GD classes the glue names (besides the classes it hooks); their bases are added automatically.
ROOT_CLASSES = ['LevelEditorLayer', 'EditorUI', 'EditorPauseLayer', 'GJBaseGameLayer', 'GameObject', 'GJGameLevel',
                'LevelSettingsObject', 'UndoObject', 'GameObjectCopy', 'LocalLevelManager',
                'ObjectToolbox',  # (Phase 5: the replay layer asks it which sprite frame an object type has)
                'TextGameObject', 'AnimatedGameObject', 'CCAnimatedSprite', 'GJSpriteColor', 'GameToolbox', 'GameManager', 'LevelEditorLayer', 'FLAlertLayer', 'ButtonSprite', 'CCMenuItemSpriteExtra',
                'CustomSongLayer', 'SongSelectNode', 'LevelSettingsLayer', 'GJGroundLayer']  # (object_book: the game's own picture of an object type)

# Glue translation units that are compiled (src/gd/replay_proto.cpp is the Phase 0 benchmark: it needs far more of
# cocos2d than a stand-in covers; src/gd/seh.cpp is compiled separately for Windows).
GLUE_UNITS = ['src/gd/hooks_editor.cpp', 'src/gd/editor_lifecycle.cpp', 'src/gd/recorder_host.cpp',
              'src/gd/gd_model.cpp', 'src/gd/replay_layer.cpp', 'src/gd/selftest_p5.cpp',
              'src/gd/chrome_node.cpp', 'src/gd/viewer_controller.cpp', 'src/gd/viewer_input.cpp', 'src/gd/viewer_window.cpp',
              'src/gd/settings_host.cpp', 'src/gd/object_book.cpp', 'src/gd/open_job.cpp', 'src/gd/export_host.cpp', 'src/gd/export_runner.cpp', 'src/gd/export_panel.cpp', 'src/gd/area_select.cpp', 'src/gd/popup_probe.cpp', 'src/gd/ground_probe.cpp', 'src/gd/song_layer_guard.cpp', 'src/main.cpp']

# Glue whose `m_xxx` names are its OWN members, not game fields: they are not looked up in the Broma classes.
OWN_MEMBER_FILES = {'src/gd/replay_layer.cpp', 'src/gd/replay_layer.hpp', 'src/gd/object_book.hpp', 'src/gd/open_job.cpp', 'src/gd/open_job.hpp', 'src/gd/export_host.cpp', 'src/gd/export_host.hpp', 'src/gd/export_runner.cpp', 'src/gd/export_runner.hpp',  'src/gd/selftest_p5.cpp', 'src/gd/selftest_p5.hpp',
                    'src/gd/chrome_node.cpp', 'src/gd/chrome_node.hpp', 'src/gd/viewer_controller.cpp',
                    'src/gd/viewer_controller.hpp', 'src/gd/viewer_input.cpp', 'src/gd/viewer_input.hpp',
                    'src/gd/viewer_window.cpp', 'src/gd/viewer_window.hpp', 'src/gd/popup_probe.cpp', 'src/gd/popup_probe.hpp'}

BUILTIN = {'int', 'unsigned', 'signed', 'short', 'long', 'char', 'float', 'double', 'bool', 'void', 'const',
           'volatile', 'size_t', 'wchar_t', 'auto', 'uint8_t', 'uint16_t', 'uint32_t', 'uint64_t', 'int8_t',
           'int16_t', 'int32_t', 'int64_t', 'time_t', 'ptrdiff_t', 'intptr_t', 'uintptr_t', 'struct', 'class', 'enum'}

# Names the hand-written stand-ins define as something other than a class (a forward `class X;` would clash).
STUB_NOT_CLASSES = {'cocos2d::SEL_SCHEDULE', 'cocos2d::ccArray', 'cocos2d::enumKeyCodes'}

# ---------------------------------------------------------------------------------------------------------------------

def read(path):
    with open(path, encoding='utf-8', errors='replace') as f:
        return f.read()

def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)

def link(target, link_path):
    os.makedirs(os.path.dirname(link_path), exist_ok=True)
    if os.path.lexists(link_path):
        os.remove(link_path)
    os.symlink(target, link_path)

def type_tokens(t):
    """Qualified identifiers inside a type, in order, with whether a '<' follows."""
    return [(m.group(1), m.group(2) == '<') for m in re.finditer(r'([A-Za-z_]\w*(?:::[A-Za-z_]\w*)*)\s*(<?)', t)]

def enum_like_names(enums_text):
    names = set(re.findall(r'\b(?:enum\s+class|enum\s+struct|enum|struct|class|union)\s+(\w+)', enums_text))
    names |= set(re.findall(r'\busing\s+(\w+)\s*=', enums_text))
    return names

# ---------------------------------------------------------------------------------------------------------------------
# the generated class declarations
# ---------------------------------------------------------------------------------------------------------------------

def emission_order(classes, roots):
    """Roots and their Broma bases, bases first."""
    order, seen = [], set()
    def visit(name):
        if name in seen or name not in classes:
            return
        seen.add(name)
        for b in classes[name].bases:
            visit(b)
        order.append(name)
    for r in roots:
        visit(r)
    return order

def func_key(f):
    return (f.name, tuple(canon_type(p) for p in f.params), f.const)

def emit_classes(classes, order, used_fields, enum_names, stub_types):
    problems = []
    unknown_cls, unknown_ns = set(), {}
    def note_type(t, where):
        for tok, templ in type_tokens(t):
            if tok in BUILTIN or tok.startswith('std::') or tok in classes or tok in enum_names or tok in STUB_NOT_CLASSES:
                continue
            if tok.split('::')[-1] in BUILTIN:
                continue
            if templ:
                problems.append(f'{where}: unknown template {tok!r} in {t!r}')
                continue
            if '::' in tok:
                ns, _, name = tok.rpartition('::')
                unknown_ns.setdefault(ns, set()).add(name)
            else:
                unknown_cls.add(tok)
    body = []
    for name in order:
        k = classes[name]
        bases = []
        for b in k.bases:
            if b in classes:
                bases.append('public ' + b)
            elif b.startswith('cocos2d::') and b in stub_types:
                bases.append('public ' + b)
            else:
                problems.append(f'{name}: base class {b!r} is neither a Broma class nor a stand-in (tests/gdstub/include/cocos2d_stub.hpp)')
        lines = [f'class {name}' + (' : ' + ', '.join(bases) if bases else '') + ' {', 'public:']
        for fld in k.fields:
            if fld.name in used_fields:
                note_type(fld.type, f'{name}::{fld.name}')
                lines.append(f'\t{fld.type} {fld.name}{fld.array};')
        seen = set()
        for f in k.funcs:
            if func_key(f) in seen:
                continue
            seen.add(func_key(f))
            for t in [f.ret] + f.params:
                note_type(t, f'{name}::{f.name}')
            pre = ('static ' if f.static else '') + ('virtual ' if f.virtual else '')
            lines.append(f"\t{pre}{f.ret} {f.name}({', '.join(f.params)}){' const' if f.const else ''};")
        lines.append('};')
        body.append('\n'.join(lines))
    fwd = ['// forward declarations: every class of the Broma file, and every other name its signatures mention']
    for ns, names in sorted(unknown_ns.items()):
        inner = ' '.join(f'class {n};' for n in sorted(names))
        fwd.append(''.join(f'namespace {part} {{ ' for part in ns.split('::')) + inner + ' ' + '}' * len(ns.split('::')))
    fwd.append(' '.join(f'class {n};' for n in sorted(unknown_cls | {c for c in classes if '::' not in c})))
    head = ('#pragma once\n'
            '// GENERATED by tools/gdstub/gen.py from GeometryDash.bro (GD %s). Do not edit.\n'
            '#if defined(__clang__)\n#pragma clang diagnostic ignored "-Wmismatched-tags"\n#endif\n' % BRO_VERSION)
    return head + '\n'.join(fwd) + '\n\n' + '\n\n'.join(body) + '\n', problems

# ---------------------------------------------------------------------------------------------------------------------
# the generated modify headers (what Geode's codegen writes: ModifyGen.cpp)
# ---------------------------------------------------------------------------------------------------------------------

def emit_modify_header(k):
    out = ['#pragma once', '// GENERATED by tools/gdstub/gen.py: the same checks as the real generated header (codegen/src/ModifyGen.cpp).',
           '#include <Geode/modify/Modify.hpp>', '#include <Geode/binding/gd_classes.hpp>', 'using namespace geode::modifier;', '',
           'namespace geode::modifier {', f'\ttemplate <class Der>', f'\tstruct ModifyDerive<Der, {k.name}> {{',
           f'\t\tusing Base = {k.name};', '\t\tusing Derived = Der;', '\t\tModifyDerive() { this->apply(); }', '\t\tvoid apply() {']
    seen = set()
    for f in k.funcs:
        if func_key(f) in seen:
            continue
        seen.add(func_key(f))
        params = ', '.join(f.params)
        if f.win is None:
            continue                                    # no Windows binding: codegen skips it (never hooked)
        if 'unhookable' in f.attrs:
            out.append(f'\t\t\tGEODE_APPLY_MODIFY_FOR_FUNCTION_ERROR_UNHOOKABLE({k.name}, {f.name}, {params})')
        elif f.win == 'inline':
            out.append(f'\t\t\tGEODE_APPLY_MODIFY_FOR_FUNCTION_ERROR_INLINE({k.name}, {f.name}, {params})')
        elif f.win == 'inline-body':
            out.append(f'\t\t\tGEODE_APPLY_MODIFY_FOR_FUNCTION_ERROR_DEFINED({k.name}, {f.name}, {params})')
        else:
            out.append(f'\t\t\tGEODE_APPLY_MODIFY_FOR_FUNCTION({f.win}, Thiscall, {k.name}, {f.name}, {params})')
    out += ['\t\t}', '\t};', '}', '']
    return '\n'.join(out)

# ---------------------------------------------------------------------------------------------------------------------
# the wrappers: a glue file + the assertions about its `$modify` classes
# ---------------------------------------------------------------------------------------------------------------------

DETECT_MACRO = '''\
// Geode's own test (Modify.hpp: GEODE_APPLY_MODIFY_FOR_FUNCTION): `true` = Geode would install a hook for this overload.
#define LTL_DETECT(Derived_, Base_, Name_, ...)                                                              \\
	::geode::modifier::Unique::different<                                                                    \\
		::geode::modifier::Resolve<__VA_ARGS__>::func(&Base_::Name_),                                        \\
		::geode::modifier::Resolve<__VA_ARGS__>::func(&Derived_::Name_)>()
'''

def wrapper_text(src_abs, glue_methods, classes, rows):
    """The glue file plus, for every `$modify` method, what Geode must conclude about it.

    The expectation comes from the hook TABLE (src/core/rec/hook_spec.hpp), not from the method's own signature:
    for the function the table names, Geode's test must say "different" (= it installs a hook), for every other
    overload of that name it must say "not different". A method whose parameter or return types are off by one
    token therefore fails here, which is the whole point."""
    out = ['// GENERATED by tools/gdstub/gen.py. Do not edit.', f'#include "{src_abs}"', '', DETECT_MACRO]
    derived_seen = set()
    n_expect = 0
    for g in glue_methods:
        if (g.derived, g.base) not in derived_seen:
            derived_seen.add((g.derived, g.base))
            out.append(f'template struct geode::modifier::ModifyDerive<{g.derived}, {g.base}>;  // what Geode\'s Modify constructor runs at load time')
    out.append('')
    for g in glue_methods:
        k = classes[g.base]
        wanted = {tuple(canon_type(p) for p in r.params) for r in rows if r.cls == g.base and r.name == g.name}
        if not wanted:                                   # not a table row: verify_hooks.py reports it; assume the method's own signature
            wanted = {tuple(canon_type(p) for p in g.params)}
        for f in [f for f in k.funcs if f.name == g.name]:
            want = tuple(canon_type(p) for p in f.params) in wanted
            params = ''.join(', ' + p for p in f.params)
            what = f'{g.derived}::{g.name}({", ".join(g.params)}) -> {g.ret}'
            if want:
                out.append(f'static_assert(LTL_DETECT({g.derived}, {g.base}, {g.name}{params}), "Geode would NOT hook {g.base}::{g.name}({", ".join(f.params)}) -> {f.ret}: {what} differs from it in a parameter or return type");')
            else:
                out.append(f'static_assert(!LTL_DETECT({g.derived}, {g.base}, {g.name}{params}), "{what} must not be taken for an override of the other overload {g.base}::{g.name}({", ".join(f.params)})");')
            n_expect += 1
    return '\n'.join(out) + '\n', n_expect

# ---------------------------------------------------------------------------------------------------------------------

def run(cmd, cwd):
    p = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    return p.returncode, (p.stdout + p.stderr)

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--sdk', default=os.environ.get('GEODE_SDK_CLONE', '/home/claude/geode-sdk'),
                    help='directory that contains geode/ and bindings/ (default: %(default)s)')
    ap.add_argument('--bro', help='GeometryDash.bro (default: <sdk>/bindings/bindings/%s/GeometryDash.bro)' % BRO_VERSION)
    ap.add_argument('--out', default=os.path.join(ROOT, 'build', 'gdstub'))
    ap.add_argument('--cxx', default='clang++', help='compilers to run, comma separated (default: %(default)s; g++ cannot compile the real Traits.hpp: it rejects explicit specialisation in class scope)')
    ap.add_argument('--std', default='c++23')
    ap.add_argument('--generate-only', action='store_true')
    args = ap.parse_args()

    sdk = os.path.abspath(args.sdk)
    bro = args.bro or os.path.join(sdk, 'bindings', 'bindings', BRO_VERSION, 'GeometryDash.bro')
    enums = os.path.join(sdk, 'bindings', 'bindings', 'include', 'Geode', 'Enums.hpp')
    traits = os.path.join(sdk, 'geode', 'loader', 'include', 'Geode', 'modify', 'Traits.hpp')
    prelude = os.path.join(sdk, 'geode', 'loader', 'include', 'Geode', 'Prelude.hpp')
    for p in (bro, enums, traits, prelude):
        if not os.path.exists(p):
            print(f'missing: {p}')
            return 2

    out = os.path.abspath(args.out)
    gen = os.path.join(out, 'gen')
    overlay = os.path.join(out, 'overlay')
    shutil.rmtree(out, ignore_errors=True)
    link(enums, os.path.join(overlay, 'Geode', 'Enums.hpp'))
    link(traits, os.path.join(overlay, 'Geode', 'modify', 'Traits.hpp'))
    link(prelude, os.path.join(overlay, 'Geode', 'Prelude.hpp'))

    classes = broma.load_classes(bro)
    glue = vh.read_glue(os.path.join(ROOT, 'src'))
    rows = vh.read_spec(os.path.join(ROOT, 'src', 'core', 'rec', 'hook_spec.hpp'))
    sources = ''.join(read(os.path.join(ROOT, p)) for p in GLUE_UNITS if p not in OWN_MEMBER_FILES)
    for p in os.listdir(os.path.join(ROOT, 'src', 'gd')):
        if p.endswith('.hpp') and 'src/gd/' + p not in OWN_MEMBER_FILES:
            sources += read(os.path.join(ROOT, 'src', 'gd', p))
    used_fields = set(re.findall(r'\bm_[A-Za-z0-9_]+', sources))

    missing = [c for c in ROOT_CLASSES if c not in classes]
    if missing:
        print(f'FAIL  classes not in the bindings: {missing}')
        return 1
    order = emission_order(classes, ROOT_CLASSES)
    stub_text = read(os.path.join(ROOT, 'tests', 'gdstub', 'include', 'cocos2d_stub.hpp'))
    stub_types = {'cocos2d::' + n for n in re.findall(r'\b(?:class|struct)\s+(\w+)\s*[:{]', stub_text)}
    text, problems = emit_classes(classes, order, used_fields, enum_like_names(read(enums)), stub_types)
    write(os.path.join(gen, 'Geode', 'binding', 'gd_classes.hpp'), text)
    for name in order:
        write(os.path.join(gen, 'Geode', 'modify', f'{name}.hpp'), emit_modify_header(classes[name]))
    print(f'generated: {len(order)} classes from {bro}')
    print(f'           fields the glue touches: ' + ', '.join(sorted(
        f'{c}::{f.name}' for c in order for f in classes[c].fields if f.name in used_fields)))
    for p in problems:
        print(f'FAIL  {p}')
    if problems:
        return 1

    unit_glue = {}
    for g in glue:
        unit_glue.setdefault(os.path.relpath(g.path, ROOT), []).append(g)
    wrappers = []
    expectations = 0
    for rel in GLUE_UNITS:
        text, n = wrapper_text(os.path.join(ROOT, rel), unit_glue.get(rel, []), classes, rows)
        expectations += n
        wp = os.path.join(gen, 'check_' + os.path.basename(rel))
        write(wp, text)
        wrappers.append((rel, wp))
    print(f'wrappers: {len(wrappers)} translation units, {expectations} override assertions, '
          f'{sum(len(v) for v in unit_glue.values())} $modify methods')
    if args.generate_only:
        return 0

    base_flags = ['-std=' + args.std, '-fsyntax-only', '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-overloaded-virtual',
                  '-I' + os.path.join(ROOT, 'tests', 'gdstub', 'include'), '-I' + overlay, '-I' + gen, '-I' + os.path.join(ROOT, 'src')]
    failed = 0
    for cxx in args.cxx.split(','):
        for rel, wp in wrappers:
            code, log = run([cxx] + base_flags + [wp], ROOT)
            status = 'ok  ' if code == 0 else 'FAIL'
            warn = len(re.findall(r'\bwarning:', log))
            print(f'{status}  {cxx:8s} {rel}' + (f'   ({warn} warnings)' if warn else ''))
            if code != 0 or warn:
                failed += code != 0
                print('\n'.join('      ' + ln for ln in log.splitlines()[:60]))
        # seh.cpp: the non-Windows branch with the normal compiler
        code, log = run([cxx] + base_flags + [os.path.join(ROOT, 'src', 'gd', 'seh.cpp')], ROOT)
        print(('ok  ' if code == 0 else 'FAIL') + f'  {cxx:8s} src/gd/seh.cpp (plain call branch)')
        if code != 0:
            failed += 1
            print('\n'.join('      ' + ln for ln in log.splitlines()[:40]))
    # the Windows branches of the files that call the Windows API directly, parsed by clang:
    #   seh.cpp (__try / __except)              for the Windows target (it includes no standard headers)
    #   core/gdtl/io_sync.cpp (CreateFileW / FlushFileBuffers, the durable autosave) and gd/viewer_window.cpp (the separate
    #   window: window class, messages, GDI): with _WIN32 forced on the host target, because the Windows target has no standard
    #   headers here; the declarations come from tests/gdstub/win/windows.h (hand-written)
    if 'clang++' in args.cxx.split(','):
        win_isystem = os.path.join(ROOT, 'tests', 'gdstub', 'win')
        checks = (
            ('src/gd/seh.cpp', '__try / __except, target x86_64-pc-windows-msvc',
             ['--target=x86_64-pc-windows-msvc', '-fms-extensions']),
            ('src/core/gdtl/io_sync.cpp', 'CreateFileW / FlushFileBuffers, _WIN32 forced', ['-D_WIN32']),
            ('src/gd/viewer_window.cpp', 'window class, messages and GDI drawing, _WIN32 forced', ['-D_WIN32']),
            ('src/core/video/process_win.cpp', 'CreateProcessW / pipes, _WIN32 forced', ['-D_WIN32']),
        )
        for rel, what, extra in checks:
            code, log = run(['clang++'] + extra + ['-fsyntax-only', '-std=' + args.std, '-isystem', win_isystem,
                                                    '-I' + os.path.join(ROOT, 'src'), os.path.join(ROOT, *rel.split('/'))], ROOT)
            print(('ok  ' if code == 0 else 'FAIL') + f'  clang++  {rel} (Windows branch: {what})')
            if code != 0:
                failed += 1
                print('\n'.join('      ' + ln for ln in log.splitlines()[:40]))
    print('\nRESULT: ' + ('all glue units compile and every override assertion holds' if not failed else f'{failed} unit(s) failed'))
    return 1 if failed else 0

if __name__ == '__main__':
    sys.exit(main())
