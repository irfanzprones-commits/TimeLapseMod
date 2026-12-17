# Phase 6 report: the viewer

Scope (from the brief): a picture-in-picture panel (movable, resizable, collapsible), fullscreen and a separate window, controls,
a scrubber with markers, a REC indicator, a bookmark button, rebindable hotkeys.
Done when: the brief's "done when" line for this phase is not in my notes (only the scope list above is), so part 2 checks **every
item of the scope** instead, and the two hand-offs earlier reports gave to this phase (one seek per frame; opening a recording off
the main thread). If your criterion is a different one, say so and I will check that one.

**Nothing in this report has run in Geometry Dash.** The viewer's logic is pure code (no GD headers) tested through the same calls
the glue makes, with a fake host; the part that draws and takes input is compile-checked against the real Geode headers and
declarations generated from the real bindings, plus hand-written stand-ins for cocos2d and Win32. The Geode build itself has not
been done. Design and how-to: `docs/viewer.md`.

## 1. What was built

**The viewer** (`src/core/ui/`, 3,447 lines in 28 files, no GD, Geode, cocos2d or Windows header)

| File | What it does |
|---|---|
| `panel.*` | `PanelModel`: mode (Hidden / Pip / Fullscreen / Window), the PiP rectangle, collapse; move and resize gestures computed from where they started; edge anchoring when the screen changes; `serialize` / `restore` of the place |
| `layout.*` | `computeLayout` (title, REC, buttons, picture, time line; narrow panels drop buttons in a fixed order and never overlap) and `hitTest` (grips, widgets, time line, picture, title) |
| `viewer_ui.*` | pointer down / move / up / cancel and the wheel -> panel gestures, scrub, pan, zoom, `Command`s; the verdict "the panel took this" |
| `commands.hpp`, `hotkeys.*` | the command list; the 14 actions with their keybind keys and defaults; the bind-string grammar check |
| `session.*` | `ViewerSession`: play / pause / speed ladder / fit / jumps / bookmarks / camera / scrub / pan / zoom on top of `ReplayView`; failure handling (engine failed, seek failed) |
| `seek_governor.*` | one seek per frame at most, newest wish wins, pause between seeks of twice the cost of the last (at most 250 ms), the final position of a drag always arrives |
| `scrubber.*` | the time line's model: bookmark marks (merged when close), session ticks, activity profile, x <-> position, hover text, previous / next bookmark |
| `rec_indicator.*` | recorder figures -> text, blinking dot, tooltip (`REC 12:34`, `PAUSED`, `NOT REC`, `REC OFF`) |
| `async_open.*` | opening a recording on a worker thread: progress, cancel, hand-over of the finished engine, exceptions as failures |
| `chrome.*`, `format.*` | everything drawn as two lists of plain shapes and texts in screen points (statics / dynamics, each with a revision); clock and text helpers |
| `viewer.*` | the facade the glue talks to; `IViewerHost` is the few things only the game's side can do |
| `window_math.*` | the arithmetic of the separate window: whole-factor picture reduction (exact box average), letterbox fit, window point -> picture fraction, refresh pacing |

