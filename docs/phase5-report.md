# Phase 5 report: the replay layer

Scope (from the brief): an isolated layer, camera modes (follow edits / follow editor camera / fit whole level / free), culling, a
per-frame time budget, change highlights.
Done when: **replay is correct, the real editor is untouched, 50,000 objects stay playable.**

**Nothing in this report has run in Geometry Dash.** The picture logic is pure code (no GD headers) tested against the replay
engine's state with a fake port; the part that draws with cocos2d is compile-checked against the real Geode headers and declarations
generated from the real bindings, plus hand-written stand-ins for cocos2d. The Geode build itself has not been done. Design and
how-to: `docs/replay-layer.md`. Raw benchmark output: `docs/bench-view-output.txt`.

## 1. What was built

**The view** (`src/core/view/`, about 3,640 lines, no GD or cocos2d header)

| File | What it does |
|---|---|
| `port.hpp` | `IScenePort`: what the view asks of whoever draws (create / update / destroy an object node, set the aggregate squares, set the highlights, set camera + viewport, set the background); `ObjectVisual`, `CellQuad`, `HighlightQuad` |
| `index.*` | `ItemIndex`: the view's record of every object (96 bytes each) in a uniform grid, with per-cell aggregates; queries by rectangle; extent without outliers |
| `scene.*` | `SceneController`: ChangeSet -> nodes. Level of detail (Full / Box / Cell, with hysteresis), culling (nodes only near the view, released with a margin), the node cap (12,000) with the aggregate layer for the rest, the time budget, rebuild from the state after jumps, survival of a port that cannot make nodes |
| `budget.hpp` | `FrameBudget`: asks "may I do one more operation?" against an injected real-time clock; a minimum of operations per frame is always allowed |
| `camera.*` | `CameraController`: FollowEdits / FollowEditor (falls back to follow-edits when no camera was recorded) / FitLevel / Free; smoothing, zoom limits, zoom hysteresis |
| `highlights.*` | `HighlightTracker`: created / pasted / duplicated / modified / deleted objects light up for 0.7 s |
| `colors.*`, `geometry.hpp`, `metrics.hpp` | approximate object colour from the level's colour channels; rectangles and cells; `IObjectMetrics` (an object type's natural size) |
| `view.*` | `ReplayView`: one frame = `engine.tick` -> changes -> camera -> budgeted scene -> highlights -> port; seeks go through it so the picture jumps without highlights |
| `synthetic.*` | synthetic recordings (strip or dense block, any size, select-all moves) for tests, the benchmark and the in-game self-test |

**The layer** (`src/gd/`, compile-checked only)

| File | What it does |
|---|---|
| `replay_layer.hpp/.cpp` (about 560 lines) | `ReplayLayer : CCLayer`: implements the port with sprites from the game's own sprite frames, one batch node per (texture, z layer), a sprite pool, one content node for the camera, GL scissor clipping in `visit()`, one try/catch around `update` and `visit` |
| `selftest_p5.hpp/.cpp` | the in-game measurement behind the setting `p5-selftest` (off by default): builds two synthetic 50,000-object recordings off the main thread and runs 12 scenarios over the running editor scene; log lines `[LTL][P5]` and `p5_selftest.csv` |

