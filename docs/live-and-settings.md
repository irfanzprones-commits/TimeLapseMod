# Live view, loop and settings (Phase 7)

What it is: the viewer can now follow a recording while it is being written (the **LIVE** badge: catch up with the edits made so far,
then play a second behind the newest one), a finished recording can **loop**, and everything the earlier phases kept as constants
that a player would want to change is a **setting** with a default. Like the viewer of Phase 6 it has two halves:

| Half | Where | Knows about |
|---|---|---|
| **Pure logic** | `src/core/settings/` (settings table, loader, sanitizer, mappers), `src/core/ui/live_follow.*`, `reopen_policy.*`, `async_open.*` (live job), `session.*`, `chrome.*`, `layout.*`, `hotkeys.*`; `src/core/replay/clock.*` (speed override, ceiling), `src/core/rec/` (named detach) | the replay engine, the live hub, abstract `IViewerHost` and `ISettingsSource`. **No GD, cocos2d or Geode header.** Tested without the game |
| **The glue** | `src/gd/settings_host.*`, `recorder_host.*`, `viewer_controller.*`, `src/main.cpp` | Geode's setting objects and events, the recorder host, cocos2d. Compile-checked against the real Geode headers, **never run in GD** |

Nothing in this document has been seen in Geometry Dash. What was checked, and how, is in section 6 and in `docs/phase7-report.md`.

## 1. What the player gets

**The live view.** While the editor is being used and recorded, showing the viewer (Alt+T) opens the recording **together with a live
feed**: the picture goes on growing while you edit.

* *Opening.* A live viewer starts at the **start of the editor session being recorded** (earlier sessions of the same level stay in the
  time line, to scrub back to, but the catch-up skips them), plays it at the **catch-up speed** (32x by default) until it is about a second
  behind the newest edit, and from then on **follows**: it plays at the speed you chose but never nearer to the end than the **lag**
  (1 s by default). The lag shrinks away while nothing is being recorded, so the last edit is always shown within that second.
* *The badge.* In the place of the Fit and Reload buttons there is a **LIVE** button while the recording is being written: red and
  solid while following, amber while catching up ("Catching up with the recording: 0:12 behind"), plain with a red dot when you have
  left the live edge ("Go live (0:12 behind)").
* *Leaving and coming back.* Pause, scrubbing, a jump, a click on the time line, a speed below 1x, "go to the start": all let go of the
  live edge (the viewer is *detached*). The LIVE button, **Alt+L** (go live) and "go to the end" (**Alt+End**) take you back: catch up, then follow.
  Going live never plays slower than 1x.
* *When it ends.* If the recording stops (the editor closes, the recorder switches itself off, the writer fails) the viewer takes in the
  last of it and the badge goes: what is shown is now a finished recording.
* *When the feed cannot go on.* If another editor session begins, or the live memory bound is hit (below), what is shown will not grow any
  more: the viewer **opens the recording again by itself, once** per picture. If that keeps happening (3 times within 90 s, which is what
  a level too big for the memory bound does) the live view is **switched off for the editor session**, a toast says so, and Reload shows what
  has been recorded so far. Reloads come at least 1.5 s apart.
* *Off.* With "Follow the live edge" off the viewer opens *detached*, like a finished recording; the LIVE button (which says how far behind
  it is) still goes live.

**Loop.** With "Loop" on (or after **Alt+O**), a finished recording that has just played to its end starts again from the beginning. A
recording that is still being written never loops, and neither does one you paused or left at its end. Changing the setting wins over
what the key chose before; otherwise the key's choice stays. The loop is shown as a blue mark on the play button.

**Hotkeys.** Two new ones (16 in all; the table is `src/core/ui/hotkeys.cpp`, checked against `mod.json` by `tools/check_keybinds.py`):

| Action | Default | Works with the viewer closed |
|---|---|---|
| Go live | Alt+L | no |
| Loop on / off | Alt+O | no |

**Settings.** Every setting is in the mod's settings page in Geode, in these groups. "When" says when a change reaches the mod: *next editor* =
the next time a level is opened in the editor; *now* = while the viewer is open; *next open* = the next time the recording is opened
(Reload, or showing the viewer when it has no picture). A value outside its range is clamped, an unknown choice falls back to the default, and the
problem is logged once; the mod never fails because of a setting.

