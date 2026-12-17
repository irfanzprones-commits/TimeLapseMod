# Phase 4 report: replay engine without UI

Scope (from the brief): clock, speed, idle compression, adaptive speed, seeking, live subscription, unit tests.
Done when: **random seeks match a full replay.**

Nothing in this report has run in Geometry Dash. Every result below is from the pure logic (no GD headers), tested against an
independent oracle with in-memory recordings, plus a benchmark and a few runs on the real file system of the build machine
(Linux). The Geode build itself has not been done either. Design details are in `docs/replay-engine.md`.

## 1. What was built

**The replay engine** (`src/core/replay/`, about 1,800 lines, no GD headers)

| File | What it does |
|---|---|
| `source.*` | `ISessionData`: one session, random access to events and keyframes by the session's own event index. `FileSession` (a session of a `.gdtl`, decoded chunk by chunk, cached), `JoinedSession` (flushed head + live tail), `rangeEnd()` |
| `timeline.*` | `TimelineBuilder` / `Timeline`: sessions laid end to end (recording time), bookmarks, **gaps** (>= 0.5 s without activity, never across a session), **density** (activity per half second); incremental, so a growing recording is fed event by event |
| `warp.*` | `TimeWarp`: recording time <-> played time. **Idle compression** (gap > 3 s plays in 0.5 s, playback only) and optional **adaptive speed** (0.25x..4x of the recording's own pace, off by default); monotone, exact inverse |
| `clock.*` | `PlaybackClock`: speeds 0.25x..64x (ladder 0.25 0.5 1 2 4 8 16 32 64), **fit-to-duration**, 100 ms cap per frame, end behaviour Stop / Hold |
| `changes.*` | `ChangeSet`: the net change since the last look (created / pasted / duplicated, transformed, properties changed, removed with last record, settings / camera / selection flags, or `rebuild`); `diffStates` for seeks |
| `engine.*` | `ReplayEngine`: one scan, `tick`, `seekRecording / seekWarped / seekFraction`, `refresh` for growing recordings, `state()`, `takeChanges()`, `position()`, `stats()`; cancellable scan with progress (`ScanControl`) |
| `live.*` | **Live subscription**: `LiveHub` (the recorder's tap, bounded memory), `LiveSession`, `openWithLive()` which joins the file's flushed part to the hub's data; `LiveOpening::attachAgain` |

**Changes to earlier layers**
* `src/core/rec/pipeline.cpp`: a tap that is replaced or detached is told (`onEnd(false)`); when the flush that comes with an
  attach fails, the tap gets an empty `onAttach` and then the failure. (The tap interface `rec/live_tap.hpp` was introduced in
  Phase 2; the file layout did not change: still version 1.0.)
* `src/core/gdtl/reader.*`: `Reader::readKeyframeReason()` (one chunk read, no snapshot decode).
  `src/core/gdtl/state.cpp`: `State::fromSnapshot` inserts the sorted object list with a hint (same result for any order or
  repeated rids; tested).
* `tests/format/test_main.cpp`: the test filter accepts `a|b` alternatives. `tests/store/memdir.hpp`: `failWritesTo(name)`.

**Tests, benchmark, docs**
* `tests/replay/`: **130 tests**: `test_engine` (19), `test_timeline` (16), `test_warp` (16), `test_clock` (16), `test_changes` (23),
  `test_source` (9), `test_live` (22), `test_live_pipeline` (9); scaffolding `scaffold.hpp` (oracle, recorded scripts, mirror of the
  change feed) and `live_rig.hpp` (a viewer model: attach, open, join, attach again). One more test in `tests/format/test_file.cpp`.
  Wired into `tests/build_tests.sh` and `tests/CMakeLists.txt` (`ltl_replay_tests`, `ltl_bench_replay`).
* `tests/bench/bench_replay.cpp`, `docs/replay-engine.md`, this report.

## 2. The "done when" checks

| Check | Result |
|---|---|
| **Random seeks match a full replay** (`random_seeks_match_a_full_replay`): 60 recordings (1-4 sessions; short and long; dense, rare or no keyframes; cosmetic events; small and big event chunks; closed files and files left as a crash leaves them; levels edited outside the recorder between sessions) x 40 targets (session edges, event times, keyframe times, random times); each compared with a plain replay of the original script from its start by an independent reference model | **passes**, more than 2,000 seeks, all equal (state, camera, selection, settings) |
| Every moment of small recordings (`every_moment_of_small_recordings_replays_exactly`): every event time and +-1 ms, shuffled, with keyframes used and not used | passes |
| Seeking forward and backward in sweeps; playing frame by frame; a mirror that only applies `ChangeSet`s equals the state after every frame and every seek | pass |
| A seek costs no more than the keyframe spacing (`a_seek_costs_no_more_than_the_keyframe_spacing`) | passes: events applied per seek bounded by the spacing; a whole play-through applies each event once and loads one keyframe per session |
| Clock: speeds clamped to 0.25x..64x, ladder, fit-to-duration (re-fits when the timeline grows, saturation reported), frame cap, end Stop / Hold, never moves backwards or past the end under random frames | pass (16 tests) |
| Idle compression (gap > 3 s plays in 0.5 s; thresholds are settings; can be switched off), map monotone, inverse exact inside compressed gaps, a zero-length gap is jumped over | pass (16 tests) |
| Adaptive speed (off by default; needs >= 30 activity events; bounds and strength are settings; works with idle compression; a growing timeline keeps agreeing where it overlaps) | pass |
| Live subscription at four levels: the hub alone; a real `Writer` + hub in the pipeline's order against the oracle for all or sampled attach points x file-read delays; the real `Pipeline` (attach at idle and mid-session, second session, throwing tap, detach / replace, write failure, full disk at attach, overflow); a real `WriterThread` writing a real file while another thread reads it | **pass** (31 tests; the thread test is meaningful under TSan, which is clean) |
| Whole suite: plain C++23 `-O1`: format 81, recorder 104, storage 96, replay 130 tests, 0 failed (replay: 42.5 million checks, 33 s). Earlier in the phase the same suites also passed under the C++20 `expected` shim, ASan + UBSan and TSan (replay 128 tests then); **the matrix is re-run on the final tree at the end of Phase 7** and its result is in the final report | pass (see sentence) |
| Mutation checks on the new code (about 40 hand-made faults: hand-over off-by-ones, missing flush on attach, wrap-around, keyframe filters, byte accounting, ...) | all killed except four that I judged equivalent after reading the code (e.g. the join is correct whether or not the head file session is cut at the hand-over point) |

**Defects the tests found in my own code during the phase (all fixed, each has a test):**
* a viewer that opens right after a hub that saw a second session begin got a stale file-only view -> `LiveOpening::attachAgain`;
* `first + count` wrapped around when `count` meant "everything" (three implementations) -> `rangeEnd()`;
* the hub over-counted its memory for the item it rejected;
* an attach whose flush failed left the hub unattached and silent;
* the pipeline's missing flush on attach was masked by the test rig's own flush (found by a mutant, rig fixed);
* a last session without a keyframe stalled the engine while it waited for the start keyframe;
* `setSpeed(NaN)` was not clamped.

**Measured** (`tests/bench/bench_replay.cpp`, build machine, `-O2`, file in memory): a 50,000-object level with 40,000 edits opens
in 133 ms; random seek mean 34 ms (p95 57, max 89); a frame while playing costs 0.1 ms at p99 (28 ms worst: one event that moves
every object, or crossing a session boundary); following a live session costs 0.07-0.2 ms per refresh. Table in
`docs/replay-engine.md`. Two optimizations came from these numbers: reading only the keyframe *reason* when opening a session, and
hint insertion in `State::fromSnapshot`.

## 3. Open problems and assumptions

**Known (found by tests or the benchmark)**
* **Seek cost grows with the level, not with the recording**: a restore of a 52,607-object keyframe is about 18 ms plus about
  15 ms for the ~1000 events after it; at 200,000 objects a seek is 50-145 ms. Scrubbing backwards costs a restore per step
  (9.9 ms mean / 28 ms p95 per 0.1% step at 50,000 objects). Phase 6 must coalesce to one seek per frame.
* **One event can cost a frame**: "select all, move" at 50,000-200,000 objects takes 28-49 ms in `tick` (250 ns per object to apply
  and note). An event is atomic for the engine; the renderer (Phase 5) has to budget its own side of such a frame.
* **The hub keeps every keyframe since the attach in memory** (about 87 bytes per object on the heap, 4.1 MB per keyframe at
  50,000 objects; the bound is applied to an estimate that is about twice that). When the bound is hit the viewer must re-attach
  (`attachAgain`); this is tested, and cheap, but a long live session on a huge level will do it repeatedly.
* A keyframe that cannot be decoded makes the seek that needs it fail with an error; there is **no fallback to an earlier
  keyframe**. A damaged *start* keyframe makes `create` fail. (The chunk checksums make this a disk-corruption case.)
* The engine does not expose cosmetic events (cursor, clicks, layer changes): they are recorded (off by default) but only
  the level, the camera and the selection are replayed.
* The reason of a keyframe is known only for the first keyframe of a file session (that is all the engine needs).
* A hub session must not be shared by two engines (the hub remembers what its reader has seen).
* A failed hub leaves the session not `complete()`; nothing more arrives.
* The warp of a live timeline is rebuilt at most every 250 ms (forced when asked): a live scrubber moves in 250 ms steps at most.

**Suspected / not verified (needs the game or Windows)**
* The live viewer needs a **second read handle on the file the writer holds open**. The file layer uses `std::fstream`; I believe
  MSVC's `fstream` opens with `_SH_DENYNO` (sharing allowed), and `FlushFileBuffers` is called through a separate fully-shared
  handle (`io_sync.cpp`), but I have not run any of this on Windows.
* Opening a file that is still being written is a whole-file recovery scan (no footer yet): it must be on a worker thread in the
  viewer. How long it takes for a real multi-hour recording is measured only on Linux with generated data.
* The costs above are for generated levels in memory on one build machine; real levels (many properties, triggers) and a real disk
  will differ. Run `ltl_bench_replay` on the target PC.
* Whether 2000 events / 5 minutes is the right keyframe spacing for 50,000-object levels is a recorder setting I did not tune
  (it trades file size against seek time).

## 4. Deliberately left out

* **No rendering and no GD types**: the isolated replay layer, camera modes, culling and the per-frame budget are Phase 5.
* **No UI, no hotkeys, no scrubber drawing**: Phase 6 (it will read `Timeline`, `TimeWarp` and `ChangeSet`).
* **No live-mode behaviour** beyond the data path: the LIVE badge, catch-up at 32x, follow-live, loop and the settings are Phase 7.
  The engine has what they need (`refresh`, `EndBehavior::Hold`, fit-to-duration, `attachAgain`).
* Not done: thinning old keyframes in the hub (would keep memory flat without re-attaching), compact (compressed) hub keyframes,
  a fallback to earlier keyframes, undo-based backward stepping, seek coalescing inside the engine, replay of cosmetic events.
* No networking and no use of online level ids (recordings stay local; nothing in this phase touches the editor or writes level data).
