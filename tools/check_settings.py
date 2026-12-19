#!/usr/bin/env python3
"""Keeps the mod's settings consistent in the two places that have to agree.

  * src/core/settings/settings.def   the list the code is generated from: key, type, default, range, choices
  * mod.json                         what Geode shows and stores: one entry per line of the list, with the same key, type,
                                     default, range and (for choices) the same "one-of" names

It also refuses what Geode would refuse (an unknown key inside a setting makes Geode reject the whole mod.json, and a mod.json
that does not load means the mod does not load): the keys allowed for each setting type are the ones the Geode 6 SDK parses
(loader/src/loader/SettingV3.cpp). Every setting in mod.json must be a line of the list, a keybind (tools/check_keybinds.py
checks those), a section title, or one of the development switches named below.

Usage: tools/check_settings.py        (exit status 0 = consistent)
"""
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

DEV_SWITCHES = {"p0-benchmark", "p5-selftest"}  # bool switches for the Phase 0 / Phase 5 self-tests; not part of the list

COMMON = {"type", "platforms", "name", "description", "requires-restart", "enable-if", "enable-if-description", "default"}
ALLOWED = {
    "bool": COMMON,
    "int": COMMON | {"min", "max", "control"},
    "float": COMMON | {"min", "max", "control"},
    "string": COMMON | {"match", "filter", "one-of"},
    "title": {"type", "platforms", "name", "description"},
}
CONTROL_KEYS = {"arrows", "big-arrows", "arrow-step", "big-arrow-step", "slider", "slider-step", "input"}

NUM = r"(-?\d+(?:\.\d+)?)"
LINES = {
    "bool": re.compile(r'^LTL_SETTING_BOOL\s*\(\s*(\w+)\s*,\s*"([^"]+)"\s*,\s*(true|false)\s*\)\s*$'),
    "int": re.compile(r'^LTL_SETTING_INT\s*\(\s*(\w+)\s*,\s*"([^"]+)"\s*,\s*' + NUM + r"\s*,\s*" + NUM + r"\s*,\s*" + NUM + r"\s*\)\s*$"),
    "float": re.compile(r'^LTL_SETTING_FLOAT\s*\(\s*(\w+)\s*,\s*"([^"]+)"\s*,\s*' + NUM + r"\s*,\s*" + NUM + r"\s*,\s*" + NUM + r"\s*\)\s*$"),
    "choice": re.compile(r'^LTL_SETTING_CHOICE\s*\(\s*(\w+)\s*,\s*"([^"]+)"\s*,\s*(\w+)\s*,\s*(\w+)\s*,\s*"([^"]*)"\s*\)\s*$'),
}

errors = []


def err(msg):
    errors.append(msg)


def camel(name):
    return "".join(part.capitalize() for part in name.split("-"))


