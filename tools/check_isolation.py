#!/usr/bin/env python3
"""
check_isolation.py - "the replay layer does not touch the real editor", checked mechanically.

The Phase 5 requirement is that replaying cannot disturb the editor or the level. Nothing here can prove how the game
behaves, but the static half of that promise can be checked, and this script checks it:

  1. The replay glue (src/gd/replay_layer.*, src/gd/selftest_p5.*) names NO class of the game except the ones in ALLOWED_GAME_CLASSES
     (today: none - what the game says about an object type comes through src/gd/object_book.*, see 7). The names come from the real
     bindings (GeometryDash.bro): every class declared there is a game class, so a LevelEditorLayer, a GameObject, an EditorUI, a
     GJGameLevel ... anywhere in the code (comments and strings are ignored) is a failure. The replay layer therefore holds no
     pointer to anything of the editor and cannot read or write a level object.
  2. It installs no hook: no `$modify`, no include of Geode/modify/*.
  3. It does not depend on the recorder side of the glue (recorder_host.hpp, gd_model.hpp, hooks): it cannot reach the objects the
     recorder reads.
  4. The replay layer itself never reaches into its parent or siblings (no getParent(), no getRunningScene()): the code that OPENS
     the layer (selftest_p5.cpp today, the viewer in Phase 6) adds it to the running scene; the layer does nothing with the scene.
  5. src/core/view/* (the pure view logic) includes no Geode or cocos2d header.
  6. The viewer glue (Phase 6: src/gd/viewer_controller.*, viewer_input.*, chrome_node.*; Phase 7: settings_host.*) names NO class of the game at all, installs
     no hook, includes neither the editor model nor the hook headers, and reaches the recorder side of the glue only through the
     four functions made for it (recorderStatus, addBookmark, recordingSource, detachLiveTap): none of onEditorReady, onEditorClosing, onBefore*,
     onAfter*, onPlaytest*, shutdownRecorder. It adds ONE node to the editor's scene and never looks at what else the scene holds
     (no getChildren / getChildByID / getChildByIDRecursive / getChildByTag). Its input is Geode's own events: no game function
     is hooked for it.

What this does NOT check: that the game's own cocos2d scene behaves (that a sibling layer with a scissor box leaves the editor's
drawing alone, that frame times stay low). That is what the in-game self-test is for.

    python3 tools/check_isolation.py [--bro GeometryDash.bro] [-q]

Exit code 0 = all six hold.
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import broma  # noqa: E402

REPLAY_GLUE = ['src/gd/replay_layer.hpp', 'src/gd/replay_layer.cpp', 'src/gd/selftest_p5.hpp', 'src/gd/selftest_p5.cpp']
LAYER_FILES = ['src/gd/replay_layer.hpp', 'src/gd/replay_layer.cpp']   # the layer proper (not its opener)
ALLOWED_GAME_CLASSES = set()  # the layer names no game class: what the game says about an object type comes through src/gd/object_book.*
VIEWER_GLUE = ['src/gd/viewer_controller.hpp', 'src/gd/viewer_controller.cpp', 'src/gd/viewer_input.hpp', 'src/gd/viewer_input.cpp',
               'src/gd/chrome_node.hpp', 'src/gd/chrome_node.cpp', 'src/gd/viewer_window.hpp', 'src/gd/viewer_window.cpp',
               'src/gd/settings_host.hpp', 'src/gd/settings_host.cpp']
VIEWER_FORBIDDEN_INCLUDES = ['gd/gd_model.hpp', 'Geode/modify/']
VIEWER_FORBIDDEN_NAMES = ['onEditorReady', 'onEditorClosing', 'onBeforeSave', 'onAfterSave', 'onPlaytestBegin', 'onPlaytestEnd',
                          'shutdownRecorder', 'ensureHost', 'beginSession']
FORBIDDEN_INCLUDES = ['gd/recorder_host.hpp', 'gd/gd_model.hpp', 'Geode/modify/', 'core/rec/']
# 7. The object book (src/gd/object_book.*) asks the game for ONE throw-away object per object type (GameObject::createWithKey), reads its
#    sprites and lets it go. It may name only the classes of that job, and it never puts anything into a layer, a level or the editor.
TEMPLATE_GLUE = ['src/gd/object_book.hpp', 'src/gd/object_book.cpp']
TEMPLATE_CLASSES = {'GameObject', 'TextGameObject', 'AnimatedGameObject', 'CCAnimatedSprite', 'GJSpriteColor', 'GameToolbox', 'GameManager'}
TEMPLATE_FORBIDDEN_CALLS = [r'\baddChild\s*\(', r'\baddObject\s*\(', r'\bcreateObjectsFromString\s*\(', r'\bremoveObject\s*\(', r'\bgetRunningScene\s*\(']
# 8. The video export glue (src/gd/export_host.*, export_runner.*, open_job.*): like the viewer glue it names no game class, installs no hook,
#    includes neither the editor model nor the hook headers, and does not use the recorder side except what the viewer uses.
EXPORT_GLUE = ['src/gd/export_host.hpp', 'src/gd/export_host.cpp', 'src/gd/export_runner.hpp', 'src/gd/export_runner.cpp',
               'src/gd/open_job.hpp', 'src/gd/open_job.cpp']
# 9. The export windows (src/gd/export_popup.*) are made of the game's own popup parts and nothing of the editor.
EXPORT_UI_GLUE = ['src/gd/export_popup.hpp', 'src/gd/export_popup.cpp']
EXPORT_UI_CLASSES = {'FLAlertLayer', 'ButtonSprite', 'CCMenuItemSpriteExtra'}
# 10. Picking an area (src/gd/area_select.*) is the one place that looks at the editor: it reads where the editor's object layer is, to turn a
#     screen point into a level point. Only these editor names, and no other member of a game class is read or written.
PICK_GLUE = ['src/gd/area_select.hpp', 'src/gd/area_select.cpp']
PICK_CLASSES = {'GameManager', 'LevelEditorLayer'}
PICK_MEMBERS = {'m_levelEditorLayer', 'm_objectLayer'}
# 11. The popup probe (src/gd/popup_probe.*) answers one question for the viewer glue - "is a popup of the game open?" - by looking at the
#     scene's direct children. It names only FLAlertLayer and changes nothing: no node is added, removed, shown, hidden or moved.
POPUP_GLUE = ['src/gd/popup_probe.hpp', 'src/gd/popup_probe.cpp']
POPUP_CLASSES = {'FLAlertLayer'}
POPUP_FORBIDDEN_CALLS = [r'\baddChild\s*\(', r'\bremoveChild\s*\(', r'\bremoveFromParent\w*\s*\(', r'\bsetVisible\s*\(', r'\bsetZOrder\s*\(',
                         r'\breorderChild\s*\(', r'\brunAction\s*\(', r'\bsetPosition\w*\s*\(', r'\bretain\s*\(', r'\brelease\s*\(']
# 13. The ground probe (src/gd/ground_probe.*) reads where the open editor draws its ground (a few node transforms) and hands back plain
#     numbers. It names the editor layer and the ground layer, reads four members and changes nothing.
GROUND_GLUE = ['src/gd/ground_probe.hpp', 'src/gd/ground_probe.cpp']
GROUND_CLASSES = {'GameManager', 'LevelEditorLayer', 'GJGroundLayer'}
GROUND_MEMBERS = {'m_levelEditorLayer', 'm_objectLayer', 'm_groundLayer', 'm_ground1Sprite'}
GROUND_FORBIDDEN_CALLS = POPUP_FORBIDDEN_CALLS + [r'\bpositionGround\s*\(', r'\bupdateGroundPos\s*\(', r'\bscaleGround\s*\(', r'\bsetScale\w*\s*\(',
                                                   r'\baddObject\s*\(', r'\bremoveObject\s*\(', r'\bcreateObjectsFromString\s*\(']
# 12. The custom song guard (src/gd/song_layer_guard.cpp) is the one hook that is not a recorder hook: it makes closing the game's custom song
#     window safe. It names only the classes of that window and reads no recorder, model or editor state.
GUARD_GLUE = ['src/gd/song_layer_guard.cpp']
GUARD_CLASSES = {'CustomSongLayer', 'SongSelectNode', 'LevelSettingsLayer', 'CustomSongLayerDelegate', 'GJBaseGameLayer'}
GUARD_FORBIDDEN_CALLS = [r'\baddObject\s*\(', r'\bremoveObject\s*\(', r'\bcreateObjectsFromString\s*\(']
BRO_DEFAULT = '/home/claude/geode-sdk/bindings/bindings/2.2091/GeometryDash.bro'


def code_only(text):
    """The source with comments and string/char literals blanked (newlines kept, so line numbers stay right)."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        two = text[i:i + 2]
        if two == '//':
            while i < n and text[i] != '\n':
                i += 1
        elif two == '/*':
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r'[^\n]', ' ', text[i:j]))
            i = j
        elif c == '"' or c == "'":
            q = c
            out.append(' ')
            i += 1
            while i < n and text[i] != q:
                if text[i] == '\\':
                    i += 1
                if i < n and text[i] == '\n':
                    out.append('\n')
                i += 1
            i += 1
            out.append(' ')
        else:
            out.append(c)
            i += 1
    return ''.join(out)