| Group | Setting (key) | Default | Range / choices | When |
|---|---|---|---|---|
| Recording | Record my edits (`record-enabled`) | on | | next editor |
| | Autosave every (seconds) (`autosave-seconds`) | 5 | 1 .. 300 | next editor |
| | Make autosaves durable (`durable-autosave`) | on | | next editor |
| | Mark idle after (minutes) (`idle-pause-minutes`) | 2 | 1 .. 60 | next editor |
| Storage | Delete old recordings automatically (`retention-enabled`) | on | | next editor |
| | Size limit for all recordings, GB (`retention-max-gb`) | 4 | 0 .. 1000 (0 = none) | next editor |
| | Delete recordings older than, days (`retention-max-age-days`) | 0 (never) | 0 .. 3650 | next editor |
| | Always keep at least (`retention-min-keep`) | 5 | 0 .. 1000 | next editor |
| Viewer | Viewer opens as (`viewer-mode`) | pip | pip, fullscreen, window | now (a changed value is what showing the viewer opens next) |
| | Separate window, experimental (`separate-window`) | off | | now (the window button) |
| | Camera (`camera-mode`) | follow-edits | follow-edits, follow-editor, fit-level, free | next open |
| | Highlight edits (`highlight-edits`), lasts ms (`highlight-ms`) | on, 700 | 100 .. 5000 | next open |
| Playback | Playback speed (`default-speed`) | 1x | 0.25 .. 64 | next open |
| | Fit to length, seconds (`fit-seconds`) | 30 | 5 .. 600 | now |
| | Jump size, seconds (`jump-seconds`) | 5 | 1 .. 60 | now |
| | Skip idle stretches (`idle-skip`), after s (`idle-skip-after-seconds`), play as s (`idle-skip-to-seconds`) | on, 3, 0.5 | 0.5 .. 60; 0.1 .. 5 | next open |
| | Adaptive speed (`adaptive-speed`), strength (`adaptive-strength`) | off, 0.5 | 0 .. 1 | next open |
| | Loop (`loop-playback`) | off | | now |
| Live view | Follow the live edge (`live-follow`) | on | | now |
| | Catch-up speed (`live-catch-up-speed`) | 32x | 2 .. 64 | now |
| | Stay behind the live edge, seconds (`live-lag-seconds`) | 1 | 0 .. 30 | now |
| | Memory for the live view, MB (`live-memory-mb`) | 256 | 16 .. 2048 | next open |
| Performance | Most objects drawn at once (`max-nodes`) | 12,000 | 1,000 .. 100,000 | next open |
| | Replay work per frame, ms (`frame-budget-ms`) | 4 | 1 .. 16 | next open |

Plus the 16 keybinds and two development switches of earlier phases (`p0-benchmark`, `p5-selftest`). `src/core/settings/settings.def`
is the single list (28 lines); `tools/check_settings.py` compares it with `mod.json` (key, type, default, range, choices), so the two
cannot drift apart unnoticed.

**"Record my edits" off.** Nothing is recorded and the recordings folder is not touched (the writer thread is not even started while no
session has been recorded yet). It takes effect when an editor is opened; a session that is already running goes on. The viewer says why
it has nothing to show ("Recording is turned off in the settings ...").

## 2. The pure core

| File | What it does |
|---|---|
| `settings/settings.def`, `settings.hpp/.cpp` | the table of 28 settings (bool, int, float, choice; default and range), the `Settings` struct generated from it, `sanitized()`, `load(ISettingsSource&)` (a missing or wrong-typed value is the default, with a problem noted), and the mappers that turn `Settings` into what each part wants: `storagePolicy`, `pipelineConfig`, `recorderConfig`, `engineConfig`, `viewConfig`, `viewerConfig`, `liveMemoryBytes` |
| `ui/live_follow.*` | `LiveFollower` (Off / CatchingUp / Following / Detached; what the clock should do each frame: a speed override and a ceiling), `liveStatusOf(hubStatus, openedLive)` |
| `ui/reopen_policy.*` | `ReopenPolicy`: an open may begin 1.5 s after the previous one began; 3 of the viewer's own reopenings within 90 s make the live view give up for good (`begin()` says so once) |
| `ui/async_open.*` | `liveJob` / `liveFileJob`: opens the reader after the hub is attached, joins the session being recorded to the hub (`openWithLive`), tells the caller whether the engine really took the hub in |
| `ui/session.*` | the viewer session's live and loop parts (start, catch-up, follow, detach, go live, end, stale; loop at the end of a finished recording) |
| `ui/chrome.*`, `layout.*`, `hotkeys.*` | the LIVE badge and button, the loop line, the two hotkeys |
| `replay/clock.*` | `PlaybackClock`: a speed override (the catch-up) and a ceiling (the follow point), both cleared when the recording stops being live |
| `rec/messages.hpp`, `pipeline.cpp`, `flush_barrier.hpp` | `DetachTap{only}`: a viewer that lets go late detaches only its own tap, never a newer viewer's |