**Tools, tests, wiring**
* `tests/view/`: **127 tests** (basics 23, camera 20, highlights 15, index 16, scene 38, synthetic 4, view 11).
* `tests/bench/bench_view.cpp`: the benchmark (output in `docs/bench-view-output.txt`).
* `tools/check_isolation.py` (new), `tools/check_glue.sh` (now four steps), `tools/gdstub/gen.py` and `tests/gdstub/include/cocos2d_stub.hpp`
  (the glue's new units and stand-ins; every stand-in signature cites the line of the real cocos2d header).
* Changes outside the new code: `src/gd/editor_lifecycle.cpp` (schedules the self-test when the setting is on), `mod.json` (the
  setting `p5-selftest`), `CMakeLists.txt` and `tests/CMakeLists.txt` (new suite, benchmark, test). No hook was added or changed.
* Docs: `docs/replay-layer.md`, this report.

## 2. The "done when" checks

| Check | Result |
|---|---|
| **Replay is correct.** Once the scene is idle, the port holds exactly the objects of the engine's state with exactly their fields (position, rotation, scale, flips, colour, z layer); objects far from the view have no node; the aggregate layer equals its formula. Tests: `the_scene_equals_the_state_after_any_mix_of_edits_camera_moves_zooms_and_rebuilds`, `after_any_seek_the_scene_shows_the_state_of_that_time`, `playing_through_a_recording_keeps_the_scene_equal_to_the_state_wherever_you_stop`, `the_chain_stays_right_under_random_playing_seeking_zooming_and_reconfiguring`, and 120 more, with a fake port that checks every call (no call on a destroyed node, no double create, node counts add up) | **pass** in all four builds: plain C++23, C++20 (the `expected` shim), ASan + UBSan, TSan. Each run: 127 tests, 0 failed |
| While the scene is not idle it shows only objects that existed in the old or the new state (`while_a_rebuild_is_under_way_...`); a seek, a rebuild and a port that cannot make nodes are survived | pass |
| Randomised checks of the above: random scripts of play / seek / zoom / pan / reconfigure compared with the state after every step (12,000 seeds); the node cap under hundreds of thousands of tiny random scenes (480,000); the scene fuzz at 400x its default size | clean when run earlier in the phase; the default sizes run in every test run; **the large runs are repeated on the final tree at the end of Phase 7** |
| Do the tests notice a wrong view? A mutation harness: 30 hand-made faults in the view core (a removed object that stays, a node count that leaks, a budget that never stops or ignores its minimum, a cap that is not checked, hysteresis removed, aggregate squares that never merge, a cursor that skips an object, ...) | **all 30 noticed** on the final view code (29 by failing tests, 1 by a hang: the harness kills a run after 45 s) |
| **The real editor is untouched.** `tools/check_isolation.py`: the replay glue names no game class but `ObjectToolbox` (checked against the 772 classes of the real `GeometryDash.bro`), installs no hook, does not use the recorder side, the layer never reaches into the scene graph, `src/core/view` includes no Geode / cocos2d header. Negative-tested with five deliberately broken copies | **pass (static only).** Whether a sibling layer with a scissor box leaves the editor's drawing and frame time alone can only be seen in the game |
| The glue compiles: `tools/check_glue.sh` (hooks vs bindings, hook table, `clang++ -fsyntax-only` of all 7 glue units against real Geode `Prelude`/`Enums`/`Traits` + Broma-generated declarations + the cocos2d stand-ins, isolation) | pass: 155 OK, 2 WARN, 0 FAIL, all units compile. The 2 WARNs: the addresses of the two `ObjectToolbox` functions the layer *calls* differ from the Phase 2 doc snapshot (signatures match; nothing is hooked there) |
| **50,000 objects stay playable** (`bench_view`, build machine, `-O2`, a counting port that does no drawing; frames of 16 ms): see the next rows | the logic stays inside the frame; **the drawing itself is not measured outside the game** |
| the first picture after opening a 50,000-object recording | complete after 5-6 frames (83-100 ms at 60 fps); worst frame 4.0-4.3 ms, **6.0 and 6.2 ms in the two whole-level (cells) cases** (over the 4 ms budget; cause not examined) |
| playing ordinary edits at 1x / 16x / 64x, PiP and window size, camera following | 0 of 3,000 frames over 16.7 ms in every run; frame p99 0.09-0.48 ms, max 2.0 ms |
| a free camera panning (zoom 1, 0.25, 0.12; up to 88 screens/s; at the node cap of 12,000) | 0 frames over 16.7 ms; scene mean 0.001-0.34 ms, max 2.0 ms |
| a paused replay | 0.000 ms per frame (nothing happens when nothing changes) |
| one event that moves all 50,000 objects, played at 1x | `engine.tick` 7.0-8.8 ms, then 2-3 frames of scene work; **worst frame 11.9-14.2 ms** (under 16.7, with no drawing cost in it) |
| a seek (the scrubber), 100 random positions per case | the seek call 10-13 ms mean (p95 19-27, max 59 ms), then 3.5-4.7 frames of scene work until the picture is complete (worst such frame p95 up to 12.9 ms); seek + those frames: mean 20-32 ms, p95 40-64, max 102 ms |
| memory (this process's heap, not the game's) | 96 bytes per object in the view (4.6 MB at 50,000); engine 11.5 MB; view 9.7 MB |
| In-game measurement | **not done** (`p5-selftest` exists for it; see the first item of part 3) |

**Defects the random tests found in my own code during the phase (all fixed, each has its own test):** the "want" pass skipped an
object when another one left its cell while the pass was in it (the scene reported itself idle with an object in view and no node);
an object waiting for a node at the cap was forgotten when another object got a node in the same frame (found at 400x scale);
a big object's node was not given back after small camera steps, only after a whole cell of movement (found at 400x scale).
At the end of the phase, two hardening edits in the layer found by reading it again, **not covered by any test** because they sit in
the game's side: a recording with an odd z layer could have made one batch node per value (the z layer is now clamped to
-64..64, GD's own run -3..11), and a sprite frame without a texture would have reached `CCSpriteBatchNode::createWithTexture`
(such a frame now counts as "not found"). `tools/check_glue.sh` was re-run after them.

## 3. Open problems and assumptions

**How to look (the thing I most need):** build the mod, turn on **"P5: run replay-layer self-test"**, open any level in the
editor, wait about a minute, and read the `[LTL][P5]` lines in the Geode log (or `p5_selftest.csv` in the mod's save folder).
The first line is the editor alone; the others are the layer over it. What matters: `dt` p95 close to the baseline's, `logic`
and `visit` of a few ms, and whether the picture stays inside its rectangle.

**Known (found by tests, the benchmark or reading the code)**
* **A seek costs more than a frame at 50,000 objects** (10-13 ms mean, 59 ms worst, then about 4 frames of scene work). Dragging a
  scrubber that seeks on every mouse move will drop frames; Phase 6 has to make one seek per frame at most and throttle while dragging.
* **`engine.tick` is not budgeted**: one event that touches every object is one tick of 7-9 ms in this benchmark. Phase 4 measured
  28-49 ms for "select all, move" at 50,000-200,000 objects on the same machine; I have not explained the difference and will
  re-run `bench_replay` in the final verification rather than guess.
* **The first frames of a whole-level picture overrun the 4 ms budget** (6.0 and 6.2 ms); cause not looked into.
* **The default limits are guesses until the game has measured them**: 12,000 nodes, a 4 ms scene budget, 7 points for the
  Box level, 2.5 points for the Cell level. The thresholds are in viewport *points* (the window is about 569 x 320 points whatever
  the resolution), so 7 points is 24 pixels at 1080p and 7 pixels is not what they mean; a physical-pixel threshold is a possible
  setting for Phase 7.
* **Which objects get a node when more than the cap are in view** is "nearest to the camera first"; the others exist only in the
  aggregate layer. That is a rule, not a quality ranking; how it looks while the camera moves is unseen.
* **Hidden sprites keep their quads.** Sprites are pooled, never removed from a batch node, so a layer that once needed 12,000
  sprites keeps 12,000 quads until it is closed (they are not drawn, but they are in the vertex buffer).
* **What is not reproduced** (by design, Option A simplified): per-object z order inside a z layer, detail sprites, glow,
  particles, animations, blending, HSV and opacity of colour channels, trigger effects. Colours are approximate. Objects are
  their base frame only.
* **Highlights are sampled**: a long change list is looked at evenly, a mass transform is not highlighted at all, a seek does not
  highlight. FollowEditor needs a recorded camera (a cosmetic channel, off by default); without one it follows edits and says so
  (`cameraFallback`). It assumes the editor's visible area is 569 x 320 at zoom 1 (a recording does not keep the window size).
* **The synthetic workload edits at random places**, so "follow edits" zooms all the way out (to cells) in the 16x/64x scenarios,
  in the benchmark and in the self-test. Real editing is local. The benchmark therefore says little about following local edits at
  sprite level while playing at speed.
* `src/gd/replay_proto.cpp` (Phase 0) is still not compile-checked and not used by anything.

**Suspected / not verified (needs the game)**
* **Clipping.** The layer clips with `glEnable(GL_SCISSOR_TEST)` + `CCEGLView::setScissorInPoints` from the layer's rectangle in
  screen points (`convertToWorldSpace`). If the picture is not clipped to its rectangle, or is misplaced, this is the first
  suspect. It also assumes no rotation in any parent; a scaled parent is handled by the conversion.
* **The cost of 12,000 batched sprites** in GD's cocos2d on a real machine, and the cost of moving many per frame: unmeasured
  here; that is what the self-test's `visit` column (with `glFinish()`, GPU included) is for.
* **Draw order.** The batch's z is the recorded z layer. An object recorded with z layer 0 ("default") may sit in another layer in
  the editor depending on its type; I did not reproduce that mapping, so overlaps may differ from the editor's.
* **Sprite frames**: that `ObjectToolbox::intKeyToFrame` + `CCSpriteFrameCache::spriteFrameByName` find a frame for the object ids
  that matter, and that retained frames stay valid if the player changes graphics settings (texture quality) with a replay open.
  The layer retains the frames it uses; what the game does to its cache on a graphics reload I did not check. Closing and reopening
  the viewer is the safe route.
* An exception inside `CCLayer::visit()` would leave the GL matrix stack of the game unbalanced; the layer catches it and hides
  itself, but I do not expect cocos2d to throw and did not verify what happens.
* The 2.2091 offsets of the two `ObjectToolbox` calls are whatever Geode's bindings resolve; nothing in the mod depends on them.

## 4. Deliberately left out

* **Option B** (a second, hidden editor layer): never implemented; it would re-run editor init paths and can touch global editor
  state, which breaks "never touch the real editor".
* **Anything beyond the base frame** (see the list in part 3) and per-object z order, and a physical-pixel level-of-detail rule.
* **No viewer UI**: no panel, window, controls, scrubber, REC indicator, bookmark button or hotkeys. The self-test is the only code
  that opens a replay layer. That is Phase 6.
* **Seek coalescing and opening a recording on a worker thread** (the layer is given an engine that is already open): Phase 6.
* **Live behaviour and the settings of the view** (LIVE badge, catch-up, follow-live, loop; the limits above as settings): Phase 7.
  They exist as `ViewConfig` fields with defaults, with no settings page.
* A budget for `engine.tick`; fading highlights for mass transforms; replay of cosmetic events.
* No networking; nothing is written to the level or the editor.