def raw_string_free(text):
    # The glue has no raw string literals; a stray R"( would make code_only() read wrongly, so refuse it loudly.
    return 'R"(' not in text


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--bro', default=os.environ.get('GEODE_BRO', BRO_DEFAULT))
    ap.add_argument('-q', '--quiet', action='store_true')
    args = ap.parse_args()
    if not os.path.exists(args.bro):
        print(f'no bindings at {args.bro} (set GEODE_BRO or --bro)')
        return 2
    classes = set(broma.load_classes(args.bro).keys())
    # names the bindings declare that are also ordinary words in the glue are still game classes: no exceptions but the allow-list
    watch = {c for c in classes if '::' not in c} - ALLOWED_GAME_CLASSES
    problems = []
    checked = 0

    for rel in REPLAY_GLUE:
        path = os.path.join(ROOT, *rel.split('/'))
        if not os.path.exists(path):
            problems.append(f'{rel}: missing')
            continue
        raw = open(path, encoding='utf-8').read()
        if not raw_string_free(raw):
            problems.append(f'{rel}: contains a raw string literal; this checker cannot read it')
            continue
        checked += 1
        code = code_only(raw)
        lines = code.split('\n')
        raw_lines = raw.split('\n')
        for no, line in enumerate(lines, 1):
            for m in re.finditer(r'[A-Za-z_][A-Za-z0-9_]*', line):
                if m.group(0) in watch:
                    problems.append(f'{rel}:{no}: names the game class {m.group(0)!r} (allowed: {sorted(ALLOWED_GAME_CLASSES)})')
            if '$modify' in line or re.search(r'\bGEODE_MODIFY\b', line):
                problems.append(f'{rel}:{no}: a hook ($modify)')
        # includes are code (they are not comments or strings), but their paths are in "" / <>: look at the raw lines
        for no, line in enumerate(raw_lines, 1):
            m = re.match(r'\s*#\s*include\s*[<"]([^>"]+)[>"]', line)
            if m:
                inc = m.group(1)
                for bad in FORBIDDEN_INCLUDES:
                    if bad in inc:
                        problems.append(f'{rel}:{no}: includes {inc!r} ({bad} is the recorder / hook side of the glue)')
        if rel in LAYER_FILES:
            for no, line in enumerate(lines, 1):
                if re.search(r'\bgetParent\s*\(|\bgetRunningScene\s*\(|\bgetChildren\s*\(|\bgetChildByID\s*\(|\bgetChildByIDRecursive\s*\(', line):
                    problems.append(f'{rel}:{no}: the layer reaches into the scene graph ({line.strip()[:60]!r}); only its opener may')

    watch_viewer = {c for c in classes if '::' not in c}  # no exception: the viewer glue names no game class at all
    for rel in VIEWER_GLUE:
        path = os.path.join(ROOT, *rel.split('/'))
        if not os.path.exists(path):
            problems.append(f'{rel}: missing')
            continue
        raw = open(path, encoding='utf-8').read()
        if not raw_string_free(raw):
            problems.append(f'{rel}: contains a raw string literal; this checker cannot read it')
            continue
        checked += 1
        code = code_only(raw)
        for no, line in enumerate(code.split('\n'), 1):
            for m in re.finditer(r'[A-Za-z_][A-Za-z0-9_]*', line):
                word = m.group(0)
                if word in watch_viewer:
                    problems.append(f'{rel}:{no}: names the game class {word!r}')
                if word in VIEWER_FORBIDDEN_NAMES:
                    problems.append(f'{rel}:{no}: uses {word!r}, which belongs to the recorder side of the glue')
            if '$modify' in line or re.search(r'\bGEODE_MODIFY\b', line):
                problems.append(f'{rel}:{no}: a hook ($modify)')
            if re.search(r'\bgetChildren\s*\(|\bgetChildByID\s*\(|\bgetChildByIDRecursive\s*\(|\bgetChildByTag\s*\(|\bgetChildrenCount\s*\(', line):
                problems.append(f'{rel}:{no}: looks at what the scene holds ({line.strip()[:60]!r})')
        for no, line in enumerate(raw.split('\n'), 1):
            m = re.match(r'\s*#\s*include\s*[<"]([^>"]+)[>"]', line)
            if m:
                for bad in VIEWER_FORBIDDEN_INCLUDES:
                    if bad in m.group(1):
                        problems.append(f'{rel}:{no}: includes {m.group(1)!r} ({bad} is the recorder / hook side of the glue)')

    def scan(files, allowed, forbid_includes, calls=(), members=None, allow_modify=False):
        nonlocal checked
        watch_here = {c for c in classes if '::' not in c} - set(allowed)
        for rel in files:
            path = os.path.join(ROOT, *rel.split('/'))
            if not os.path.exists(path):
                problems.append(f'{rel}: missing')
                continue
            raw = open(path, encoding='utf-8').read()
            if not raw_string_free(raw):
                problems.append(f'{rel}: contains a raw string literal; this checker cannot read it')
                continue
            checked += 1
            code = code_only(raw)
            for no, line in enumerate(code.split('\n'), 1):
                for m in re.finditer(r'[A-Za-z_][A-Za-z0-9_]*', line):
                    word = m.group(0)
                    if word in watch_here:
                        problems.append(f'{rel}:{no}: names the game class {word!r} (allowed here: {sorted(allowed) or "none"})')
                    if word in VIEWER_FORBIDDEN_NAMES:
                        problems.append(f'{rel}:{no}: uses {word!r}, which belongs to the recorder side of the glue')
                    if members is not None and word.startswith('m_') and word not in members[0] and word not in members[1]:
                        problems.append(f'{rel}:{no}: reads or writes the member {word!r} of something that is not this file\'s own')
                if not allow_modify and ('$modify' in line or re.search(r'\bGEODE_MODIFY\b', line)):
                    problems.append(f'{rel}:{no}: a hook ($modify)')
                for pattern in calls:
                    if re.search(pattern, line):
                        problems.append(f'{rel}:{no}: forbidden call ({line.strip()[:60]!r})')
            for no, line in enumerate(raw.split('\n'), 1):
                m = re.match(r'\s*#\s*include\s*[<"]([^>"]+)[>"]', line)
                if m:
                    for bad in forbid_includes:
                        if bad in m.group(1):
                            problems.append(f'{rel}:{no}: includes {m.group(1)!r} ({bad} is the recorder / hook side of the glue)')

    scan(TEMPLATE_GLUE, TEMPLATE_CLASSES, ['gd/recorder_host.hpp', 'gd/gd_model.hpp', 'Geode/modify/', 'core/rec/'], TEMPLATE_FORBIDDEN_CALLS)
    scan(EXPORT_GLUE, set(), VIEWER_FORBIDDEN_INCLUDES)
    scan(EXPORT_UI_GLUE, EXPORT_UI_CLASSES, ['gd/gd_model.hpp', 'Geode/modify/', 'core/rec/'], [r'\bgetRunningScene\s*\('])
    scan(POPUP_GLUE, POPUP_CLASSES, ['gd/recorder_host.hpp', 'gd/gd_model.hpp', 'Geode/modify/', 'core/rec/'], POPUP_FORBIDDEN_CALLS)
    scan(GROUND_GLUE, GROUND_CLASSES, ['gd/recorder_host.hpp', 'gd/gd_model.hpp', 'Geode/modify/', 'core/rec/'], GROUND_FORBIDDEN_CALLS, (set(), GROUND_MEMBERS))
    scan(GUARD_GLUE, GUARD_CLASSES, ['gd/recorder_host.hpp', 'gd/gd_model.hpp', 'core/rec/'], GUARD_FORBIDDEN_CALLS, allow_modify=True)
    for rel in GUARD_GLUE:  # exactly one $modify class, and it is CustomSongLayer's
        text = code_only(open(os.path.join(ROOT, *rel.split('/')), encoding='utf-8').read())
        hooks = re.findall(r'class\s+\$modify\(\s*\w+\s*,\s*(\w+)\s*\)', text)
        if hooks != ['CustomSongLayer']:
            problems.append(f'{rel}: must hook exactly CustomSongLayer, hooks {hooks}')
    own = set()
    for rel in PICK_GLUE:
        if rel.endswith('.hpp'):
            own |= set(re.findall(r'\bm_[A-Za-z0-9_]+', code_only(open(os.path.join(ROOT, *rel.split('/')), encoding='utf-8').read())))
    scan(PICK_GLUE, PICK_CLASSES, ['gd/recorder_host.hpp', 'gd/gd_model.hpp', 'Geode/modify/', 'core/rec/'],
         [r'\baddObject\s*\(', r'\bremoveObject\s*\(', r'\bcreateObjectsFromString\s*\('], (own, PICK_MEMBERS))

    core_view = os.path.join(ROOT, 'src', 'core', 'view')
    for name in sorted(os.listdir(core_view)):
        if not name.endswith(('.hpp', '.cpp')):
            continue
        checked += 1
        raw = open(os.path.join(core_view, name), encoding='utf-8').read()
        for no, line in enumerate(raw.split('\n'), 1):
            m = re.match(r'\s*#\s*include\s*[<"]([^>"]+)[>"]', line)
            if m and re.search(r'Geode|cocos2d|cocos/|GL/', m.group(1)):
                problems.append(f'src/core/view/{name}:{no}: pure view logic includes {m.group(1)!r}')

    if problems:
        for p in problems:
            print('FAIL  ' + p)
        print(f'\nRESULT: {len(problems)} isolation problem(s) in {checked} files')
        return 1
    if not args.quiet:
        print(f'checked {checked} files against {len(watch)} game classes from {os.path.basename(args.bro)}')
    print('RESULT: the replay glue names no game class, installs no hook, does not use the recorder side, and the layer never reaches into the scene graph; '
          'the object book names only ' + ', '.join(sorted(TEMPLATE_CLASSES)) + ' and adds nothing to any layer; the export glue names no game class; '
          'the export windows name only ' + ', '.join(sorted(EXPORT_UI_CLASSES)) + '; the area picker reads only ' + ', '.join(sorted(PICK_MEMBERS)) + '; '
          'the viewer glue names no game class, installs no hook, uses only the four viewer functions of the recorder host and never looks at the scene\'s other children; '
          'the ground probe reads only ' + ', '.join(sorted(GROUND_MEMBERS)) + ' and changes nothing; the popup probe names only ' + ', '.join(sorted(POPUP_CLASSES)) + ' and changes nothing; the custom song guard hooks only CustomSongLayer; '
          'src/core/view includes no game or cocos2d header')
    return 0


if __name__ == '__main__':
    sys.exit(main())
