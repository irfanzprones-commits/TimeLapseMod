# The recorder (Phase 2)

What the mod does while a level is open in the editor, how it stays out of the editor's way, and which parts are proven and which are only assumed.
Source: `src/core/rec` (pure logic, no GD headers, unit-tested) and `src/gd` (Geode glue). The file it writes is the Phase 1 `.gdtl` format (`docs/gdtl-format.md`).

**Read this first: nothing here has run in Geometry Dash.** The pure logic is tested against a fake editor; the glue is checked against the 2.2091
bindings and compiled against stand-ins. Section 7 separates what is known from what is only suspected.

## 1. The rules it keeps

| Rule | How it is kept | Where it is checked |
|---|---|---|
| Hooks are thin: they only enqueue / flag | A hook opens a `Recorder::Scope` for its hook id, may pass the objects the game function produced or is about to delete (bare numbers), calls the original once, returns its result unchanged. Nothing is read, hashed, parsed or written in a hook. | `tools/verify_hooks.py` (every `$modify` method opens exactly the scope of its own hook id and calls the original exactly once) |
| A failure of the mod can never block the editor or saving | Every `Recorder` entry point is `noexcept` and catches everything: the recorder switches itself off (state `Stopped`) and the game carries on. The writer thread latches a failure the same way. Reads of game memory run under a hardware-fault guard (`src/gd/seh.cpp`, SEH on Windows): an access violation becomes a C++ exception that stops the recorder instead of crashing the editor. | `tests/rec/test_recorder.cpp` (`rec_exception_while_reading_the_editor_switches_recording_off`, `rec_writer_failure_stops_the_recorder_but_not_the_editor`, `rec_a_failing_writer_is_noticed_at_the_next_hook`, ...); `tests/rec/test_pipeline.cpp` (disk failure, factory that throws). The SEH branch is only syntax-checked (clang, Windows target). |
| Never writes to level data | The recorder only reads: `getSaveString`, the object list, the selection, the level header. Recordings are separate files in the mod's save folder. No setter of the game is called anywhere in the recorder's glue (only hooks, reads, and one `CCNode` marker added to the editor layer). The Phase 0 replay benchmark (`replay_proto.cpp`) is the exception that proves nothing about Phase 2: it is off by default (a mod setting), adds sprites to the scene when switched on, and never touches level data. | review of `src/gd` |
| All disk I/O on a background thread | Files are created, written, flushed and closed by `WriterThread` (`src/core/rec/writer_thread.cpp`). The editor thread only calls `push()`, which takes a mutex for a few instructions and never waits for the disk. The thread runs at below-normal priority on Windows. | `tests/rec/test_parts.cpp` (writer-thread tests, also under ThreadSanitizer) |
| No per-frame work in the editor | There is no `update` / `schedule` callback. The only timer is one-shot (the "settle" timer, see 3.2) and it is owned by the writer thread, which only hands a call to the game's main thread via `queueInMainThread`. | `grep schedule src/gd` (the only hit besides Phase 0 is the Phase 0 benchmark's one-shot) |
| Pure logic has no GD headers | `src/core` includes nothing from GD, cocos or Geode. | the tests build with plain g++ and no SDK |
| Hook the user action, read the final state, write one event; never hook low-level setters | See `docs/hook_table.md`: nothing hooks `GameObject::setPosition` / `setRotation` / `setScale`. A drag is many `moveObject` calls; they are merged and the objects are read once, after the gesture settles. A diff at the action boundary is the fallback (section 4). | `rec_drag_gesture_is_read_once_after_it_settles` and the random sessions |
| The mod assigns its own object ids | `IdRegistry` hands out recording ids (`rid`) that grow monotonically and are never reused in a session. A game pointer is only a key; `GameObject::m_uniqueID` is stored beside it to tell two objects apart that lived at the same address at different times. | `rec_address_reuse_is_not_mistaken_for_the_same_object`, `registry_*` |
| Cosmetic events (camera, selection, cursor, clicks) are off | Only structural events are recorded. The format has channels for the others, but nothing in the recorder writes them and the viewer draws none, so there is nothing to switch on (Phase 7 did not add the setting: `docs/phase7-report.md`). | (nothing to test) |

## 2. How the pieces fit

```
 editor thread (the game's main thread)                         writer thread                    disk
 ───────────────────────────────────────                        ─────────────                    ────
 hook ──scope──▶ Recorder ──Message(Edit/Pause/...)──▶ BoundedQueue ──▶ Pipeline ──▶ gdtl::Writer ──▶ .gdtl
  (thin)         registry, pending state,                 (weight cap;     shadow State, diff → events,
                 settle timer, idle detection             droppable        keyframe schedule, flush cadence
                                                          edits)
```