**The glue** (`src/gd/`, 1,825 lines): `viewer_controller.*` (one node per editor session, a sibling of the editor in its scene at
z 99990; polls the pointer and size, reads the recorder's status, runs the viewer, owns the layer and the window),
`chrome_node.*` (draws the two lists with `CCDrawNode` and `CCLabelBMFont`, redrawing a list only when its revision moved),
`viewer_input.*` (Geode mouse, wheel and keyboard events and the 14 keybind listeners; the game never sees a press the panel took,
nor its release), `viewer_window.*` (the experimental Win32 window).

**Changes to code of earlier phases** (each has tests or a check):
* `src/core/rec/flush_barrier.hpp` (new, 66 lines): a one-shot live tap that makes the writer flush, so a recording that is still
  being written can be opened with everything recorded so far; `tests/replay/test_flush_barrier.cpp` (5 tests, including the real
  writer thread).
* `src/core/store/session_store.*`: `OpenReport::sequence` (a counter of successful opens), so the viewer can tell that the file it
  read belongs to this editor session; 1 test.
* `src/gd/replay_layer.*`: frame hooks (before / after the layer's frame), `setActive`, and `setScissorScale` (the scissor in the
  pixels of an off-screen target, for the window). Phase 5's clipping path is unchanged when the scale is not set.
* `src/gd/recorder_host.*`: `recorderStatus()`, `addBookmark()`, `recordingSource()`. `src/gd/editor_lifecycle.cpp` creates and ends the
  controller with the editor; `src/main.cpp` installs the input. **No hook was added or changed.**
* `mod.json`: 15 new settings (14 keybinds, `separate-window`), 17 in all. `tools/`: `check_keybinds.py` (new), `check_isolation.py`
  (the viewer glue's rules), `gdstub/gen.py` and the stand-ins (the new glue units, `CCRenderTexture`, GL read-back, Win32).

**Tests:** `tests/ui/` (10 files, 6,902 lines, **258 tests**): basics 14, panel 33, pointer 32, chrome 37, scrubber 28, session 25,
viewer 54, async 11, window math 22, bookmark end to end through the real recorder 2.

## 2. The "done when" checks

| Check | Result |
|---|---|
| **PiP panel: movable, resizable, collapsible.** Moves and resizes are computed from the gesture's start, so a pointer that goes past a limit and comes back finds the panel under it; the panel is always entirely inside the screen, within 176 x 112 and 90% of the screen; a screen that changes size keeps right / top anchoring; collapse keeps the top edge; the place serialises and restores, and 17 kinds of malformed place string (NaN, infinity, a reversed or huge rectangle, trailing text, ...) are refused without changing anything | passes: `test_panel.cpp` (33), `test_pointer.cpp` (32); 300 random runs of 60 steps (gestures, screen changes, mode changes, collapse) with the invariants checked after every step |
| **Fullscreen and separate window.** The mode contract with the host (the host makes the window then reports it; a window the user closed hides the viewer and asks for nothing more; the window button inside the window and the close button end in the right mode, in the orders I tried; fullscreen is a visit and Escape leaves it) | passes: `test_viewer.cpp` (54), with a host that calls back from inside the viewer's own calls, as the real one does |
| The window's arithmetic: picture reduction is the exact rounded box average (checked against a plain reference on 400 random pictures and by sums for every factor 2..16), letterbox fit is centred and keeps the aspect, window point -> picture fraction round-trips, refresh pacing never goes below 33 ms or above 250 ms | passes: `test_window_math.cpp` (22) |
| **Controls.** Play / pause, speed ladder 0.25x..64x, reset to 1x, fit-to-duration, camera cycle, restart at the end, jumps, bookmarks, reload, a button that cannot work now is dim and ignored | passes: `test_session.cpp` (25), `test_viewer.cpp`, `test_chrome.cpp` (37) |
| **Scrubber with markers.** Bookmark marks (close ones merge, with a count), session ticks, activity profile, hover text, press pauses and resumes only what was playing, a jump to a bookmark lands just past it (never more than 500 ms of recording time, even inside a long idle stretch), previous / next bookmark from any position | passes: `test_scrubber.cpp` (28) and the session tests |
| **One seek per frame, throttled while dragging** (the hand-off of Phases 4 and 5) | passes: `SeekGovernor` tests incl. a randomised run: never two seeks in a frame, the newest wish wins, the last position of a drag is always sought |
| **Opening a recording off the main thread** (the hand-off of Phase 5) | passes: `test_async.cpp` (11) incl. cancel, exceptions, the engine handed over once, no data race under TSan |
| **REC indicator.** Texts, blink, `REC OFF` with a reason when the recorder stopped itself or the writer thread failed, the dropped-edits note | passes: `test_basics.cpp`, `test_chrome.cpp` |
| **Bookmark button.** Button and hotkey reach the host's `addBookmark()` (a fake host counts the calls; the host's call into the recorder is glue, compile-checked only); a bookmark made while recording is in the recording and the viewer's bookmark keys jump to the level exactly as the editor had it at that moment | passes: `test_bookmark_e2e.cpp` (the fake editor drives the **real recorder**, the real writer produces a `.gdtl`, the real engine opens it) |
| **Rebindable hotkeys.** 14 keybind settings, defaults, one table | `tools/check_keybinds.py`: table, `mod.json` and Geode's own key-name table agree, no duplicate chord; the bind-string grammar is tested |
| **Nothing touches the editor.** The viewer glue names no game class and installs no hook; `src/core/ui` includes no Geode, cocos2d or Windows header | `tools/check_isolation.py`: OK, 30 files checked against the 772 classes of the real bindings |
| Do the tests notice a wrong viewer? A mutation harness (scratch, not shipped): **366 hand-made faults** in `src/core/ui/` (285 for the panel, layout, pointer, session, scrubber, chrome and the facade; 81 for the window arithmetic) | **350 noticed** by a failing test or a crash; **16 survive, all judged equivalent by reading the code**, listed below |
| Whole suite on the final tree: plain C++23 `-O1`: format 81, recorder 104, storage 97, replay 135, view 127, viewer 258 tests, 0 failed. The viewer suite also under C++20, ASan + UBSan and TSan: 258 tests, 0 failed each | passes. The other five suites were run in plain mode only on this tree; the full matrix is part of the final verification |
| The glue compiles: `tools/check_glue.sh` (hooks vs bindings, hook table, `clang++ -fsyntax-only` of all 11 glue units against the real Geode `Prelude` / `Enums` / `Traits` and declarations generated from the real bindings, the Windows branch of `viewer_window.cpp`, isolation, keybinds) | passes (see the last item of part 3 for what that does and does not prove) |
| In-game run | **not done** |

**The 16 surviving mutants** (equivalent; the reason is what makes them equivalent):
`scrub-fractionOf-no-upper-clamp` (`toWarped` already stops at the total; the clamp is a rounding net);
`layout-total-forgets-gap` (slack in a total; layouts stay valid and disjoint; only the width at which the last button drops moves
by one gap); `layout-right-cluster-overlaps` (the placement check repeats the drop loop's guarantee);
`layout-content-hit-before-buttons` (picture and time line never overlap a button, which is tested, so the order does not matter);
`layout-hidden-widget-hit` (a hidden widget has no rectangle); `layout-empty-frame-has-items` (an empty frame has no visible item
either way); `panel-default-ignores-room` (`clampPlace()` runs right after); `panel-restore-nan-accepted` (a NaN fails the
orientation check that follows); `chrome-narrow-gap-used` (the fit check that follows rejects a 4-character clock in under 6
points); `chrome-collapsed-draws-the-rest` and `chrome-collapsed-draws-the-playhead` (a collapsed layout has no controls, picture
or track, and drawing checks visibility); `win-factor-fits-test-strict` (at equal widths the formula itself gives 1);
`win-factor-negative-width-allowed` (the other guard covers it); `win-size-empty-guard` and `win-size-normalised-empty` (an empty
result is empty whichever way it is returned); `win-reduce-one-takes-the-general-path` (factor 1 through the averaging gives the
same bytes; the copy is a speed shortcut). Two window mutants survived at first (`win-fit-guard-picture`, `win-fit-guard-client`):
the tests only checked `empty()`; they now pin the exact all-zero result, and both are killed.

**Defects found in my own code during the phase, by the tests or by reading while writing them (all fixed, each has its own test):** a time line of zero width was drawn when the
panel was very narrow; a resize grip of zero area was drawn; a jump to a bookmark could land far past the mark inside a long idle
stretch that the time warp had made short (now at most 500 ms of recording time); a seek failure that was transient stuck as a
permanent error (now cleared by the next seek that works); a press that something inside the viewer cancelled lost its ownership
before its release, so the game could have been shown a release for a press it never saw; collapsing with the hotkey during a
scrub left the clock paused; the window picture was reduced more than needed when a ragged edge made it fit (the factor is now
the smallest that fits). Two small things found by compiling and reading the Windows glue: a private-type error in the window
procedure and a missing `<iterator>` include. Two **test gaps** (not code defects) were found by surviving mutants and closed: no
tooltip while a button is held, and the exact all-zero result of the letterbox fit for a degenerate size.

## 3. Open problems and assumptions

**How to look (the thing I most need):** build the mod, open any level in the editor, press **Alt+T**. In this order:
1. The panel appears at the top right. Is the picture **inside** the panel and clipped to it (the clipping assumption of Phase 5,
   the first suspect if not)? Does the time line show activity and your bookmarks?
2. Drag the title bar, drag an edge, press the collapse button. Do clicks land where the pointer is (the pointer position comes
   from `geode::cocos::getMousePos()`; a non-16:9 window is the thing that could offset it)? Does a click **outside** the panel still
   reach the editor, and one **inside** it never?
3. Play, scrub, jump (Alt+Left / Alt+Right), next bookmark (Alt+PageDown), wheel zoom, drag to pan. Does dragging the time line stay
   smooth on a big level?
4. Alt+F (fullscreen): nothing reaches the editor, Escape leaves. Alt+B: a toast "Bookmark N added" and the mark appears after
   Reload.
5. Only then the separate window (setting "Separate window (experimental)", then the `[win]` button). Expect trouble there first.

**Known (found by tests, the benchmark or reading the code)**
* **There is no button in the editor for opening the viewer**: only the hotkey (and the keybind can be changed in the settings).
* **A recording opened now is a snapshot.** Reload opens it again with everything recorded since; following it live is Phase 7.
* **A hidden viewer keeps the opened recording in memory** (the picture is switched off, nothing runs) until the editor closes.
  Nothing bounds that memory yet (Phase 7). A long recording's open cost was measured in Phase 4, not through the viewer.
* **Opening the viewer for the first time in an editor session scans the whole recording** (progress bar), and Reload does it again.
* **Bookmarks are labelled "Bookmark N"**, N counting per editor session, so two sessions of one level can both have a "Bookmark 1".
  They cannot be renamed or deleted.
* **The viewer does not own the REC figures**: it reads the recorder's own state every 100 ms; `REC OFF` means the recorder or the
  writer thread said so.
* **The separate window pauses the game's drawing while you drag or resize it by its title bar** (Windows' modal loop). It is not
  remembered between editor sessions. A fault closes it for the rest of the game session.
* **The cost of the window at high texture quality:** the off-screen target is as big as the game window in pixels (about
  2,277 x 1,280 at the High setting), read back whole (about 11.6 MB) at up to 30 times a second while something moves, reduced to
  1,600 pixels wide. The pacing slows down when a frame is expensive. Not measured, because it needs the game.
* **Numbers I took from the sources, not from running anything:** the scroll direction (GLFW's: positive = wheel turned away), the
  priority and blocking behaviour of Geode's keyboard and mouse events, the format of keybind defaults.
* `src/gd/replay_proto.cpp` (Phase 0) is still not compile-checked and not used by anything.

**Suspected / not verified (needs the game)**
* **Input.** That `MouseInputEvent` / `ScrollWheelEvent` / `KeyboardInputEvent` fire for the editor's own clicks and keys in 2.2091,
  that returning `true` keeps them from the editor, that a late keyboard blocker does not block Geode's own keybind dispatch (it is
  designed to run after it), and that **Alt chords do not collide** with something in GD or Windows (Alt+F, Alt+B, Alt+P and so on
  are my defaults; if one collides, it is only a default).
* **Placement.** The controller sits in the editor's scene at z 99990. If the editor is entered through a scene transition, the
  controller is anchored on the root of its parent chain; what the game does then I could not check. If another mod puts something
  above z 99990, the panel is under it.
* **Drawing.** `CCDrawNode` fills and segments with an explicit blend function; `chatFont.fnt` at about 6 points (legibility);
  whether a redraw of the lists on every hover costs anything visible. The viewer does nothing while hidden and redraws a list only
  when its revision moves, but that is a design, not a measurement.
* **Clipping of the picture** inside the panel (the layer's scissor), as in Phase 5, and now also in the window's scaled scissor.
* **The panel's place is saved** as the mod's saved value `viewer-place` after a move or resize; that `getSavedValue` /
  `setSavedValue` keep it across restarts is what the Geode documentation says, not something I saw.
* **The separate window, all of it:** `CCRenderTexture` of the window's size covering exactly the visible area (so the render
  target's projection quirks do not matter), `glReadPixels` from the render target's frame buffer, the scissor mapping (a window
  that is not 16:9 and so letterboxed in the game is not handled), GDI drawing, GD's message loop dispatching the window's messages
  (the controller also pumps them), `WS_EX_NOACTIVATE` really leaving the editor's focus alone, closing while a frame is in flight.
* **The compile checks are weaker than a real build.** The stand-ins for cocos2d and Win32 are hand-written by me and cite the real
  headers by line, but they can hide a mistake (for example a wrong signature that my own declaration repeats). The real
  `geode build` has not been done.
* **Mutation testing covers the pure core only**; nothing in `src/gd/` is covered by a test, because there is no game to run it in.

## 4. Deliberately left out

* **An opener button in the editor's own UI** (the viewer opens with a hotkey): it needs a hook or a node placed in the editor's
  toolbar, and a hook is exactly what the rules say to avoid without the game to check it in.
* **A button or hotkey for pausing and resuming the recording by hand.** `Recorder::pause(Manual)` / `resume()` exist and are tested
  since Phase 2, the earlier documents said the pause button would come with the UI, and the REC indicator already shows `PAUSED`;
  but it is not in this phase's scope list as I have it, so I did not build it. Say so and it is a small addition.
* **Live mode** (LIVE badge, catch-up, follow live, loop) and **the settings page for the viewer and the view** (default viewer
  mode, the limits of Phase 5, thresholds): Phase 7. The viewer already carries the config fields; nothing sets them.
* **The recordings list** (browse, rename, delete, merge) and **bookmark editing** (rename, delete, a list).
* **A second OpenGL window** (GLFW): the SDK neither uses nor links GLFW, so a plain Win32 window with GDI was the safer route; the
  price is the pause while the window is dragged.
* Remembering the viewer's mode (or the window) between editor sessions; sound; text input; localisation (English only); mouse
  gestures are not rebindable (only keys are).
* **Phases 8 and 9** (the brief's later phases) were not started.
* No networking; nothing is written to the level or the editor; recordings stay local.
