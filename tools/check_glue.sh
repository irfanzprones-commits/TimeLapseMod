#!/bin/sh
# Everything that can be checked about the Geode glue WITHOUT building against Geode and WITHOUT the game:
#   1. tools/verify_hooks.py   every hook against the Broma bindings (class, name, parameter types, Windows address)
#                              and the $modify methods against the hook table
#   2. tools/gen_hook_doc.py   docs/hook_table.md is what the table and the bindings say
#   3. tools/gdstub/gen.py     clang++ -fsyntax-only of every glue file against the REAL Geode Traits/Prelude/Enums
#                              headers and Broma-generated class declarations, with Geode's own "is this method
#                              really an override of the bindings' function" assertions
#   4. tools/check_isolation.py the Phase 5 replay layer names no game class but ObjectToolbox, installs no hook, does
#                              not use the recorder side of the glue, never reaches into the scene graph; the Phase 6 viewer
#                              glue names no game class, installs no hook, uses only the recorder host's three viewer
#                              functions and never looks at the scene's other children
#   5. tools/check_keybinds.py  the viewer's hotkey table, mod.json and Geode's own key-name table agree
#   6. tools/check_settings.py  settings.def (the list the settings code is generated from) and mod.json agree: key, type,
#                              default, range, choices; and mod.json uses only keys Geode accepts
# Needs: python3, clang++, a clone of the Geode SDK 6.0.0 with its bindings:  GEODE_SDK_CLONE=/path/to/geode-sdk
# (default /home/claude/geode-sdk). This is NOT a substitute for `geode build`; it catches the mistakes that
# would otherwise only show up as a hook that silently does nothing.
set -e
cd "$(dirname "$0")/.."
SDK="${GEODE_SDK_CLONE:-/home/claude/geode-sdk}"
BRO="$SDK/bindings/bindings/2.2091/GeometryDash.bro"
if [ ! -f "$BRO" ]; then echo "no bindings at $BRO (set GEODE_SDK_CLONE)"; exit 2; fi
python3 tools/verify_hooks.py -q --bro "$BRO"
python3 tools/gen_hook_doc.py --check --bro "$BRO"
python3 tools/gdstub/gen.py --sdk "$SDK"
python3 -I tools/check_isolation.py --bro "$BRO"
python3 -I tools/check_keybinds.py --sdk "$SDK/geode"
python3 -I tools/check_settings.py