## 3. Rules that matter (each one has tests)

* **Attach first, read afterwards.** The hub is attached to the writer before the file is read (the writer flushes the file, then tells the
  hub); a file read earlier is an error (`InvalidState`), not a wrong picture.
* **One live feed at a time.** A new attach replaces the old one (the old hub is told it ended); a detach that names a tap detaches
  that tap and no other.
* **The picture never lies about being live.** A recording opened without the hub's session is *stale* as soon as the hub knows one; a hub that
  ended or failed is not stale (what it held is all there will be); a hub that overflowed is.
* **The viewer cannot loop on reloads.** `ReopenPolicy` (above).
* **Settings never stop the mod.** Every value is sanitized; a reader that fails keeps the last good settings.
* **Following costs nothing extra when not live.** `LiveFollower::Off` asks the clock for nothing.

## 4. The glue (`src/gd/`)

* `settings_host.*`: reads the mod's settings through Geode's setting objects (typed; a setting of another type or a missing one is
  "not there", never a zero value that passes for a real one), counts changes with `listenForAllSettingChanges`, and re-reads only after a change.
* `recorder_host.*`: reads the settings at every editor open; makes the store, the writer thread and the recorder again when any setting differs
  from the ones they were made from; does nothing (and logs once) while recording is off; `recordingSource(hub)` attaches the hub to the
  writer; `detachLiveTap(tap)` lets go of it.
* `viewer_controller.*`: opens the recording with a `LiveHub` of the configured size (waits up to 5 s for the writer to take the hub, then opens the
  file as it is: not live, and the viewer reopens by itself); applies changed settings between frames; throttles reloads (`ReopenPolicy`);
  lets go of the feed when the layer fails or the controller goes (an identity-checked detach), and a reload's new feed replaces the old one at the writer.
* `src/main.cpp`: installs the change watch when the mod has loaded.

## 5. What is not here

No setting for cosmetic events (the format has channels for them, but nothing records or draws them), no button to open the viewer (the
hotkey only), no recorder pause button, no restoring of the playhead when the recording is opened again, no live view of *earlier* sessions
of a level (only the session being recorded is followed), and settings that govern recording take effect at the next editor open, not
mid-session. The full list and the doubts are in `docs/phase7-report.md`.

## 6. How it was checked without the game

* `tests/ui/`: **381 tests** in plain C++23, C++20, ASan + UBSan and TSan. New in Phase 7: settings 13 (`test_settings.cpp`), the live follower
  and the hub's status 15 (`test_live_follow.cpp`), the transport on a recording that is being written and the loop 49 (`test_live.cpp`), the
  live viewer as the game's side meets it, with a fuzz over the whole chain, 13 (`test_live_viewer.cpp`), the live job 8
  (`test_async_live.cpp`), the reopen policy 8 (`test_reopen_policy.cpp`), and additions to the chrome, layout and hotkey tests. The live tests
  run over a real writer and a real `LiveHub` fed the way the pipeline feeds them (`tests/ui/ui_live_rig.hpp`). `tests/replay/` gained the clock's
  override and ceiling tests and a named-detach test (144 replay tests).
* Mutation testing of the pure viewer core (a scratch harness, not shipped; it covers `src/core/ui/` only): **617 hand-made faults**
  (366 from Phase 6, 251 for Phase 7), **593 noticed** by the tests, 24 survive; each survivor was judged equivalent by reading (16 from Phase 6,
  8 new; the reasons are in `docs/phase7-report.md`).
* `bench_replay`, live section (the replay engine only, in memory, no drawing): taking in 200 new events of a growing recording costs
  0.05 ms (mean) on a level of about 8,300 objects, 0.15 ms on about 52,000 and 0.57 ms on about 199,000; with nothing new it costs nothing.
* `tools/check_glue.sh`: the new glue compiles against the real Geode headers (the settings classes, `Mod::getSetting`,
  `listenForAllSettingChanges` and `Notification` are hand-written stand-ins that cite the header lines they copy), the isolation rules hold
  (`src/core` includes no game header; the viewer glue names no game class), the 16 hotkeys and the 28 settings agree with `mod.json`.

What none of this can show: whether Geode's setting events arrive as read from the headers, whether the writer thread takes the hub in time on a
real machine, what a live picture costs per frame in a large level, what the live memory bound means in bytes for real levels (the hub's size is
an estimate), and anything about how the badge looks.
