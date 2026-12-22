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
* The layer **owns what it draws**: quads in its own vertex buffer, made from prototypes. It holds no pointer to a game object, a
  level, or an editor class. (Phase 8: the prototypes come from `src/gd/object_book.cpp`, which asks the game to build ONE
  throw-away object per object type and reads its sprites - see section 3 and `docs/phase8-report.md`. That file is the only
  one that touches `GameObject`; it adds nothing to any layer.)
* **No hook** is installed by this code, and the layer's code names no game class at all.
* The replay state it draws is the engine's own copy (`gdtl::State`), built from the recording, not from the level.
* A failure inside the layer (an exception in `update` or `visit`) hides the layer, stops its updates and logs one error line.
  The editor and the recorder go on.

`tools/check_isolation.py` checks the static half of this mechanically (comments and string literals are ignored):
1. the four replay-glue files (`replay_layer.*`, `selftest_p5.*`) contain no identifier that is a class of the game, as declared in
   the real bindings (`GeometryDash.bro`, 773 names);
2. no `$modify`, no include of `Geode/modify/*`;
3. no include of the recorder side (`gd/recorder_host.hpp`, `gd/gd_model.hpp`, `core/rec/`);
4. the layer files never reach into the scene graph (`getParent`, `getRunningScene`, `getChildren`, `getChildByID...`);
5. `src/core/view/*` includes no Geode or cocos2d header.

It was tried against deliberately broken copies of the glue (a `LevelEditorLayer` mention, a `$modify`, a recorder include, a
`getParent()`, a Geode include in the view): each one fails it.

**What this does not prove:** that cocos2d behaves, i.e. that a sibling layer with a scissor box leaves the editor's drawing as it
was, and that the editor's frame time does not suffer. Only running it in the game can show that. The self-test (section 8)
exists for that.

## 3. What is drawn

**Phase 8 changed this section completely.** Before it, an object was "its base sprite frame, tinted with an approximate colour"
and, zoomed out, a box. That is why objects looked different from the editor (no detail sprite, no glow, black-by-default objects
white) and why everything turned into blocks when zooming out.

**An object is what the game itself builds for its type**, coloured the way the editor colours it:

* **The prototype.** `ObjectBook` asks the game for one object of the type (`GameObject::createWithKey`, which belongs to no level and no
  layer and is released at the end of the frame) and reads its sprite tree: the base sprite, the detail ("colour") sprite, the glow, and
  every extra piece (the eyes and teeth of a monster, the layers of a portal, the letters of a text object after
  `TextGameObject::updateTextObject`). Each piece becomes a textured rectangle with the exact corners and texture coordinates the game's own
  sprite has (read from `CCSprite::getQuad()` and the node transforms), so frame offsets, trimmed frames, rotated frames and child offsets
  are the game's, not reimplemented.
* **Which piece follows which colour is not guessed.** The book calls the game's own `updateMainColor`, `updateSecondaryColor` and
  `setGlowColor` on that throw-away object with three marker colours and classifies each sprite by what it turned into: base, detail,
  glow, or fixed (a black body, a white eye). A fixed piece keeps the colour the game gave it.
* **Colours** (`core/view/colors.*`, `look.*`, tested): channel colour, **opacity** and **blending**; copied channels with their **HSV
  shift** and copied opacity; **player 1 / 2** channels from the colours of whoever is watching; the **light background** derived from
  the background colour and player 1; the object's own **base / detail HSV** (properties 41-44); its **default channels** (an object whose
  record says channel 0 gets the channel its type defaults to - a monster's black body, its light-blue detail); the glow (additive,
  light-background or base coloured, off per object by property 96). The HSV transform is the game's own `GameToolbox::transformColor`.
* **Draw order** (`core/view/quads.*`, tested): Z layer, then glow below blending below normal, then sprite sheet, then Z order, then
  the order the objects were made. Rotation (clockwise), scale, flips (the whole object is mirrored), and warp (properties 131 / 132).
* **Behind the objects**: the level's background art tinted with the background colour, the ground (ONE row of `groundSquare_NN_001.png`,
  each tile as tall as its picture, side by side and hanging from the floor line at height 90, tinted with ground colour 1) with the
  game's own floor-line picture (`floorLine_NN_001.png`, additive when colour channel 1002 blends), and the editor's grid (one line per block, coarser when blocks get tiny).
  The two settings *Show the background* and *Show the grid and ground* switch them off.

**No level of detail by default.** The mod now sets the box and cell thresholds to 0, so an object keeps its real sprites at every zoom
level (`viewConfig` in `core/settings/settings.cpp`; the pure `SceneConfig` keeps its old defaults, which the tests of the Box and Cell
levels use). The aggregate squares remain for **one** case: objects over the node cap (`maxNodes`, default 60,000 now) have no node of
their own and are covered by them. Objects still waiting for a node while the scene is being built are NOT covered by squares any more
(`aggregateWhileBuilding` is off): for a moment they are missing instead of being blocks.

**Cost.** One vertex buffer for everything and one draw call per run of the same texture and blend mode, instead of one batch node per
(texture, z layer) with thousands of child sprites. Making a node is arithmetic on a handful of quads, so building a scene is far
cheaper than making sprites was. All of this is unmeasured in the game (see `docs/phase8-report.md`).

**Not reproduced:** animations (an animated object shows its first frame), particles, trigger icons and their labels, the editor's
dimming of other editor layers, the editor-only colours of some objects, object groups' effects, the parallax of the background.
**Option B (a second hidden editor layer) is not implemented.**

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

* **Prototypes.** `ObjectBook` (see section 3) is the layer's `IObjectMetrics` too: it answers the natural size of a type (the extent of its
  non-glow pieces) and its traits (default channels, layer, glow behaviour). A type the game cannot build - or one that faults while it is
  built (the build runs inside the structured-exception guard of `gd/seh.cpp`) - is drawn as a plain block; after 20 such failures the book
  stops asking. If none of a few well-known block ids can be built, `ReplayLayer::create` returns `nullptr` and logs an error.
* **One node, one buffer.** `QuadNode::draw` uploads the quads (the ground and grid below, the objects in the game's order, the highlights
  above) to one vertex buffer when anything changed - the same GL calls as Geode's own `Label` - and draws runs of the same texture and
  blend mode with one `glDrawElements` each. Normal blending is `(ONE, ONE_MINUS_SRC_ALPHA)` for premultiplied textures, glow and blending
  channels are `(SRC_ALPHA, ONE)`, as the game's own batch nodes.
* **No pool.** A node is a slot in the `QuadStore`; destroying one makes its quads stale and they are dropped at the next rebuild, so memory
  does follow the scene.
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
