# Level Timelapse

Geode mod `irfannazril.level-timelapse` · Geode 6.0.0 · GD 2.2091 · Windows · C++23 (C++20 floor).
It records how a level is built in the editor and replays it as a timelapse.

## Status: what is known and what is not

**Nothing in this repository has been built with Geode, loaded, or run in Geometry Dash.** Everything below was checked without the
game: pure logic against fake editors and oracles, the game-facing code by compiling it against the real Geode headers, declarations
generated from the real bindings, and hand-written stand-ins for cocos2d. Treat every in-game claim as unproven until you have
tried it. Each report ends with what is open (separately: what is *known* from tests and what is only *suspected*).

| Phase | What | State | Report |
|---|---|---|---|
| 0 | replay-layer benchmark in the game (`src/gd/replay_proto.cpp`) | written, **never built or run**, not compile-checked | (section 4 below) |
| 1 | the `.gdtl` recording format (`src/core/gdtl`) | done, tested (81 tests), cross-checked with an independent Python reader | `docs/gdtl-format.md` |
| 2 | recorder and hooks (`src/core/rec`, `src/gd`) | done, tested (104 tests); hooks checked against the 2.2091 bindings | `docs/phase2-report.md`, `docs/recorder.md` |
| 3 | identity (UUID + fingerprint), storage, autosave, crash recovery, retention (`src/core/store`) | done, tested (97 tests; one added in Phase 6) | `docs/phase3-report.md`, `docs/storage.md` |
| 4 | replay engine without UI: clock, speeds, idle skip, adaptive speed, seeking, live subscription (`src/core/replay`) | done, tested (144 tests; five added in Phase 6, nine in Phase 7) | `docs/phase4-report.md`, `docs/replay-engine.md` |
| 5 | replay layer: isolated layer, camera modes, culling, per-frame budget, highlights (`src/core/view` + `src/gd/replay_layer.*`) | pure logic done and tested (127 tests); the cocos2d half compile-checked only; **in-game self-test not run** | `docs/phase5-report.md`, `docs/replay-layer.md` |
| 6 | viewer UI: PiP panel, fullscreen, separate window (experimental), controls, scrubber with markers, REC indicator, bookmark button, rebindable hotkeys (`src/core/ui` + `src/gd/viewer_*`, `chrome_node.*`) | pure logic done and tested (258 tests when written; the viewer suite is 381 tests now, with Phase 7); the game-facing half compile-checked only; **never run in GD** | `docs/phase6-report.md`, `docs/viewer.md` |
| 7 | live mode and settings: the LIVE view (catch-up, follow the live edge, go live), loop, 28 settings with defaults, 16 hotkeys (Phase 8: 41 and 17) (`src/core/settings`, `src/core/ui/live_follow.*`, `reopen_policy.*`, `src/gd/settings_host.*`, the recorder host and the viewer controller) | pure logic done and tested (381 viewer tests, 144 replay, 104 recorder); the game-facing half compile-checked only; **never run in GD** | `docs/phase7-report.md`, `docs/live-and-settings.md` |
| 8 | editor-accurate drawing (the game's own sprites per object type, colour channels with opacity / blending / HSV, glow, background, grid, ground; no more blocks when zooming out) and the **video export** with FFmpeg (auto-download with curl, custom `ffmpeg.exe`, area, time pieces, idle skipping, codec / resolution / folder settings) (`src/core/view/{look,quads}.*`, `src/core/video`, `src/gd/object_book.*`, `export_*.*`, `area_select.*`) | pure logic done and tested (136 view, 9 video, 381 viewer tests; the video core runs against real curl, tar and ffmpeg); the game-facing half compile-checked only; **never run in GD** | `docs/phase8-report.md`, `docs/video-export.md` |

What the recorder does and how it stays out of the editor's way: `docs/recorder.md`. Every hooked function with its exact 2.2091
signature and Windows address: `docs/hook_table.md` (generated).

## 1. Check the pure logic (no Geode, no game)
```
tests/build_tests.sh              # all suites (p0, format, recorder, storage, replay, view, video, ui), C++23
tests/build_tests.sh san          # same under AddressSanitizer + UBSan (slow)
tests/build_tests.sh tsan         # ThreadSanitizer (the recorder, storage, replay and ui suites use threads)
tests/build_tests.sh cxx20        # C++20: exercises the std::expected fallback shim
tests/build_tests.sh plain rec_   # only the tests whose name contains "rec_"
LTL_SUITES=ui tests/build_tests.sh plain        # only one suite (p0 format rec store replay view video ui)
```
Needs g++ with C++23 (MinGW or WSL on Windows). `cmake -S tests -B build-tests` is the MSVC route; it has not been run.
`LTL_FUZZ_SCALE=n` multiplies the random runs of the replay, view and ui suites.

Benchmarks (each prints its own header; none of them draws or runs the game):
```
g++ -std=c++23 -O2 -DNDEBUG -pthread -Isrc -Itests/format -Itests/rec tests/bench/bench_recorder.cpp src/core/*.cpp src/core/gdtl/*.cpp src/core/rec/*.cpp -o build/bench_recorder
g++ -std=c++23 -O2 -DNDEBUG -pthread -Wall -Wextra -Isrc tests/bench/bench_view.cpp src/core/*.cpp src/core/gdtl/*.cpp src/core/replay/*.cpp src/core/view/*.cpp -o build/bench_view   # add --quick for a short run
```
(`bench_format`, `bench_store`, `bench_replay`: see `tests/CMakeLists.txt`.) Output of the Phase 5 one: `docs/bench-view-output.txt`.

## 2. Check the game-facing code against the bindings (no game; needs a clone of the Geode SDK 6.0.0)
```
GEODE_SDK_CLONE=/path/to/geode-sdk tools/check_glue.sh        # runs the six checks below
python tools/verify_hooks.py --bro path/to/bindings/2.2091/GeometryDash.bro   # every hook vs the Broma file
python tools/gen_hook_doc.py --check --bro ...                # docs/hook_table.md is what table + bindings say
python tools/gdstub/gen.py --sdk /path/to/geode-sdk           # clang++ -fsyntax-only of every glue file
python tools/check_isolation.py                               # the replay layer and the viewer glue name no editor class, hook nothing, ...
python tools/check_keybinds.py --sdk /path/to/geode-sdk/geode # the 17 hotkeys: table, mod.json and Geode's key names agree
python tools/check_settings.py                                # the 41 settings: settings.def and mod.json agree (key, type, default, range, choices)
```
What this proves: each hook names a function that exists in the 2.2091 bindings with exactly those parameter types and a Windows
address; each `$modify` method has the same parameter and return types as the bindings (Geode silently skips one that differs),
opens the scope of its own hook id and calls the original once; no `$modify` class has a data member; every glue file compiles
against the real Geode override-detection headers and the stand-ins; the replay layer's code names no game class but
any game class, installs no hook and does not use the recorder side (the one file that asks the game for an object's sprites,
`src/gd/object_book.cpp`, may name only `GameObject`, `TextGameObject`, `GJSpriteColor`, `GameToolbox` and `GameManager`); the viewer glue names no game class, installs no hook and
uses only the recorder host's four viewer functions (status, bookmark, recording source, live detach); the viewer's hotkeys and the settings are consistent. What it does NOT prove: that the real Geode build links, that
the hooks fire in the game, that cocos2d behaves the way the stand-ins and the glue assume, or how any of it performs.

## 3. Build, load and look (this has not been done)
```
geode build        # or: cmake -B build && cmake --build build --config RelWithDebInfo   (GEODE_SDK must point at Geode 6.0.0)
```
Copy the `.geode` into `geode/mods`, start GD 2.2091, open a level in the editor, place / move / delete / paste / undo some objects,
save, and leave. Expected `[LTL]` log lines: `Level Timelapse P2 loaded`, `editor ENTER`, `recording started: N objects`, and at the end
`editor CLOSE requested`, `recording ended. Editor-thread cost: ...`, `recording ended. Counts: ...`, `editor EXIT`. The two
"recording ended" lines are the in-game version of the recorder benchmark; `the hooks missed N objects` with N > 0 means some game
function changes objects without a hook I know about (please send the line). A recording is written to
`<mod save folder>/recordings/` (one file per level: `docs/storage.md`). Check one with `python tools/gdtl_inspect.py file.gdtl`.
If it fails to compile, the first error is the information I need.

**Phase 5 self-test** (the setting **"P5: run replay-layer self-test"**, off by default): about 2.5 s after the editor is entered it
builds two synthetic 50,000-object recordings off the main thread, puts a replay layer over the editor and runs 12 scenarios
(about a minute): `[LTL][P5]` lines in the Geode log and `p5_selftest.csv` in the mod's save folder. The first scenario is the
editor alone, for comparison. How to read it: `docs/replay-layer.md` section 8. The setting switches itself off when the test starts.

**The viewer (Phase 6)**: press **Alt+T** in the editor, or the time lapse button in its pause menu, to show or hide it (all hotkeys are
rebindable in the mod's settings). Its title bar has two tabs, **Viewer** and **FFmpeg / Export** (`src/core/ui/export_tab.*`,
`src/gd/export_panel.*`). What to look at first, in order, is part 3 of `docs/phase6-report.md`; how it works is
`docs/viewer.md`. The setting **"Separate window (experimental)"** (off) adds the window button; expect trouble there first.

**The live view, loop and settings (Phase 7)**: showing the viewer while you edit opens it on the recording as it is being written:
it plays quickly to catch up, then follows a second behind your newest edit (the **LIVE** button; **Alt+L** goes live again after you
paused or scrubbed). **Alt+O** (or the setting "Loop") makes a finished recording start again at its end. Every number the mod used to keep as
a constant is a setting now (recording, storage, viewer, playback, live view, performance); the table, with what each does and when a
change takes effect, is in `docs/live-and-settings.md`; what to look at first is part 3 of `docs/phase7-report.md`.

## 4. Phase 0: replay-layer benchmark (never run by me)
Turn on **P0: run replay-layer benchmark** in the mod settings, open a level in the editor, wait ~70 s (a label shows progress).
It writes `p0_benchmark.csv` to the mod's save folder and logs one line per scenario. Scenarios per object count (1k, 5k, 10k,
25k, 50k): `A d1` real GD sprites, `A d2` two sprites per object (base + detail), `C` one tinted box frame for everything, and
`A d1 off-screen`. `visit_*` = CPU time of the layer's `visit()` with `glFinish()` inside it (so GPU work is included).
Decision rule (assumptions; change them if you disagree): budget for the whole replay view **<= 2.0 ms per frame (p95) at 60 Hz**;
1. `A_sprites_d2_5000_on` visit p95 <= 2.0 ms -> Option A for everything inside the viewport;
2. otherwise `C_boxes_d1_5000_on` <= 2.0 ms -> Option C when the viewport holds more objects than A can afford;
3. `A_sprites_d1_50000_off` visit p95 > 0.5 ms -> culling is a must;
4. Option B (a hidden second `LevelEditorLayer`) only if A and C both fail. Not prototyped (it would touch global editor state).
Phase 5 built Option A (simplified) with Option C's boxes as a level of detail, culling and a node cap, **without having this
benchmark's numbers**; if you run it, the numbers will say whether the Phase 5 defaults are in the right place.

