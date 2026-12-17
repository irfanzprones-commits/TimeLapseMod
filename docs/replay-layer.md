# The replay layer (Phase 5)

What it is: the part that turns "the replay engine's state, plus what changed" into a picture, in a layer of its own, without
touching the editor. It has two halves:

| Half | Where | Knows about |
|---|---|---|
| **The view** (pure logic) | `src/core/view/` | the replay engine; an abstract `IScenePort`. **No GD or cocos2d header.** Tested without the game |
| **The layer** (glue) | `src/gd/replay_layer.*` | cocos2d sprites and the game's sprite frames; implements the port. Compile-checked, **never run in GD** |

Nothing in this document has been seen in Geometry Dash. What was measured, and where, is in section 9 and in
`docs/phase5-report.md`.

## 1. One frame

```
ReplayLayer::update(dt)                              (cocos2d schedules it, main thread)
  ReplayView::frame({dt, now, viewport})
    engine.tick(dt)                                  the clock moves, events are applied to the replay STATE (not budgeted)
    engine.takeChanges()  -> ChangeSet               what changed since the last frame (created, moved, ..., removed, rebuild)
    scene.ingest / highlights.note / camera.noteActivity
    camera.update                                    where to look
    scene.update(state, camera, viewport)            index + sprites + aggregate layer, within frameBudgetMs (4 ms)
    port.setHighlights, port.setView                 (and setBackground once)
ReplayLayer::visit()                                  (cocos2d draws)
  scissor to the layer's rectangle -> CCLayer::visit() -> restore the scissor state
```

The view reads the engine's state and never writes it. It calls nothing but the port it was given.

## 2. Why the editor is not touched

* The layer is a **sibling**: whoever opens it adds it to the running scene (`CCDirector::getRunningScene()->addChild`), never to
  the editor's object layer or to any node of the editor. The layer itself never calls `getParent`, `getChildren` or
  `getRunningScene`.
* The layer **owns its own sprites**, made from the game's sprite frames (`CCSpriteFrame` objects, retained by the layer's
  `FrameBook`). It holds no pointer to a game object, a level, or an editor class.
* **No hook** is installed by this code, and the layer's code names exactly one game class, `ObjectToolbox`, which it asks "which
  sprite frame does object type N have?" (`intKeyToFrame`).
* The replay state it draws is the engine's own copy (`gdtl::State`), built from the recording, not from the level.
* A failure inside the layer (an exception in `update` or `visit`) hides the layer, stops its updates and logs one error line.
  The editor and the recorder go on.

`tools/check_isolation.py` checks the static half of this mechanically (comments and string literals are ignored):
1. the four replay-glue files (`replay_layer.*`, `selftest_p5.*`) contain no identifier that is a class of the game, as declared in
   the real bindings (`GeometryDash.bro`, 772 names), except `ObjectToolbox`;
2. no `$modify`, no include of `Geode/modify/*`;
3. no include of the recorder side (`gd/recorder_host.hpp`, `gd/gd_model.hpp`, `core/rec/`);
4. the layer files never reach into the scene graph (`getParent`, `getRunningScene`, `getChildren`, `getChildByID...`);
5. `src/core/view/*` includes no Geode or cocos2d header.

It was tried against deliberately broken copies of the glue (a `LevelEditorLayer` mention, a `$modify`, a recorder include, a
`getParent()`, a Geode include in the view): each one fails it.

**What this does not prove:** that cocos2d behaves, i.e. that a sibling layer with a scissor box leaves the editor's drawing as it
was, and that the editor's frame time does not suffer. Only running it in the game can show that. The self-test (section 8)
exists for that.

## 3. What is drawn (Option A of the design, simplified)

An object is **its base sprite frame**, tinted. Three levels of detail, chosen from the zoom alone (one level for the whole
picture, with hysteresis so it does not flicker at a threshold):

| Level | When (an object of nominal size 30 units appears ...) | What is drawn |
|---|---|---|
| **Full** | 7 points or wider (`boxBelowPx`) | the object's own sprite frame, with its position, rotation, scale, flips and an approximate colour |
| **Box** | between 2.5 and 7 points (`cellBelowPx` .. `boxBelowPx`) | a tinted rectangle (the plain block frame scaled to the object's size) |
| **Cell** | below 2.5 points | no node at all; only the aggregate layer |

"Points" are the game's own units on the screen: the window is about 569 x 320 points whatever the resolution (about 3.4 physical
pixels per point at 1080p). So 7 points is about 24 pixels at 1080p.

