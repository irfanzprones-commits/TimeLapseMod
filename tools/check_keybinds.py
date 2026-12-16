#!/usr/bin/env python3
"""Keeps the viewer's hotkeys consistent in the three places that have to agree, and checks them against Geode.

  * src/core/ui/hotkeys.cpp   the table: action, setting key, default chord, name, "works without the viewer"
  * mod.json                  one "keybind" setting per table row (same key, same default, category "editor")
  * the Geode SDK             every default must parse the way Keybind::fromString parses it: modifiers from Geode's own
                              list, then a key name that is in Geode's keyNameToCode table (loader/src/utils/Keyboard.cpp)

It also reports two chords that are the same, and every code path that listens for a setting key that is not in mod.json.

Usage: tools/check_keybinds.py [--sdk /path/to/geode-sdk/geode]      (exit status 0 = consistent)
"""
import argparse
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MODIFIERS = {"Ctrl", "Control", "Shift", "Alt", "Opt", "Option", "Super", "Cmd", "Command", "Win", "Windows"}  # Keybind::fromString


def table_rows():
    src = open(os.path.join(ROOT, "src/core/ui/hotkeys.cpp")).read()
    rows = re.findall(r'\{Action::(\w+), "([^"]+)", "([^"]+)", "([^"]+)", (true|false)\}', src)
    return [dict(action=a, key=k, default=d, name=n, without=(w == "true")) for a, k, d, n, w in rows]


def geode_key_names(sdk):
    path = os.path.join(sdk, "loader/src/utils/Keyboard.cpp")
    text = open(path).read()
    start = text.index("keyNameToCode = {")
    end = text.index("};", start)
    return set(re.findall(r'\{\s*"([^"]+)"\s*,', text[start:end]))


def parse_chord(chord, names):
    """Mirrors Keybind::fromString: returns an error text or None."""
    tokens = chord.split("+")
    for t in tokens[:-1]:
        if t not in MODIFIERS:
            return "invalid modifier '%s'" % t
    if tokens[-1] not in names:
        return "invalid key '%s'" % tokens[-1]
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sdk", default=os.environ.get("GEODE_SDK_DIR", "/home/claude/geode-sdk/geode"))
    args = ap.parse_args()

    problems = []
    rows = table_rows()
    if len(rows) < 1:
        problems.append("no rows found in src/core/ui/hotkeys.cpp")
    mod = json.load(open(os.path.join(ROOT, "mod.json")))
    settings = mod.get("settings", {})
    names = geode_key_names(args.sdk)
    if len(names) < 50:
        problems.append("could not read Geode's key-name table (%d names) from %s" % (len(names), args.sdk))

    seen_keys, seen_chords = {}, {}
    for r in rows:
        k = r["key"]
        if k in seen_keys:
            problems.append("setting key %s appears twice in the table" % k)
        seen_keys[k] = r
        s = settings.get(k)
        if s is None:
            problems.append("%s: no such setting in mod.json" % k)
            continue
        if s.get("type") != "keybind":
            problems.append("%s: type is %r, expected 'keybind'" % (k, s.get("type")))
        if s.get("default") != r["default"]:
            problems.append("%s: mod.json default %r != table default %r" % (k, s.get("default"), r["default"]))
        if s.get("category") != "editor":
            problems.append("%s: category is %r, expected 'editor'" % (k, s.get("category")))
        if s.get("name") != r["name"]:
            problems.append("%s: mod.json name %r != table name %r" % (k, s.get("name"), r["name"]))
        err = parse_chord(r["default"], names)
        if err:
            problems.append("%s: default %r does not parse in Geode: %s" % (k, r["default"], err))
        if r["default"] in seen_chords:
            problems.append("%s and %s have the same default %r" % (k, seen_chords[r["default"]], r["default"]))
        seen_chords[r["default"]] = k

    for k, s in settings.items():
        if s.get("type") == "keybind" and k not in seen_keys:
            problems.append("%s: a keybind setting in mod.json that the hotkey table does not know" % k)

    # Nothing may listen for a keybind setting that does not exist: the listeners are created from the table (no literal keys),
    # so a literal setting key in the glue is a mistake.
    for fn in ("src/gd/viewer_input.cpp", "src/gd/viewer_controller.cpp"):
        text = open(os.path.join(ROOT, fn)).read()
        for lit in re.findall(r'listenFor\w*KeybindSettingPresses\(\s*"([^"]+)"', text):
            problems.append("%s listens for the literal key %r: use the hotkey table" % (fn, lit))

    if problems:
        print("check_keybinds: %d problem(s)" % len(problems))
        for p in problems:
            print("  - " + p)
        return 1
    print("check_keybinds: %d hotkeys consistent (table, mod.json, Geode key names), no duplicate chord" % len(rows))
    return 0


if __name__ == "__main__":
    sys.exit(main())
