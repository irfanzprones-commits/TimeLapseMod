# Phase 7 report: live mode and settings

Scope (from the brief, as I have it): the LIVE badge, catch-up, follow live, loop, and all settings with their defaults.
Done when: the brief's "done when" line for this phase is not in my notes (only the scope list above is), so part 2 checks **every
item of the scope**, as the Phase 6 report did, plus what the earlier reports handed over to this phase (the live subscription of Phase 4
and the viewer's snapshot-only open of Phase 6). If your criterion is a different one, say so and I will check that one.

**Nothing in this report has run in Geometry Dash.** The live logic and the settings logic are pure code (no GD, Geode or cocos2d
header), tested against a real writer, a real live hub and a real replay engine (the recording is played from a generated script in real time, not made by the game; the real recorder pipeline has its own tests in the replay suite); the game-facing half (reading
Geode's settings, wiring the recorder host and the viewer controller) is compile-checked against the real Geode headers, plus
hand-written stand-ins for the parts of the Geode and cocos2d API the glue uses. The Geode build itself has not been done. Design and
how-to: `docs/live-and-settings.md`.

## 1. What was built

**Settings** (`src/core/settings/`, 489 lines, no GD or Geode header)

| File | What it does |
|---|---|
| `settings.def` | the one list of the 28 settings (9 bool, 9 int, 8 float, 2 choice): key, default, range or choices |
| `settings.hpp/.cpp` | the `Settings` struct built from the list; `sanitized()` (clamps, NaN and infinity, unknown choices fall back to the default); `load(ISettingsSource&)` (a missing or wrong-typed value is the default, with a problem noted); the mappers `storagePolicy`, `pipelineConfig`, `recorderConfig`, `engineConfig`, `viewConfig`, `viewerConfig`, `liveMemoryBytes` |

**Live mode and loop** (pure logic; `src/core/ui` is now 4,042 lines, 3,447 at the end of Phase 6)

| File | What it does |
|---|---|
| `ui/live_follow.*` | `LiveFollower` (Off, CatchingUp, Following, Detached) and what it asks of the clock each frame; `liveStatusOf(hubStatus, openedLive)` (live, ended, stale) |
| `ui/reopen_policy.*` | `ReopenPolicy`: an open begins at least 1.5 s after the previous one; 3 of the viewer's own reopenings within 90 s switch the live view off for the editor session |
| `ui/async_open.*` | `liveJob` / `liveFileJob`: open the recording (the reader is asked for once), join it with the live hub's session, build the engine and say whether the picture is live (a file that was read before the hub attached is an error, not a wrong picture) |
| `ui/session.*`, `viewer.*` | catch-up, follow, detach, go live, end, the one automatic reload of a stale picture, loop; settings that change while the viewer is open |
| `ui/chrome.*`, `layout.*`, `hotkeys.*`, `commands.hpp` | the LIVE badge and button (in the place of Fit and Reload while the recording is written), the loop mark, the tooltips, two new hotkeys (go live Alt+L, loop Alt+O; 16 in all) |
| `replay/clock.*` | `PlaybackClock`: a speed override (the catch-up) and a ceiling (the follow point) |
| `rec/messages.hpp`, `pipeline.cpp`, `flush_barrier.hpp` | `DetachTap{only}`: a tap that lets go late detaches only itself, never a newer viewer's tap |

**The glue** (`src/gd/`; viewer part now 1,936 lines, 1,825 at the end of Phase 6; compile-checked only)

| File | What changed |
|---|---|
| `settings_host.*` (new) | reads the 28 settings through Geode's typed setting objects, counts changes with `listenForAllSettingChanges`, re-reads only after a change, never throws |
| `recorder_host.*` | takes its configuration from the settings; "Record my edits" off means no host work and no recordings folder; makes the store, the writer and the recorder again when a setting changed; `recordingSource(hub)` attaches the live hub; `detachLiveTap()` |
| `viewer_controller.*` | opens with a `LiveHub` of the configured size, waits up to 5 s for the writer to take it, applies changed settings between frames, throttles reloads, toast for notices |
| `main.cpp` | installs the settings watch when the mod has loaded |

**Tests, tools, docs.** `tests/ui/` went from 258 tests at the end of Phase 6 to 381: 106 in new files (`test_settings.cpp` (13), `test_live_follow.cpp` (15), `test_live.cpp` (49), `test_live_viewer.cpp` (13),
`test_async_live.cpp` (8), `test_reopen_policy.cpp` (8); the rig is `ui_live_rig.hpp`) and 17 added to the chrome, layout, hotkey, pointer, panel, session and viewer
tests; `tests/replay/`: clock override and ceiling, the named-detach test. `tools/check_settings.py` (new: `settings.def` against `mod.json`),
`check_isolation.py` and `tools/gdstub/gen.py` extended, stand-ins for Geode's setting classes in `tests/gdstub/include/geode_stub.hpp`.
`mod.json`: 28 settings in six groups (Recording, Storage, Viewer, Playback, Live view, Performance) and 16 keybinds.
Docs: `docs/live-and-settings.md` (new), `viewer.md`, `storage.md`, `recorder.md`, `replay-engine.md`, `README.md` brought up to date.

## 2. The scope, item by item

| Item | What I checked | Result |
|---|---|---|
| **LIVE badge** | `test_chrome.cpp`, `test_panel.cpp`, `test_live_viewer.cpp`: red while following, amber while catching up ("Catching up with the recording: 0:12 behind"), plain with a red dot when detached ("Go live (0:12 behind)"), dim without a picture, it takes the place of Fit and Reload while the recording is written and not otherwise, hit area and tooltips | passes |
| **Catch-up** | `test_live.cpp` on a real writer, a real hub and a real engine with a script played in real time: the viewer starts at the session being recorded (earlier sessions are skipped), plays at the catch-up speed, ends the catch-up about a lag behind the end, speeds below 1x are raised to 1x; `test_clock.cpp`: override and ceiling | passes |
| **Follow live** | `test_live_follow.cpp` (the state machine, settings that make no sense, a quiet recording, random frames) and `test_live.cpp`: follows within the lag; the lag shrinks while nothing is recorded; pause, scrub, jump, a slow speed and "go to the start" let go; the LIVE button, Alt+L and "go to the end" come back; the recording ending takes the badge away; a stale picture asks for one reload | passes |
| **Loop** | `test_live.cpp`, `test_live_viewer.cpp`: a finished recording that played to its end starts again as a jump (nothing lights up), never a live one, not one that was paused or left at its end, the setting wins over an earlier key press, otherwise the key's choice stays | passes |
| **All settings with defaults** | `test_settings.cpp`: the table is complete and every default is inside its range, the sanitizer, the loader, each mapper, and that every setting changes at least one derived value; `tools/check_settings.py`: `settings.def` = `mod.json` (key, type, default, range, choices), 16 keybinds, 8 titles, 2 development switches | passes: 28 settings |
| **Settings reach the parts that use them** | the viewer settings that change while it is open (fit seconds, jump, live follow, catch-up, lag, loop, window button, open mode): `test_live_viewer.cpp`; the others are read when a recording is opened or an editor session begins | the pure half passes; the glue that reads Geode and calls these is **compile-checked only** |
| **The live feed itself** | `test_live_pipeline.cpp` (10; the named detach is new in this phase): a viewer on the real pipeline follows the recorder, also with the writer on its own thread and a real file; attaching gives the session exactly as the file has it; a second session ends the hub; a tap that throws is dropped without changing the recording; a failing recording or a full disk tells the viewer; an overflowed hub is not joined; a detach that names a tap lets go of that tap and no other. `test_async_live.cpp` (8): the job opens the recording with the hub's session and the engine goes on growing; nothing being recorded shows the file as it is; a reader that cannot be opened or a missing file fails with its reason and hands over nothing; a file read before the hub attached is an error, not a wrong picture; the reader is asked for once; a cancel; a real file through `liveFileJob` | passes |
| **A live picture that cannot go on** | `test_live_viewer.cpp`, `test_reopen_policy.cpp`: the picture asks for one reload, reloads come 1.5 s apart at the soonest, 3 automatic reopenings within 90 s switch the live view off | passes |
| **"Record my edits" off** | `settings::recorderConfig` and the flag are tested; what `onEditorReady()` does with it (no writer thread, no folder, the viewer says why) is glue | **compile-checked only** |
| **Nothing touches the editor or the level** | `tools/check_isolation.py`: 32 files against the 772 classes of the real bindings; the viewer glue names no game class and installs no hook; `src/core` includes no Geode, cocos2d or Windows header; no hook was added (50 table rows = 50 `$modify` methods) | passes |
| **Threads** | the live job and the hub's feed run off the main thread; ThreadSanitizer, all suites | passes (see below for the 7 warnings it found in my own tests) |
| **Whole suites, final tree** | plain C++23 `-O1`: format 81, recorder 104, storage 97, replay 144 (42.5 million checks), view 127, viewer **381** tests (716,772 checks), p0 passed. The same under C++20, ASan + UBSan and TSan | **0 failed in every mode** |
| **Do the tests notice a wrong live viewer?** A mutation harness (scratch, not shipped): **617 hand-made faults** in `src/core/ui/` (366 from Phase 6, 251 for this phase: the follower, session, chrome, layout, settings mapping, the live job, the reopen policy) | **593 noticed, 24 survive**, each judged equivalent by reading (the 16 of Phase 6 and 8 new, below) |
| **Cost of following a live recording** | `bench_replay`, live section (this machine, one thread, in-memory files, no game): the engine takes in 200 new events in 0.05 ms mean on a level that ends with about 8,300 objects (p95 0.07 ms, max 0.18 ms), 0.15 ms on about 52,000 objects (p95 0.16 ms, p99 1.7 ms, max 2.0 ms) and 0.57 ms mean on about 199,000 objects (median 0.04 ms, p95 0.09 ms, max 7.9 ms); a refresh with nothing new costs 0.000 ms; the hub takes in an event in 0.3 to 1.9 microseconds | measured without the game |
| **The glue compiles** | `tools/check_glue.sh`: hooks vs bindings, the hook table, `clang++ -fsyntax-only` of all 12 glue units (+ the Windows branches) against the real Geode headers, isolation, keybinds, settings | passes: 155 OK, 2 WARN (the two ObjectToolbox address notes of earlier phases), 0 FAIL |
| In-game run | | **not done** |

**The 8 new surviving mutants** (equivalent; the reason is what makes them equivalent). `session-follow-when-failed` (a failed session has
already ended the follower); `session-loop-ignores-paused` (at the end of a recording that stops, the clock is never playing, so the check
only moves a restart by one frame); `session-loop-while-resume-pending` and `session-follow-seeking-ignores-resume` (the state they would
add is already covered by the checks beside them); `session-follow-quiet-negative` (the follow point clamps the quiet time itself);
`session-follow-seeking-ignores-drag` (a drag pauses the clock and detaches, and the verdicts need a playing clock);
`session-follow-inactive-still-runs` (a follower that is off asks for nothing, so clearing nothing is a no-op);
`viewer-scrubber-put-off-for-sessions` (an engine's session list is fixed when it is made).

**Found and fixed in this phase.** In my own code, since the last checkpoint: a viewer that let go of its live feed late would have detached
a *newer* viewer's feed (now `DetachTap{only}`, with a test); the "do not reopen too fast, give up after 3" logic lived in the glue where nothing could test it
(now `ReopenPolicy`, 8 tests, 22 mutants); the recorder host would never have retried starting its writer thread after one failed start (found by reading;
now retried at the next editor open); with recording off, a leftover session of a closed editor was ended but its model stayed attached (found by reading; now
detached too). By tests and tools: seven ThreadSanitizer data-race warnings, all in **my new live-job tests** (a helper opened the file on the
worker thread and touched the test harness's non-thread-safe check counter; no production code, fixed in the tests); seven live-job mutants survived at first
because no test opened a real file through `liveFileJob`, checked the error text with its code, or counted reads (an error-text check and two tests added, all killed now); a duplicate
declaration (`ZStringView`) and a wrong error-code name in my Geode stand-ins; five mutant patterns whose target code had moved during this phase (re-aimed, all killed). The earlier stages of the phase (the settings
core and the live follower, session and chrome changes) ended with the 214-fault live run showing only the 8 equivalent survivors; I did not keep a per-gap list
of what that run exposed along the way, so none is claimed here.

## 3. Open problems and assumptions

**How to look (the thing I most need):** build the mod, open any level in the editor, place a few blocks, press **Alt+T**. In this order:
1. The viewer opens with a red **LIVE** button where Fit and Reload were. It should show your edits so far quickly (catch-up, 32x), then follow:
   place or delete a block and it should appear in the viewer within about a second.
2. Pause (Alt+P), or click on the time line: the button turns plain with a red dot (its tooltip says how far behind it is). Click it, or press **Alt+L**: it catches up again.
3. Open the mod's settings and change "Loop", "Catch-up speed" or "Stay behind the live edge" while the viewer is open: they are meant to apply at once (do the badge and the following
   change the way the description says?). "Camera", "Playback speed" and the other settings of the Playback and Performance groups apply the next time a recording is opened, and a live
   viewer has no Reload button, so check those in the next editor session. Does each entry of the settings page read the way its description says?
4. Turn "Record my edits" off, leave and enter the editor, press Alt+T: it should say recording is turned off in the settings; no new file in the recordings folder.
5. Close the editor while the viewer is live, and open another level: nothing should break, and the new viewer should follow the new level.
6. Set "Memory for the live view" to 16 (it applies when a recording is opened, so enter the editor again afterwards), then on a big level keep editing: the toast
   "The live view kept going out of date ..." is the designed outcome.
7. Only then the separate window (as in Phase 6); expect trouble there first.

**Known (found by tests, the benchmark or reading the code)**
* **The live view starts at the session being recorded.** Earlier sessions of the same level are in the time line but the catch-up skips them.
* **A reload does not restore the position.** Every open starts again (a live one catches up to the live edge in seconds).
* **The hub's memory estimate is about twice the real heap** (160 bytes per object against 86 to 87 measured), so the bound is reached at about half of the real memory it names.
  In the benchmark (a keyframe every 2,000 events; the recorder's own spacing of keyframes was not looked at here) a level of about 52,000 objects held 150 MB of estimate after
  12 keyframes and one of about 199,000 objects 187 MB after 5, against the default 256 MB: a long session on a very large level will eventually fill the hub. The viewer then opens the
  recording again by itself (a new hub starts its budget again); three of those within 90 s switch the live view off for the editor session and a toast says so. A small bound on a large level does this at once.
* **Recording settings take effect at the next editor open**, not mid-session; a session that is running goes on when "Record my edits" is turned off.
* **Any changed setting makes the recorder be built again at the next editor open** (the writer is drained and joined first), not only the recording ones.
* **A live viewer has no Reload button** (the LIVE button takes its place), so the settings that apply at the next open (Camera, Highlight edits, Playback speed, Skip idle stretches,
  Adaptive speed, Memory for the live view and the Performance group) reach a live viewer only when it opens a recording again: in the next editor session, or when the viewer reopens
  itself. The camera has its key (Alt+V) and the speed has its buttons for changing it right away; the other settings have no control in the viewer.
* **A hidden viewer stays attached to the feed** (bounded by the memory setting) and takes in what accumulated when it is shown again. By the benchmark the engine
  takes in a new event in about 0.25 to 3 microseconds (the mean over 200-event refreshes, depending on the size of the level), so a backlog of 20,000 to 50,000 events would cost
  very roughly 5 to 140 ms at the first frame after showing: a visible hitch, extrapolated from the per-event figures and not measured.
* **If the writer thread does not take the feed within 5 s** the recording opens as it is (not live) and the viewer reopens itself once it notices.
* **"Camera: follow-editor"** follows the edits as well, because this version records no camera movement (said in the setting's text).
* **A frame between the viewer's two per-frame calls can show the previous layout** if the engine fails in between; the next frame corrects it.
* Phase 6's list of suspected problems (input events, placement, drawing, clipping, the separate window) applies unchanged: nothing in this phase made any of it more certain. Two of Phase 6's known items are addressed here: a recording opened now is no longer only a snapshot (it can follow the live recording), and the memory the live feed may take is now bounded (`live-memory-mb`); the memory of a hidden viewer's opened recording is otherwise as in Phase 6.

**Suspected / not verified (needs the game)**
* **Geode's setting events.** That `listenForAllSettingChanges` fires for changes made on the settings page, that the string settings accept only their `one-of`
  values, that `Mod::getSetting` plus the typeinfo cast gives the typed objects across the mod boundary: all read from the 6.0.0 headers, none run.
* **That the writer thread takes the live hub in well under 5 s** on a real machine while the editor is busy, and what the first catch-up costs in a big level.
* **That the badge, the loop mark and the tooltips look right** and are not clipped in a narrow panel (the layout is tested for overlap, not for beauty).
* **What a settings page of 28 entries and 16 keys feels like**, whether the groups are in a good order, and whether the descriptions are clear.
* **Everything the compile checks cannot show:** the stand-ins for Geode's setting classes, `Notification` and the settings events are hand-written by me and cite the
  real headers by line, but they can hide a mistake my own declaration repeats. The real `geode build` has not been done.
* **Mutation testing covers the pure core only**; nothing in `src/gd/` is covered by a test, because there is no game to run it in.

## 4. Deliberately left out

* **A setting for cosmetic events (camera, selection, cursor, clicks).** The format has channels for them, but nothing in the recorder writes them and the viewer draws none,
  so there is nothing for a switch to turn on. Building them is a recorder and viewer feature, not a setting.
* **An opener button in the editor** (the hotkey remains the only way) and **a button or key for pausing the recording by hand.**
* **Live for earlier sessions** of a level, and **keeping the position over a reload.**
* **Thinning old keyframes inside the hub** when it is nearly full (it would let a long session on a huge level go on instead of reopening).
* **Settings that apply mid-session to the recorder**, and settings for `thoroughOnSave`, the box-below and cell-below pixel sizes of the view, and the warning size of a recording file
  (they stay constants).
* **`enable-if` conditions in `mod.json`** (the dependent settings are always enabled; a value that does not matter is ignored).
* **Phases 8 and 9** (the brief's later phases) were not started.
* No networking; nothing is written to the level or the editor; recordings stay local.