**Aggregate layer.** Whatever has no node of its own (everything at the Cell level, and what is over the node cap, see below) is
drawn as tinted squares on a grid, one square per cell, its opacity the fraction of the cell that is covered (times a gain of
1.6, at least 0.15). Cells merge until they are at least 3 points on screen and there are at most about 3,000 squares.

**The cap.** At most `maxNodes` (12,000) objects have a node at any time, whatever the zoom: a 50,000-object level at a zoom where
all of it is in the picture costs 12,000 sprites at most, and the rest appears in the aggregate layer. Which objects get nodes
when more than the cap are in view is "the nearest to the camera first"; it is not a quality ranking.

**Not reproduced:** per-object z order inside a z layer (objects are in one batch per z layer in the order they were made), detail
sprites, glow, particles, animations, blending modes, HSV shifts and opacity of colour channels, triggers' effects. Colours come
from the level's colour channels in the recording and are approximate (`core/view/colors.hpp`): base colour only. Option C of the
design (boxes only) is what the Box level is; **Option B (a second hidden editor layer) is not implemented.**

## 4. The time budget

`scene.update` asks a `FrameBudget` before every small operation (make a sprite, move one, release one, index an object ...).
The budget says no once 4 ms of real time have passed in the frame, so a frame costs about 4 ms of scene work however much is
waiting; the rest waits for the next frame. Guarantees (tested with an injected clock): at least `minOpsPerFrame` (64)
operations are always allowed, and the clock is read every 4 operations, so a frame can overrun by at most a few operations.
What is in view is done first: changes to objects in view, then new nodes nearest the camera first, then everything else.
**`engine.tick` is not budgeted**: an event is applied whole. One event that touches every object of a 50,000-object level is one
tick of several ms (7-9 ms in the benchmark on the build machine) followed by about three frames of scene work.

A backlog of changes still to be read that is longer than twice the number of objects in the level (and at least 8,192) is replaced
by a rebuild from the state, so it cannot grow without end.

## 5. Camera modes

| Mode | Behaviour |
|---|---|
| **FollowEdits** (default) | frames everything that changed in the last 1.8 s (real time) with 35 % margin and glides there (450 ms time constant); with nothing changed yet, the whole level |
| **FollowEditor** | does what the editor's camera did when recording; this is a cosmetic channel and **only exists if camera recording was on**: otherwise the mode **follows edits and reports `cameraFallback`** |
| **FitLevel** | the whole level, always; a few stray objects far away are ignored (0.2 % on each side) |
| **Free** | stays where it is; `panBy`, `zoomBy` (anchored at a point), `setCamera` take it. Any of the three calls switches the mode to Free |

Zoom is limited to 0.02 .. 2.0; a change of the target zoom smaller than 20 % is ignored, so the picture does not "breathe". A
seek (or a jump to another session) puts the camera on its target at once.

## 6. Change highlights

An object that is created (green), pasted (blue), duplicated (violet), modified (amber) or deleted (red, a ghost where it was)
lights up for 0.7 s of **real** time (not recording time: at 64x the same object may light up every frame). Only changes near the
picture are kept, at most 400 at a time (nearest first), and a quad is at least 4 points on screen. A long change list is
sampled evenly, so a big paste still lights up where it is; **a mass transform (a long list of changes that are not creations)
is not highlighted at all**, and **a seek does not highlight what the jump changed**.

## 7. The glue in `src/gd/replay_layer.cpp`

* **Frames.** `FrameBook` finds, lazily, the sprite frame of each object type (`ObjectToolbox::sharedState()->intKeyToFrame(key)`
  then `CCSpriteFrameCache::spriteFrameByName`), retains it, and remembers its texture and size. Any type that has no frame (or
  whose frame has no texture) is drawn with the plain block's frame; types above 8,191 are too. If none of a few well-known block
  ids has a frame, `ReplayLayer::create` returns `nullptr` and logs an error.
