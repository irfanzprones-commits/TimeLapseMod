# Level Timelapse: Phase 2 report (recorder and hooks)

Target: Geode 6.0.0 · GD 2.2091 · Windows. Source only, no binaries.

**Status in one paragraph.** The recorder, its hooks, the writer thread and the diff fallback are written. The pure logic replays scripted and random sessions to exactly the editor's final object list and level header, and passes on four builds (plain, C++20, ASan+UBSan, TSan). The Geode glue is checked against the 2.2091 bindings and compiled against stand-ins. **Nothing has been built with Geode or run in Geometry Dash**, so every statement about the real game below is a prediction until you try it.

## 1. What was built

| Phase 2 item | Where | How it is checked |
|---|---|---|
| Sessions (start when the editor UI is up; end on save-and-exit, exit-without-saving, scene teardown, or game exit) | `rec/recorder.cpp`, `gd/editor_lifecycle.cpp`, `gd/recorder_host.cpp` | `rec_session_start_and_end_frame_the_file`, `rec_second_session_in_the_same_recorder`, `rec_session_ending_inside_a_hook_scope_is_safe` |
| Pause / resume (playtest pauses automatically; manual API; catch-up pass at resume) | `Recorder::pause/resume` | `rec_playtest_pauses_recording_and_reads_nothing`, `rec_manual_pause_catches_up_on_resume` |
| Bookmarks (API only, no UI yet) | `Recorder::bookmark` | `rec_bookmark_lands_after_the_edits_before_it` |
| Hooks: create, delete, transform, property, paste, duplicate, undo, redo, level header, selection boundaries: **43 hooks + 7 lifecycle hooks** | `gd/hooks_editor.cpp`, `gd/editor_lifecycle.cpp`, table in `rec/hook_spec.hpp`, printed in `docs/hook_table.md` | `tools/verify_hooks.py`: 155 OK, 2 WARN (Phase 0 prototype addresses), 0 FAIL; stub compile: 54 override assertions hold |
| Object ids (the mod's own, monotonic, never reused; address reuse detected) | `rec/registry.hpp` | `registry_*`, `rec_address_reuse_is_not_mistaken_for_the_same_object` |
| Action grouping (one action id per user action) | `msg::Edit::action` | `rec_events_of_one_action_share_an_action_id`, `rec_drag_gesture_is_read_once_after_it_settles` |
| Idle detection (2 min) | `Recorder::markIdleGap` | `rec_idle_gap_is_marked_when_activity_resumes`, `rec_quiet_stretch_before_the_end_is_idle_too` |
| Keyframe schedule (start, end, every 2000 events or 5 min active time, at editor save, after resume) | `rec/pipeline.cpp` | `rec_keyframes_follow_the_schedule_and_every_one_is_a_valid_seek_point`, `rec_keyframes_by_active_time_skip_idle_and_pauses` |
| Writer thread (all disk I/O; bounded queue; below-normal priority on Windows) | `rec/writer_thread.*`, `rec/queue.hpp` | 20 tests in `test_parts.cpp`, also under TSan |
| Diff fallback (selection read, object-list comparison, thorough pass before save / at end / after overload) | `Recorder::buildEdit`, `thoroughPass`; `Pipeline` diffs against its shadow state | `rec_unhooked_changes_are_repaired_by_the_thorough_pass`, three random-session tests |

Files, by area: `src/core/rec/` (2,850 lines, no GD headers) · `src/core/gdtl/state.*` (shadow state, new) · `src/gd/` and `src/main.cpp` (1,194 lines of glue, excluding the Phase 0 prototype) · `tests/rec/` (104 tests, fake editor) · `tests/gdstub/` + `tools/gdstub/` (stand-ins and the compile check) · `tools/` (`broma.py`, `verify_hooks.py`, `gen_hook_doc.py`, `check_glue.sh`) · `docs/recorder.md`, `docs/hook_table.md` (generated), README rewritten.
Every file that differs from your Phase 1 zip (compared file by file):
* Retarget to Geode 6.0.0 / GD 2.2091, as you asked: `mod.json`, `CMakeLists.txt` (CMake 3.25), `src/gd/replay_proto.cpp` (one `getSaveDir()` conversion), and the sample number 2081 → 2091 in two comments (`src/core/gdtl/format.hpp`, `src/core/gdtl/model.hpp`), one row of `docs/gdtl-format.md` and four Phase 1 test files (`tests/format/file_util.hpp`, `sim.hpp`, `test_codec.cpp`, `test_file.cpp`).
* Phase 2 wiring: `src/main.cpp` (log line, shutdown on game exit), `src/gd/editor_lifecycle.cpp` (session start and end), `tests/CMakeLists.txt` and `tests/build_tests.sh` (recorder suite), `tools/verify_hooks.py`, `tools/hook_table.json`, `docs/hook_table.md` (now generated), `README.md`.
* The `.gdtl` byte layout, `Writer` and `Reader` are untouched: the Phase 1 tests that pin the layout still pass, with only that sample number changed.

## 2. "Done when" checks

**A scripted session replays to exactly the editor's final object list: PASS (in the tests; not in the game).**
`checkReplayMatchesEditor` records a session through the real recorder, pipeline and `.gdtl` writer, reads the file back with the real reader, and compares the replayed object list (canonical save strings, bit-exact floats) and level header with the fake editor's, then repeats the replay from every keyframe. It is used by every session test, including 150 random sessions with hooked actions only (nothing left for the repair pass), 150 with actions the hooks never see (the repair pass repairs all of it), and 100 with writer overload and manual pauses.
Results on the final sources: 104 recorder tests, 10,135 checks, 0 failed, in four builds (plain; C++20 with the `std::expected` shim; ASan+UBSan; TSan). The Phase 0 and Phase 1 suites still pass (80 format tests, 639,117 checks). The CMake route of `tests/CMakeLists.txt`, never run before, builds and passes 4 of 4. No compiler warnings with `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow`.

**No measurable editor slowdown: NOT PROVEN. Argued from a benchmark on a fake editor.**
The per-action cost on the editor thread is microseconds and does not grow with the level: a hooked call that reads nothing 16 to 23 ns; placing a block 0.8 µs; deleting a block 2 to 3 µs; pasting 100 blocks about 40 µs; one read after a 1000-object drag about 0.4 ms (levels of 10k, 100k and 500k objects). Whole-level reads remain at session start (4 / 43 / 306 ms), before an editor save (a thorough pass: 7.5 / 34 / 155 ms) and for undo / redo. These numbers do **not** include the game's own `getSaveString`, which may dominate the reads.
The benchmark found one real problem, which is fixed: deleting or pasting scanned the editor's whole object list (3 ms at 100k objects, 22 ms at 500k per delete). It now compares object counts first and scans only when they differ (2 to 3 µs). The mod prints its own measured costs into the Geode log at the end of every session (`[LTL] recording ended. ...`), so your first session gives the real figures; please send me those two lines.

**Hooks match the bindings: PASS (static).** Every hook exists in `bindings/2.2091/GeometryDash.bro` (bindings commit c8b5aee) with exactly the parameter types in the table and a concrete Windows address; every `$modify` method has the same parameter and return types, opens the scope of its own hook id, calls the original once and declares no data member (checked by `tools/verify_hooks.py`, mutation-tested). Every glue file compiles with clang against the real Geode `Traits` / `Prelude` / `Enums` headers plus stand-ins, with Geode's own override-detection assertions.
Names that are not hookable in 2.2091 and what is used instead: `EditorUI::colorSelectClosed(ccColor3B)` and `EditorUI::deselectObject()` are `inline` on Windows, so the overloads `colorSelectClosed(CCNode*)` and `deselectObject(GameObject*)` are hooked; `EditorUI::init` is not used (the session starts from the editor layer's marker node). The `CCObject*` overloads of `moveObjectCall` / `transformObjectCall` have addresses but are not hooked: the `EditCommand` overloads and the per-object leaves are.

## 3. Open problems and assumptions

**Known** (a test or a check shows it): the replay equality above; no freed object is ever read in the fake editor; nothing is read while paused or during a playtest; an exception in a read or a failing writer stops recording and never the editor; the writer thread and queue are race-free under TSan; the hook table, signatures and Windows addresses; the log is exact at every editor save and at the end of the session.

**Only suspected** (nothing has run in the game):
1. That each hook fires for the user action I think it does, and that nested calls look like the fake editor's (paste button → `onPaste` → `doPasteObjects` → `pasteObjects` → `createObjectsFromString`; `removeObject` for every deleted object; arrow buttons ending in `moveObject` / `transformObject`). A wrong guess costs timeliness, not correctness at save points: the change shows up at the next boundary or save, and the session summary counts it (`the hooks missed N objects`).
2. That `GameObject::getSaveString(layer)` has no side effects and is cheap enough to call in a loop over a whole level on the main thread.
3. That `GameObject::m_uniqueID` differs between two objects that lived at the same address.
4. The undo-stack layout (`UndoObject::m_objects` / `m_objectCopy`, `GameObjectCopy::m_object`): read from the bindings, only used as hints.
5. That the property popups change objects without any hookable call while open (found by a 1 s poll for 20 s, at selection change, at save, at the end).
6. That `onSaveAndExit` / `onExitNoSave` always leave the editor, and that `onExitEditor` may only open a confirmation.
7. MSVC: never compiled with MSVC or the Geode toolchain. The `__try` / `__except` guard and the thread-priority call were only syntax-checked (clang, Windows target). `src/gd/replay_proto.cpp` (Phase 0) was edited for Geode 6 (`getSaveDir()` conversion) and is the one glue file not compile-checked.

**Limits I know about:**
* An unreported creation and an unreported deletion inside the same action cancel out in the count check and wait for the next thorough pass (pinned by a test; exact at every save).
* Undo / redo still compare the whole object list (a few ms at 100k objects on the fake editor), and a thorough pass reads every object before each editor save.
* Memory: about 110 bytes per object on the editor side and 130 on the writer side for plain objects (about 24 MB at 100k objects); objects with groups or triggers cost more.
* One new file per editor session, named `<level>-<unix ms>.gdtl` (placeholder until Phase 3). If the disk fails, recording stops and only the Geode log says so (no UI until Phase 6).
* Timing constants (settle 250 ms, idle 2 min, watch 20 s, keyframe every 2000 events / 5 min) are code defaults, not settings.

## 4. Deliberately left out

One file per level, UUIDs, level fingerprints, autosave policy and retention (Phase 3). The replay engine (Phase 4) and the replay layer in the editor (Phase 5). All UI: hotkeys, the bookmark and pause buttons, a recording indicator, a notice when recording stops (Phase 6). Cosmetic recording (camera, selection, cursor, clicks) and every user setting (Phase 7). Nothing reads recordings back into the game, and nothing uses the network.

Next: try it in the game if you can (`README.md` section 3) and send me the two `[LTL] recording ended` lines and the first compile error if there is one; or say "Continue with Phase 3".
