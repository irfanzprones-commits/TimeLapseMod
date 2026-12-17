# The replay engine (Phase 4)

`src/core/replay/` turns "a recording" into "the level as it was at time t", with a clock, speeds, seeking and a live
subscription, and **without any UI and without any GD header**. Phase 5 draws what it produces; Phase 6 puts buttons on it.

```
sessions (ISessionData: a file, a live recording, or both)
   -> Timeline  (one scan: where sessions, bookmarks, quiet stretches and busy stretches are)
   -> TimeWarp  (idle compression, adaptive speed: recording time <-> played time)
   -> PlaybackClock (speed, fit-to-duration, pause, end behaviour)
   -> state + ChangeSet (what the renderer has to draw, and only what changed)
```

Nothing here has run inside Geometry Dash. Everything described is covered by unit tests of the pure logic (see "How it is
tested") and a benchmark on the build machine.

## 1. What "the state at time t" means

The position in a recording is **recording time** `rt`: the sessions of the file laid end to end (session 1 occupies
`[0, d1]`, session 2 `[d1, d1+d2]`, ...). The state at `rt` is defined as

> apply, in file order, every event and every session-start keyframe whose time is <= `rt` (at a session boundary the later
> session wins).

Playing forward, seeking forward and seeking backward all give exactly this state. The tests check it against an independent
oracle (`tests/replay/scaffold.hpp`, `Oracle`: a plain replay of the original script from its beginning, using the format
tests' reference model `ref::State`, which shares no code with `gdtl::State` or the engine).

A session starts with a keyframe holding the level as it was then (the recorder writes it right after `SessionStart`). The
level can have changed between two sessions outside the recorder (another mod, a different editor session), so the
session-start keyframe is applied as a **reset** when playing across a boundary, and the `ChangeSet` says `rebuild`.

## 2. The layers

| Header | Role |
|---|---|
| `source.hpp` | `ISessionData`: one session, random access to its events and keyframes by the session's own event index. `FileSession` (a session of a `.gdtl`, decoded chunk by chunk on demand, six chunks cached), `JoinedSession` (flushed head + live tail) |
| `live.hpp` | `LiveHub` (the recorder's tap, bounded memory), `LiveSession` (the hub as an `ISessionData`), `openWithLive()` |
| `timeline.hpp` | `TimelineBuilder` (incremental, one pass), `Timeline`: sessions, bookmarks, **gaps** (>= 0.5 s without activity, never across a session), **density** (activity events per half second) |
| `warp.hpp` | `TimeWarp`: piecewise-linear, monotone map recording time <-> played time. **Idle compression** (a gap longer than 3 s plays in 0.5 s) and optional **adaptive speed** (busy stretches slower, quiet ones faster, within 0.25x..4x of the recording's own pace, off by default). The recording is never changed: this exists only while playing |
| `clock.hpp` | `PlaybackClock`: speed ladder 0.25 0.5 1 2 4 8 16 32 64 (any value in 0.25..64 for the setting), **fit-to-duration** (the speed that plays everything in N seconds, re-fitted when the timeline grows), a frame never advances more than 100 ms of real time, `EndBehavior::Stop` (finished recording) or `Hold` (live) |
| `changes.hpp` | `ChangeSet`: the **net** effect since the last look: created (with origin pasted / duplicated), transformed, properties changed, removed (with the last known record), settings / camera / selection flags, or `rebuild` |
| `engine.hpp` | `ReplayEngine`: scan, `tick(dt)`, `seekRecording / seekWarped / seekFraction`, `refresh()` for a growing recording, `state()`, `takeChanges()`, `position()`, `stats()` |

### Activity, gaps and density

An event is *activity* when it changes the level or is the user's own act (placing, moving, deleting, saving, camera
and selection moves excluded). Markers, bookmarks and unknown events are not activity, so a bookmark does not break a quiet
stretch. Gaps and density are computed in the single opening scan and are what the scrubber draws (Phase 6). The quiet tail
of a session that is still being recorded counts as a *provisional* gap (it shrinks when the next edit arrives).

### Seeking

`seek` restores the nearest keyframe at or before the target and applies the events after it. The cost is therefore bounded
by the **keyframe spacing** (the recorder writes one every 2000 events or 5 minutes) and not by the length of the
recording; the test `a_seek_costs_no_more_than_the_keyframe_spacing` asserts the bound on events applied. A forward seek
that skips fewer than `restoreThresholdEvents` (2048) events just plays forward. `tick()` never restores: a frame that
would have to cannot happen, because a tick only moves forward by a clamped amount of time.

A seek produces a `ChangeSet` by **diffing** the old state with the new one (`diffStates`); when the difference is larger
than half the level (and at least 1024 objects) it sets `rebuild` and the renderer rebuilds from `state()`.

## 3. Live recordings

The recorder's writer thread already holds everything the viewer needs; the viewer must not read a half-written file while
the writer is appending to it. So the pipeline has a **tap** (`rec::ILiveTap`, `src/core/rec/live_tap.hpp`): the writer
thread tells it each event and keyframe after writing them. The `LiveHub` keeps the live session in memory and
the viewer reads it through a `LiveSession`, exactly like a session of a file. Playing, seeking and the change feed
have no special case for "live".

**Hand-over (attach).** When a viewer attaches, the pipeline flushes the file (`Durability::Os`), then tells the hub where
things stand: whether a session is open, its number, how many events it has, the time, and the level as it is now. From then
on everything the hub does not hold is in the file, and the hub holds everything from that point. `openWithLive(reader, hub)`
joins the two: the session being recorded is the file's part cut at the point where the hub starts, followed by the hub's
data (`JoinedSession`), or just the hub's data when the session began after the attach.

**The contract for the viewer (Phases 6 and 7 implement it in `src/core/ui`; the live part is `live_follow.*` and `async_open.*`, `docs/live-and-settings.md`):**

1. Attach a hub **first**, open the file reader **afterwards** (a file read before the attach lacks events the hub does not
   have either; `openWithLive` returns `InvalidState` then: open the reader again).
2. `openWithLive` returns `LiveOpening{sessions, live, attachAgain, status}`. If `attachAgain` is set (the hub saw another
   session begin, or it reached its memory bound) the opened view is stale: attach a new hub and open again. This is cheap
   (the attach flushes the file and hands over the level as it is).
3. A hub that is idle (no session at attach time) and later learns of a session: open again with a fresh reader.
4. A hub that **failed** (the recording stopped because of an error) or **ended** (the session closed normally) is not
   re-attached: what the viewer has is all there will be. A session whose recording failed is not `complete()`.
5. Call `engine.refresh()` now and then (once per frame is fine: when nothing is new it costs well under a microsecond);
   it takes in what arrived and rebuilds the timeline, and the warp at most every 250 ms unless forced.
6. Two engines must not share one hub session (it remembers what its reader has seen).
7. The hub's memory is bounded (default 256 MB by its own estimate, which is about twice what the data really uses). When
   it would exceed that it stops taking events and reports `overflowed`: rule 2 applies. The part before the re-attach then
   comes from the (flushed) file, so nothing is lost; the cost is a re-open.

**What the pipeline guarantees** (tests: `test_live_pipeline.cpp`, `rec/test_pipeline.cpp`): a tap that throws is dropped and
the recording is byte-identical to one without a tap; a tap that is replaced or detached is told (`onEnd(false)`); a recording
that fails tells the tap (`onEnd(true)`); an attach when the disk is already full tells the tap and the viewer gets
the failure; the editor thread never touches the hub.

## 4. Threads

* The engine is single-threaded: use it from the game's main thread.
* The opening scan (`create`) reads every event of the file; **run it on a worker thread** and hand the engine over when it
  returns. `ScanControl` lets the UI show progress (`eventsDone / eventsTotal`) and cancel.
* Opening a recording that is still being written is a whole-file recovery scan (there is no footer yet): also a worker-thread
  job.
* The `LiveHub` is the only object that is touched by two threads (the writer thread through the tap methods, the viewer
  thread through `LiveSession`); one mutex, held for the duration of a copy. `test_live_pipeline.cpp` runs a real `WriterThread`
  against a viewer thread on a real file, and the whole suite runs under ThreadSanitizer.

## 5. Settings and defaults (the ones this layer owns)

| Setting | Default | Range / note |
|---|---|---|
| idle compression | on | gaps over `idleThresholdMs` (3000 ms) play in `idleCompressedMs` (500 ms); thresholds below 500 ms are raised to it (shorter gaps are not recorded) |
| adaptive speed | off | `adaptiveMin` 0.25, `adaptiveMax` 4, `adaptiveStrength` 0.5, needs at least 30 activity events |
| speed | 1x | 0.25 .. 64x |
| fit-to-duration | off | target in ms; the speed is clamped to the range and `fitSaturated()` says so |
| max real time per frame | 100 ms | a hitch must not make the replay jump |
| end behaviour | Stop | Hold for a live recording |
| read batch | 512 events | events decoded ahead while playing |
| restore threshold | 2048 events | a forward seek that skips fewer plays forward |
| warp rebuild interval (live) | 250 ms | |
| hub memory bound | 256 MB (estimate) | the setting "Memory for the live view" (`live-memory-mb`, 16 .. 2048 MB). The estimate counts the attach snapshot and every keyframe copy, so a very large level with a small bound can overflow soon after attaching; the viewer then opens the recording again (`docs/live-and-settings.md`) |

Out-of-range values are sanitized (`sanitized(WarpConfig)`, `PlaybackClock` clamps); NaN speeds are clamped too.

## 6. Measured costs

`tests/bench/bench_replay.cpp`, one thread, `-O2`, the file in memory (no file system, no game). Recordings are generated
(a level that starts with N objects, then moves, placements, pastes, deletions, recolours, now and then "select all and
move" and a 200-2000 object paste), keyframes every 2000 events like the recorder. **These are numbers of the build machine,
not of a player's PC: run the benchmark there.**

| Level | open (scan) | random seek mean / p95 / max | scrubber step (0.1%) mean / p95 | tick p99 | worst tick |
|---|---|---|---|---|---|
| 1,000 objects, 20k edits | 20 ms (990k events/s) | 3.9 / 7.9 / 14 ms | 1.2 / 3.7 ms | 0.01 ms | 1.4 ms |
| 50,000 objects, 40k edits, 2 sessions (18.9 MB) | 133 ms (300k events/s) | 34 / 57 / 89 ms | 9.9 / 28 ms | 0.1 ms | 28 ms |
| 200,000 objects, 6k edits | 78 ms | 50 / 106 / 145 ms | 29 / 71 ms | 0.06 ms | 49 ms |

* A restore of a 52,607-object keyframe is made of: read + checksum + unpack 3.0 ms, decode 4.6 ms, `State::fromSnapshot`
  2.4 ms, `diffStates` 5.8 ms, freeing the old state 1.7 ms (about 18 ms); the rest of a seek is decoding and applying the
  ~1000 events after the keyframe. At 200,000 objects a restore is about 55 ms.
* The slowest ticks are a "select all and move" event (one event touching every object: 28-49 ms at 50k-200k objects: 250 ns
  per object to apply and note) and playing across a session boundary (the session-start keyframe is a reset: 7-25 ms).
  An event is atomic for the engine; Phase 5's per-frame budget has to deal with the renderer side of such a frame.
* Scrubbing backwards costs a restore per step (the state cannot be un-applied); Phase 6 should coalesce to one seek per
  frame and may show the nearest keyframe while dragging. (Phase 6 coalesces: `SeekGovernor`, `docs/viewer.md` section 3; it
  does not show the nearest keyframe.)
* Live: the hub takes an event in 0.5-0.7 microseconds on the writer thread; following a live session costs
  0.07-0.2 ms per `refresh(force)` after 200 new events (rare huge events: up to 12 ms), and nothing when nothing is new.
* A keyframe held by the hub costs about 87 bytes per object on the heap (4.1 MB for 50,000 objects); the hub's estimate
  (160 bytes per object) is conservative. With the default bound that is roughly 30 keyframes of a 50,000-object level
  (two keyframes per hour of slow editing; one per 2000 events of fast editing).
* Two optimizations came out of the measurements: opening a session reads only the *reason* of its first keyframe
  (`Reader::readKeyframeReason`) instead of decoding the whole snapshot (4.6 ms per session at 50k objects, 11 ms at 200k),
  and `State::fromSnapshot` inserts the (sorted) objects with a hint (2.4 ms instead of 3.4 ms; 8.2 instead of 12.4 ms).

## 7. How it is tested

`tests/replay/` (130 tests, about 42 million checks in 33 s plain; the same suite runs under C++20, ASan + UBSan and TSan):

* **Against an oracle.** `Oracle` replays the original script from the beginning with the reference model; the engine's state,
  camera, selection and settings are compared at chosen times. `random_seeks_match_a_full_replay` (the phase's "done when"):
  60 recordings (1-4 sessions; short and long; dense and rare keyframes; none at all; cosmetic events; small and big event
  chunks; files closed and files left as a crash leaves them; levels edited outside the recorder between sessions) x 40
  seek targets (edges of sessions, event times, keyframe times, random times) = more than 2000 seeks, each against the full
  replay. `every_moment_of_small_recordings_replays_exactly` seeks to *every* event time +-1 ms in shuffled order, with
  and without keyframes being used. `seeking_forward_then_backward_in_sweeps_matches`,
  `playing_through_matches_the_oracle_at_every_frame`, `a_mirror_of_the_change_feed_follows_seeks_and_play` (a mirror
  built only from `ChangeSet`s equals the state after every frame and every seek).
* **Failure paths.** Missing start keyframe, no keyframes at all, a crash-cut file, an empty recording, a zero-length session,
  a failing read (play resumes when the disk does), a damaged start keyframe (found when needed, not at open).
* **Time mapping.** The warp map is monotone and its inverse exact; gaps never cross sessions; a growing timeline gets a
  warp that agrees where they overlap; one-by-one feeding gives the same timeline as one scan.
* **Live, at four levels.** The hub alone; a real `Writer` + hub driven in the pipeline's order with the oracle, for all or
  sampled attach points x file-read delays (`a_viewer_that_joins_at_any_point_sees_what_a_full_replay_shows`); the real
  `Pipeline` through the storage rig (attach at idle / mid-session, a second session, a throwing tap, detach / replace,
  a failing write, overflow); and a real `WriterThread` writing a real file while a second thread reads it.
* **Mutation checks.** About 40 hand-made faults in the new code (off-by-ones in the hand-over, a missing flush on attach,
  keyframe filters, wrap-around in range reads, ...) were run against the live and replay tests; all were killed except
  those listed as equivalent in the Phase 4 report.

Not tested, because it needs the game: how it behaves with real levels and real editor sessions.