* **Batches.** One `CCSpriteBatchNode` per (texture, z layer), children of one **content node**. The z layer is clamped to
  -64 .. 64 (GD's own run from -3 to 11), so a damaged recording cannot make one batch per value. The aggregate squares and the
  highlights are sprites of the block's frame in two batches of their own (below and above all object batches).
* **Pool.** A node that is not needed is hidden and kept for the next object of the same batch; sprites are **never removed from a
  batch node** (removing one moves every quad behind it). The consequence: a hidden pooled sprite still occupies its quad in the
  batch (it is drawn as nothing but it is in the vertex buffer). Memory does not shrink after a busy moment.
* **Camera.** The content node's `scale` is the zoom and its `position` puts the camera's centre in the middle of the picture.
* **Clipping.** `visit()` enables the GL scissor test for the layer's rectangle (converted to screen points with
  `convertToWorldSpace`, set with `CCEGLView::setScissorInPoints`), draws, then restores whatever scissor state it found.
  If a picture turns out not to be clipped or to be misplaced, this is the first suspect (see "open problems" in the report).
* **Threading and I/O.** Everything runs on the main thread; the layer does no disk I/O.
* **Failure.** One `try`/`catch` around `update` and one around `visit`; see section 2.

## 8. How to measure it in the game (`p5-selftest`)

The mod setting **"P5: run replay-layer self-test"** (`p5-selftest`, off by default). When it is on, 2.5 seconds after the editor is
entered, the mod builds two synthetic 50,000-object recordings **off the main thread** (a strip of 210,000 units and a dense
block of 7,500 x 6,000), opens a replay layer over the running editor scene (half the window for the strip, the whole window
for the block), and runs a table of scenarios (about one minute at 60 fps): the editor alone for a baseline, fit-to-level,
zoom 0.15 (boxes), zoom 0.5 (sprites), panning, 16x with follow-edits, one select-all-and-move at 1x, 20 seeks, and the block
at zoom 0.25 / 0.12 (the cap) and panning over it. The setting turns itself off when the test starts.

* The Geode log gets lines `[LTL][P5] <scenario> <frames>f | dt mean/p95/max | logic mean/p95/max | visit mean/p95/max | nodes peak, sprites owned |
  scene ops | picture complete after N frames`. **dt** is the game's frame interval; **logic** is the layer's own work
  (engine + scene + sprite calls); **visit** is its drawing **with `glFinish()` so the GPU's share is included** (this stalls the
  pipeline, so the numbers show the cost of the layer, not the smoothness of a real session).
* `p5_selftest.csv` in the mod's save folder has the same numbers (columns: scenario, frames, dt_*, logic_*, visit_*, peak_nodes,
  sprites_owned, scene_ops, idle_after_frames). It is written on a background thread.
* The first scenario has no layer: that is the editor's own frame interval on this machine, to compare the others against.
* What to look for: `dt` p95 close to the baseline's; `logic` and `visit` of a few ms; `sprites owned` around the node cap or
  below. If the picture is not clipped to its rectangle, or is misplaced, say so: that is the scissor (section 7).

The self-test is a development tool of this phase. It adds no hook, and it was the only code in the mod that opened a replay layer
until the viewer of Phase 6, whose controller now creates the layer too (`docs/viewer.md`).

## 9. How it was checked without the game

| What | How |
|---|---|
| The view's logic | `tests/view/` (127 tests): scene against the replay state after any mix of edits, camera moves and seeks, with a fake port that checks every call; budget; level of detail; caps; camera modes; highlights; index; colours. Plain C++23, C++20 shim, ASan + UBSan, TSan |
| Randomised | chain fuzz (random scripts, scene = state after every step), cap fuzz (hundreds of thousands of tiny scenes), scene fuzz (`LTL_FUZZ_SCALE`) |
| Do the tests notice a wrong view? | a mutation harness with 30 hand-made faults in the view core (a removed object that stays, a budget that never stops, a cap that is not checked, ...): **all 30 are noticed** (one by a hang, which the harness's 45 s limit catches) |
| Cost without the game | `tests/bench/bench_view.cpp` (output in `docs/bench-view-output.txt`): 50,000-object recordings, the scene's own time with a counting port that does no drawing |
| The glue compiles | `tools/gdstub/gen.py`: `clang++ -fsyntax-only` of the glue against the real Geode `Prelude`/`Enums`/`Traits` headers, declarations generated from the real `GeometryDash.bro`, and hand-written cocos2d stand-ins whose every signature cites the line of the real header it was copied from |
| Isolation | `tools/check_isolation.py` (section 2) |

Run them all: `sh tools/check_glue.sh` (the last three rows), `sh tests/build_tests.sh plain` (all suites), `LTL_SUITES=view sh tests/build_tests.sh
plain` (the view suite only).