* `Recorder` (`recorder.hpp/.cpp`): everything that touches the game. It reads the final state of the affected objects, parses the save string
  (`save_string.cpp`), skips objects whose string did not change (hash), and sends **one `Edit` message per user action**.
* `Pipeline` (`pipeline.hpp/.cpp`): everything that touches the file. It keeps a shadow copy of the level (`gdtl::State`), diffs every observed
  object against it, writes the events (`ObjectsCreated`, `ObjectsDeleted`, `ObjectsTransformed`, `ObjectsPropertyChanged`, `LevelSettingsChanged`,
  `UndoApplied`, `RedoApplied`, pause / resume / bookmark / session start and end), writes keyframes, and flushes. Every event is applied to the
  shadow at the moment it is appended, so "shadow == replay of everything written so far" holds by construction and a keyframe built from the shadow is exact.
* `WriterThread` (`writer_thread.hpp/.cpp`) owns the queue and the pipeline, flushes on its own when the editor goes quiet, and runs the timer.
* The glue: `hooks_editor.cpp` (43 scope / boundary hooks), `editor_lifecycle.cpp` (open, close, save, playtest), `recorder_host.cpp` (starts the thread, bridges the
  timer to the main thread, creates the file, logs a summary), `gd_model.cpp` (a read-only view of the editor behind the `IEditorModel` interface).

## 3. What is recorded, and when

### 3.1 Sessions
A session is one open of the editor. It starts when the editor's UI is up (`EditorSentinel::onEnter`, a marker node added in `LevelEditorLayer::init`): every object is read once and
becomes the first keyframe (`SessionStart`). It ends on `EditorPauseLayer::onSaveAndExit` / `onExitNoSave` (before the original replaces the scene, so the editor is still readable),
or when the marker leaves the scene (`onExit`), or when the game exits (`$on_game(Exiting)`: the queue is drained, the file is closed, the thread joined). The end reason is stored.
Phase 2 writes **one new file per session**, `<mod save folder>/recordings/<level name>-<unix ms>.gdtl`. That is a placeholder: which file belongs to which level is Phase 3.

### 3.2 What the hooks do (roles)
See `docs/hook_table.md` for every hook with its signature. Four roles:
* **Flush**: when the outermost scope of such a hook ends (placing a block, deleting, a button), read what the action touched and send it now.
* **Defer**: part of a continuous gesture (dragging calls `moveObject` every frame): only note that the selection changed. A one-shot timer reads the selection once, 250 ms after the last call
  (`RecorderConfig::settleMs`). A different kind of action starting, the selection changing, a save, or the end of the session reads it earlier.
* **Watch**: like Defer, for the functions that open a popup that edits the selected objects (edit object, group, colour, HSV, special) without calling any hookable function while it is open.
  The selection is re-read once a second for up to 20 s (only while at most 300 objects are selected) and whenever the selection is about to change.
* **Boundary**: the selection is about to change (`selectObject`, `selectObjects`, `deselectAll`, `deselectObject`): write what is pending before the selection moves on.

Nested hook calls (a paste that calls `createObjectsFromString` that calls `createObject`) are folded into the outermost scope. **Bulk operations** (more than 8 flush scopes within 50 ms) are read once at the end instead of once per scope.

### 3.3 Object ids, grouping, origin
Every object gets a recording id when the recorder first sees it. All events written for one user action share an **action id** (`Edit::action`; 0 when an action wrote a single event), so a replay can step "one action at a time".
Created objects carry an **origin**: placed, pasted or duplicated (from the hook scope they were created in).

### 3.4 Pause, resume, bookmarks
* The editor playtest pauses recording (`onPlaytest` / `onStopPlaytest`): nothing is read while the game moves objects around.
* `Recorder::bookmark(label)` is called by the viewer (Phase 6: the bookmark hotkey and button, through `addBookmark()` in `recorder_host.cpp`). `Recorder::pause(PauseReason::Manual)` / `resume()` exist and are tested, but **nothing in the mod calls them yet**: the viewer of Phase 6 has no pause button (its REC indicator would show `PAUSED`). Edits made while paused are caught up by a thorough pass at the resume.
* **Idle detection**: when there was no recorded activity for 2 minutes, the gap is written as a `RecordingPaused(Idle)` / `RecordingResumed` pair (when activity resumes, or when the session ends), so a replay can skip it and so active time excludes it.

### 3.5 Keyframes and flushing
A keyframe is a complete snapshot, the seek points of a replay. They are written at session start and end, every 2000 events or 5 minutes of **active** time (paused and idle time do not count), at every editor save (after the save, and flushed),
and after a manual pause is lifted. The writer flushes unflushed events at least every 5 s, so a crash loses at most that much (the Phase 1 reader recovers a file that was never closed).

### 3.6 Level header
The level settings string (colour channels, speed, background ...) is re-read when `levelSettingsUpdated` runs, when a colour popup closes, and in every thorough pass; a changed header becomes a `LevelSettingsChanged` event.