def read_list():
    """The lines of settings.def as dicts."""
    path = os.path.join(ROOT, "src/core/settings/settings.def")
    out = []
    for n, raw in enumerate(open(path, encoding="utf-8").read().splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("//"):
            continue
        if not line.startswith("LTL_SETTING_"):
            err(f"settings.def:{n}: not a setting line: {line!r}")
            continue
        for kind, rx in LINES.items():
            m = rx.match(line)
            if not m:
                continue
            g = m.groups()
            if kind == "bool":
                out.append(dict(kind=kind, member=g[0], key=g[1], default=(g[2] == "true"), line=n))
            elif kind == "int":
                out.append(dict(kind=kind, member=g[0], key=g[1], default=int(g[2]), lo=int(g[3]), hi=int(g[4]), line=n))
            elif kind == "float":
                out.append(dict(kind=kind, member=g[0], key=g[1], default=float(g[2]), lo=float(g[3]), hi=float(g[4]), line=n))
            else:
                out.append(dict(kind=kind, member=g[0], key=g[1], enum=g[2], default_enumerator=g[3], names=g[4].split("|"), line=n))
            break
        else:
            err(f"settings.def:{n}: malformed setting line: {line!r}")
    return out


def read_enums():
    """enum class X : std::uint8_t { A, B, kCount };  ->  {X: [A, B]}"""
    text = open(os.path.join(ROOT, "src/core/settings/settings.hpp"), encoding="utf-8").read()
    enums = {}
    for name, body in re.findall(r"enum class (\w+)\s*:\s*std::uint8_t\s*\{([^}]*)\}", text):
        enums[name] = [x.strip() for x in body.split(",") if x.strip()]
    return enums


def read_mod():
    def no_duplicates(pairs):
        seen = {}
        for k, v in pairs:
            if k in seen:
                err(f"mod.json: the key {k!r} appears twice in one object")
            seen[k] = v
        return seen

    with open(os.path.join(ROOT, "mod.json"), encoding="utf-8") as f:
        return json.load(f, object_pairs_hook=no_duplicates)


def is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


def is_num(v):
    return (isinstance(v, (int, float))) and not isinstance(v, bool)


def check_entry_keys(key, entry):
    t = entry.get("type")
    if t not in ALLOWED:
        return
    for k in entry:
        if k not in ALLOWED[t]:
            err(f"mod.json: setting {key!r} ({t}) has the key {k!r}, which Geode does not accept for this type")
    ctl = entry.get("control")
    if ctl is not None:
        if not isinstance(ctl, dict):
            err(f"mod.json: setting {key!r}: \"control\" must be an object")
        else:
            for k in ctl:
                if k not in CONTROL_KEYS:
                    err(f"mod.json: setting {key!r}: unknown control key {k!r}")
    if t != "title":
        for need in ("name", "description"):
            if not isinstance(entry.get(need), str) or not entry[need].strip():
                err(f"mod.json: setting {key!r} has no {need}")
        if "default" not in entry:
            err(f"mod.json: setting {key!r} has no default")
    elif not isinstance(entry.get("name"), str) or not entry["name"].strip():
        err(f"mod.json: title {key!r} has no name")


PATH_SETTINGS = {"ffmpeg-path": "file", "export-folder": "folder"}


def same_names(enumerators, names):
    """CamelCase of each name; a name that starts with a digit cannot be an identifier, so there the digits have to agree."""
    return len(enumerators) == len(names) and all(
        re.sub(r"\D", "", e) == re.sub(r"\D", "", n) if n[0].isdigit() else e == camel(n) for e, n in zip(enumerators, names))


def main():
    lst = read_list()
    enums = read_enums()
    mod = read_mod()
    settings = mod.get("settings", {})

    seen_keys, seen_members = set(), set()
    for s in lst:
        if s["key"] in seen_keys:
            err(f"settings.def:{s['line']}: key {s['key']!r} twice")
        seen_keys.add(s["key"])
        if s["member"] in seen_members:
            err(f"settings.def:{s['line']}: member {s['member']!r} twice")
        seen_members.add(s["member"])
        if not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", s["key"]):
            err(f"settings.def:{s['line']}: key {s['key']!r} is not kebab-case")
        if s["kind"] in ("int", "float"):
            if not s["lo"] < s["hi"]:
                err(f"settings.def:{s['line']}: {s['key']}: min must be below max")
            if not s["lo"] <= s["default"] <= s["hi"]:
                err(f"settings.def:{s['line']}: {s['key']}: the default is outside the range")

    # path settings are not part of the Settings struct: the glue reads them directly (src/gd/export_host.cpp)
    for key, kind in PATH_SETTINGS.items():
        entry = settings.get(key)
        if entry is None or entry.get("type") != kind or entry.get("default") != "":
            err(f"mod.json: {key!r} must be a {kind!r} setting with the default \"\"")

    for s in lst:
        key = s["key"]
        entry = settings.get(key)
        if entry is None:
            err(f"mod.json: no setting {key!r} (settings.def:{s['line']})")
            continue
        check_entry_keys(key, entry)
        want_type = {"bool": "bool", "int": "int", "float": "float", "choice": "string"}[s["kind"]]
        if entry.get("type") != want_type:
            err(f"mod.json: {key!r} is of type {entry.get('type')!r}, settings.def says {want_type!r}")
            continue
        default = entry.get("default")
        if s["kind"] == "bool":
            if default is not s["default"]:
                err(f"mod.json: {key!r}: default {default!r}, settings.def says {s['default']!r}")
        elif s["kind"] == "int":
            if not is_int(default) or default != s["default"]:
                err(f"mod.json: {key!r}: default {default!r}, settings.def says {s['default']!r} (a whole number)")
            for bound in ("min", "max"):
                v = entry.get(bound)
                if not is_int(v) or v != s["lo" if bound == "min" else "hi"]:
                    err(f"mod.json: {key!r}: {bound} {v!r}, settings.def says {s['lo' if bound == 'min' else 'hi']!r}")
        elif s["kind"] == "float":
            if not is_num(default) or float(default) != s["default"]:
                err(f"mod.json: {key!r}: default {default!r}, settings.def says {s['default']!r}")
            for bound in ("min", "max"):
                v = entry.get(bound)
                if not is_num(v) or float(v) != s["lo" if bound == "min" else "hi"]:
                    err(f"mod.json: {key!r}: {bound} {v!r}, settings.def says {s['lo' if bound == 'min' else 'hi']!r}")
        else:
            one_of = entry.get("one-of")
            if one_of != s["names"]:
                err(f"mod.json: {key!r}: one-of {one_of!r}, settings.def says {s['names']!r}")
            if len(set(s["names"])) != len(s["names"]) or not all(re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", n) for n in s["names"]):
                err(f"settings.def:{s['line']}: {key}: the names must be unique and kebab-case: {s['names']!r}")
            enumerators = enums.get(s["enum"])
            if enumerators is None:
                err(f"settings.def:{s['line']}: {key}: enum {s['enum']} is not declared in settings.hpp")
            elif not enumerators or enumerators[-1] != "kCount":
                err(f"settings.hpp: enum {s['enum']} (used by {key}) must end with kCount")
            else:
                enumerators = enumerators[:-1]
                if not same_names(enumerators, s["names"]):
                    err(f"settings.def:{s['line']}: {key}: the enumerators of {s['enum']} {enumerators!r} are not the names {s['names']!r} "
                        f"in order (CamelCase)")
                if s["default_enumerator"] not in enumerators:
                    err(f"settings.def:{s['line']}: {key}: {s['default_enumerator']} is not an enumerator of {s['enum']}")
                elif len(enumerators) == len(s["names"]) and default != s["names"][enumerators.index(s["default_enumerator"])]:
                    err(f"mod.json: {key!r}: default {default!r} is not the name of the default enumerator {s['default_enumerator']}")
            if default not in s["names"]:
                err(f"mod.json: {key!r}: default {default!r} is not one of {s['names']!r}")

    # Everything else in mod.json must be accounted for.
    for key, entry in settings.items():
        if not isinstance(entry, dict):
            err(f"mod.json: setting {key!r} is not an object")
            continue
        check_entry_keys(key, entry)
        t = entry.get("type")
        if key in seen_keys or key in PATH_SETTINGS:
            continue
        if t == "keybind":
            continue  # tools/check_keybinds.py
        if t == "title":
            if not key.startswith("section-"):
                err(f"mod.json: title {key!r} should be named section-...")
            continue
        if key in DEV_SWITCHES:
            if t != "bool" or entry.get("default") is not False:
                err(f"mod.json: development switch {key!r} must be a bool that is off by default")
            continue
        err(f"mod.json: setting {key!r} is not in settings.def (and is not a keybind, a title or a development switch)")
    for key in DEV_SWITCHES:
        if key not in settings:
            err(f"mod.json: development switch {key!r} is missing")
    if "settings" not in mod:
        err("mod.json has no settings")

    if errors:
        for e in errors:
            print("FAIL", e)
        print(f"settings: {len(errors)} problem(s)")
        return 1
    kinds = {k: sum(1 for s in lst if s["kind"] == k) for k in ("bool", "int", "float", "choice")}
    titles = sum(1 for e in settings.values() if e.get("type") == "title")
    keys = sum(1 for e in settings.values() if e.get("type") == "keybind")
    print(f"settings OK: {len(lst)} in settings.def ({kinds['bool']} bool, {kinds['int']} int, {kinds['float']} float, "
          f"{kinds['choice']} choice) = mod.json; plus {keys} keybinds, {titles} titles, {len(DEV_SWITCHES)} development switches")
    return 0


if __name__ == "__main__":
    sys.exit(main())