## 5. The recording format (Phase 1)
Read **`docs/gdtl-format.md`** first: it is the normative description of the file (header, chunks, events, keyframes, index,
footer, recovery, compatibility rules). The code is in `src/core/gdtl/`: `model` (events, `ObjectRecord`, `Snapshot`), `codec`
(columnar tables, lossless delta floats), `format` (header, chunk, footer, tags), `index` (chunk / session / bookmark tables),
`writer` (append-only), `reader` (footer fast path, recovery scan, `readEvents`, `readKeyframe`, `findKeyframe`, `verify`), `io`
(`MemoryFile` for tests, `StdFile` for real files). Every call returns `ltl::Result<T>`; nothing throws on bad data.
```
python tools/gdtl_inspect.py recording.gdtl [--json] [--events N] [--chunks]   # independent reader; exit 0 intact, 2 recovered, 1 unreadable
python tests/crosscheck.py        # makes the C++ library and the Python reader agree on ~1700 files
```

## Layout
`src/core` pure logic, no GD headers: `gdtl/` format (Phase 1), `rec/` recorder (Phase 2), `store/` identity and storage (Phase 3),
`replay/` replay engine and live subscription (Phase 4), `view/` what a replay looks like: scene, camera, highlights (Phase 5),
`ui/` the viewer: panel, layout, pointer, transport, time line, REC indicator, what to draw, live follow, reopen policy (Phases 6 and 7),
`settings/` the settings table, loader, sanitizer and mappers (Phase 7) ·
`src/gd` Geode glue: `hooks_editor.cpp` (the thin hooks), `editor_lifecycle.cpp` (open / close / save / playtest, scheduled
self-tests), `recorder_host.cpp` (thread, timer, file), `gd_model.cpp` (read-only view of the editor), `seh.cpp` (hardware-fault
guard), `replay_layer.*` (the replay layer, Phase 5), `selftest_p5.*` (its in-game measurement), `viewer_controller.*` (the viewer's node),
`chrome_node.*` (its drawing), `viewer_input.*` (Geode input and hotkeys), `viewer_window.*` (the experimental window; Phase 6), `settings_host.*` (the mod's settings read through Geode; Phase 7),
`replay_proto.cpp` (Phase 0) ·
`tests` (`format`, `rec`, `store`, `replay`, `view`, `ui` suites, `bench`, `gdstub` stand-ins for the glue compile check) ·
`tools` (`verify_hooks.py`, `gen_hook_doc.py`, `gdstub/gen.py`, `check_isolation.py`, `check_keybinds.py`, `check_settings.py`, `check_glue.sh`, `broma.py`, `gdtl_inspect.py`) ·
`docs` (formats, designs and the phase reports).