## 4. The fallback: when a hook is missed

Hooks are the fast path; three nets sit underneath it, and a hook that stops firing after a game update shows up in the numbers instead of silently losing data.

1. **Selection read** (kSelection): actions that change the selected objects read the selection at the end, so a missing leaf hook does not lose a move, rotate, colour or property change.
2. **Object-list comparison** (kMembership): actions that can create or delete objects (paste, duplicate, delete, undo, redo) compare the editor's list with the recorder's registry and find creations and deletions the hooks did not report.
   This is the one read whose cost grows with the level (it walks every object), so it is **skipped when the object counts agree** (`IEditorModel::objectCount()`, one `CCArray::count()`): when the hooks reported every creation and deletion
   of the action, the registry already holds as many objects as the editor and there is nothing to find. It always runs for undo / redo (their candidates need the editor's list) and in a thorough pass.
   What the count cannot see: an unreported creation and an unreported deletion inside the **same** action cancel out. That is repaired by the next thorough pass; `rec_a_hidden_creation_and_a_hidden_deletion_in_one_action_wait_for_the_thorough_pass` pins the behaviour.
3. **Thorough pass** (reads every object, never skips the comparison): before the editor saves (`LevelEditorLayer::saveLevel`), when the session ends, when a manual pause is lifted and after the writer refused a message (overload; the recorder then
   resynchronises with every object and the complete list). After it, the log equals the editor exactly. Everything it had to repair is counted (`RecorderStats::thoroughFound`, mirrored on the writer side by `PipelineCounters::thoroughChanges`) and printed in the session summary
   in the Geode log: **a non-zero number means a game function changes objects that this mod does not hook.**

The log is therefore *eventually consistent between save points and exact at them*. The tests that pin this: `rec_unhooked_changes_are_repaired_by_the_thorough_pass`, `rec_random_sessions_hooked_actions_only` (150 seeds: nothing left for the repair pass),
`rec_random_sessions_with_actions_the_hooks_never_see` (150 seeds: the repair pass really is needed, and fixes everything), `rec_random_sessions_with_overload_and_manual_pauses` (100 seeds).

## 5. Undo and redo

`EditorUI::undoLastAction` / `redoLastAction` and the `LevelEditorLayer` versions are hooked. Before the original runs, the glue collects the objects the newest undo-stack entry may refer to (bare numbers, hints only: they are read afterwards only if the same object is still in the editor's own list).
After it, the recorder compares the editor's list with its registry, reads the selection, and writes an `UndoApplied` / `RedoApplied` marker followed by the events that explain the difference. The tests cover both ways the game could implement it: undo that calls the hooked functions
internally, and undo that changes objects with no hook at all (`rec_undo_and_redo_through_hooked_and_silent_internals`). **The layout of the undo stack in the real game is read from the 2.2091 bindings but never seen running** (section 7).

## 6. What it costs (measured on a fake editor; read the limits)

`tests/bench/bench_recorder.cpp`, g++ -O2 on a 2-core Linux container, fake editor, one run on an otherwise idle machine (repeat runs differ by about 20 %). **It does not include the game's own `getSaveString`**, which is called once per object read and may well dominate the numbers below that read objects.
The hook figures come from the recorder's own `CostMeter`s, the same ones the mod prints into the Geode log at the end of every session, so your in-game numbers are directly comparable (`[LTL] recording ended. Editor-thread cost: ...`).

| Editor thread, level of | 10 000 | 100 000 | 500 000 objects |
|---|---|---|---|
| a hooked game call that reads nothing (scope open + close; outermost / nested) | 16 / 9 ns | 17 / 9 ns | 23 / 11 ns |
| placing one block (hook scope + read + parse + send), mean | 0.8 µs | 0.9 µs | 0.8 µs |
| deleting one block, mean (before the count check: 205 µs / 3.0 ms / 21.9 ms) | 2.1 µs | 2.0 µs | 2.8 µs |
| pasting 100 blocks, mean (before the count check: 0.28 ms / 3.1 ms / 23.7 ms) | 38 µs | 41 µs | 45 µs |
| pasting 5000 blocks | 2.3 ms | 2.3 ms | 2.0 ms |
| dragging 1000 selected blocks: per frame (1000 hook calls) / the one read after the gesture | 16-30 µs / 0.37 ms | 17-30 µs / 0.41 ms | 23-30 µs / 0.49 ms |
| flipping 1000 selected blocks, mean | 0.37 ms | 0.46 ms | 0.37 ms |
| session start: reads every object once | 4 ms | 43 ms | 306 ms |
| thorough pass (editor save, end of session, resume from a manual pause) | 7.5 ms | 34 ms | 155 ms |

* The cost of an ordinary action does not grow with the level any more. What still does: undo / redo (they compare the whole object list) and the two whole-level reads in the last two rows. **Those reads call `getSaveString` once per object**; the game's own save also builds a save string for every object (as far as I know, not verified), so a thorough pass probably roughly doubles that part of a save. Its real cost in your game is the `thorough passes (mean ... ms)` figure in the log.
* Writer thread (background): the initial keyframe takes 2 / 40 / 232 ms, and an edit costs about 0.6 µs per object record plus a keyframe of the whole level every 2000 events (that keyframe is most of the writer's time on a big level). It runs at below-normal priority.
* Memory: about 110 bytes per object on the editor-thread side (registry) and about 130 bytes per object on the writer side (shadow copy of the level) for objects without extra properties; objects with groups / triggers cost more. That is roughly 24 MB for a 100 000-object level.
* Percentile columns the mod prints (`p95 <= ...`) are upper bounds of power-of-two buckets, not exact values.

**"No measurable editor slowdown" is therefore argued, not proven**: the per-action cost is microseconds on a fake editor and independent of the level size; the game's own `getSaveString`, the cache behaviour of real `GameObject`s and the first run in the game are not in these numbers.

## 7. Known, and only suspected

**Known** (a test or a check shows it):
* A scripted or random session replays to exactly the editor's final object list and level header, bit for bit, from every keyframe (`checkReplayMatchesEditor`; sessions with undo / redo, pastes, drags, popups, saves, playtests, idle gaps, pauses, overload, and unhooked changes).
* The recorder never reads a freed object in the fake editor (`deadReads == 0` after every test), never reads while paused or during a playtest, and survives exceptions from the editor and from the writer.
* Every hook exists in the 2.2091 bindings with exactly the parameter types written in the hook table and a concrete Windows address; every `$modify` method has the same parameter and return types, opens the scope of its own hook id and calls the original once; no `$modify` class has a data member.
* The writer thread and the queue are race-free under ThreadSanitizer in the tests that exercise them.

**Only suspected** (nothing here has run in the game):
1. **That each hook fires for the user action I think it does** and that the nested calls look like the fake editor's (for example that the paste button reaches `onPaste` -> `doPasteObjects` -> `pasteObjects` -> `createObjectsFromString`, that `removeObject` runs for every deleted object, that the arrow buttons end in `moveObject` / `transformObject`). A wrong guess does not lose data at save points (section 4); it makes a change appear at the next boundary instead of at the action. The session summary counts it.
2. **That `GameObject::getSaveString(layer)` has no side effects and is cheap enough** to call on the main thread at the end of a hook scope, from a timer, and in a loop over the whole level. It is what the game itself calls when saving.
3. **That `GameObject::m_uniqueID` differs between two objects that lived at the same address.** If it does not, the recorder still ends exact at save points, but may describe an unhooked delete + create at the same address as one object that changed.
4. **The undo stack layout** (`UndoObject::m_objects` / `m_objectCopy` / `GameObjectCopy::m_object`). It is only used for hints; a wrong reading yields numbers that are not in the editor's list and are ignored.
5. **That the popups edit the selected objects without hookable calls**, and that polling once a second for 20 s finds the edit (otherwise it is found when the selection changes, on save, or at the end of the session).
6. **That `EditorPauseLayer::onExitEditor` may only open a confirmation** (so it is only logged and the marker node's `onExit` ends the session), and that `onSaveAndExit` / `onExitNoSave` always leave the editor.
7. **MSVC**: nothing was compiled with MSVC or built with the Geode toolchain. The glue was compiled with clang against the real Geode `Traits` / `Prelude` / `Enums` headers plus stand-ins (`tools/gdstub`); the `__try` / `__except` guard and the thread-priority call were only syntax-checked for the `x86_64-pc-windows-msvc` target.
8. **Everything about timing in the real game**: see section 6.

## 8. Not in Phase 2 (on purpose)
One file per level, level fingerprints, UUIDs, the autosave policy and retention (Phase 3). The replay engine (Phase 4) and the replay layer in the editor (Phase 5). Every piece of UI: hotkeys, bookmark / pause buttons, a recording indicator, notifications when recording stops (Phase 6 built the hotkeys, the bookmark button and the indicator, which shows only while the viewer is open: `docs/viewer.md`; a pause button and a notice when recording stops were not built).
Cosmetic recording (camera, selection, cursor, clicks): not built (see the table in section 1). The settings of Phase 7 (`docs/live-and-settings.md`) fill `RecorderConfig` and `PipelineConfig` (`settings::recorderConfig`, `settings::pipelineConfig`); the editor-ready glue reads them at every editor session, and makes the store, the writer thread and the recorder again when any setting differs from the ones they were made from (the writer is drained and joined first; a session that runs is never touched). Networking: none, ever.
