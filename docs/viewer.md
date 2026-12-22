# The viewer (Phase 6; the live view, loop and settings of Phase 7 are in `docs/live-and-settings.md`)

What it is: the part of the mod you look at and click. A small panel in the editor (picture-in-picture, "PiP") that plays a
recording with controls, a time line with markers, a REC indicator, a bookmark button and hotkeys; the same viewer can cover the
whole screen, and an experimental mode puts it in a window of its own. It has two halves:

| Half | Where | Knows about |
|---|---|---|
| **The viewer** (pure logic) | `src/core/ui/` (4,042 lines, 3,447 of them at the end of Phase 6) | the replay engine and the view of Phase 5; abstract `IViewerHost`. **No GD or cocos2d header.** Tested without the game |
| **The glue** | `src/gd/viewer_controller.*`, `chrome_node.*`, `viewer_input.*`, `viewer_window.*` (1,936 lines, 1,825 of them at the end of Phase 6) | cocos2d nodes, Geode events and settings, Win32. Compile-checked against the real Geode headers, **never run in GD** |

Nothing in this document has been seen in Geometry Dash. What was checked, and how, is in section 7 and in
`docs/phase6-report.md` (and `docs/phase7-report.md` for what Phase 7 added).

## 1. What the player gets

**Opening.** The hotkey **Alt+T** shows and hides the viewer (all hotkeys are Geode keybind settings and can be rebound). Showing
it opens the recording of the editor session that is open: the recorder is asked to flush what it still holds (since Phase 7 the
viewer attaches a live feed instead, which flushes the same way and keeps the picture growing), a worker thread
scans the file ("Opening the recording" with a progress bar), then the picture appears. If this editor session is not being
recorded the panel says why, in place of a picture. **There is no button in the editor for opening it, only the hotkey** (see the
list of what was left out in the report).

**The panel** (PiP). It starts at the top right of the screen, 264 x 170 points (a 16:9 screen is about 569 x 320 points,
whatever the resolution), at least 176 x 112 and at most 90% of the screen in each direction.

```
+---------------------------------------------------+
| title ................ REC 12:34  [-][win][full][x] |  drag to move, double-click to collapse
+---------------------------------------------------+
|                                                   |
|                  the picture                      |  drag to pan, wheel to zoom (about the pointer)
|                                                   |
+---------------------------------------------------+
| ====o======|===== time line with markers =======  |  press and drag to scrub
+---------------------------------------------------+
| [>] [<] 1x [>>] [fit]            [cam][bkm][rel] |
+---------------------------------------------------+
```

* **Move and resize.** Drag the title bar to move; drag an edge or corner to resize (eight grips). The panel always stays
  inside the screen and keeps its size limits; a pointer that goes past a limit and comes back finds the panel under it again.
  A press outside the panel is not taken: the editor underneath works as usual. A press that started on the panel stays the
  panel's until its release.
* **Collapse.** `[-]`, a double click on the title, or Alt+C: only the title bar stays (the picture stops working).
* **Fullscreen.** `[full]` or Alt+F: the viewer covers the screen and is **modal**: no key (other than a release) and no mouse
  button reaches the editor, because Delete or Ctrl+Z would otherwise edit a level you cannot see. Escape leaves fullscreen.
* **Window.** `[win]`: the experimental separate window, only offered when the setting is on (section 5).
* **Close.** `[x]` (or Alt+T): hides the viewer. The opened recording stays in memory with its picture switched off, so showing
  the viewer again is instant and costs nothing while it is hidden; **Reload** opens the recording again with everything
  recorded since. Showing it again returns to where it was (PiP, or the window), except that fullscreen is a visit: it
  returns to what it was before.
* **Controls.** Play / pause; slower and faster (0.25x to 64x, steps of the engine's speed ladder); the speed label (click: back
  to 1x); **fit** (fit-to-duration: the speed follows the length of the recording, into 30 s); **camera** (follow edits -> follow
  editor camera -> fit whole level -> free; any pan or zoom switches to free); **bookmark**; **reload** (opens the recording again
  with everything recorded since). A button that cannot work now is drawn dim.
* **The time line.** It is the engine's *warped* time line (idle stretches are short on it), so it shows an activity profile
  (how busy each stretch was), amber **bookmark** marks (close ones merge into one mark with a count), a tick for every
  **session start** (each later editor session of the same level), the played part and the playhead. Hovering shows "12:34 / 1:02:03", and the
  bookmark's label over a bookmark. Pressing on it pauses the clock, dragging seeks (see section 3), releasing seeks to the final
  position and resumes playing if it was playing.
* **The REC indicator** (title bar): `REC 12:34` with a dot that blinks while recording (time = this editor session's recording
  time); `PAUSED` (playtest or manual pause); `NOT REC`; `REC OFF` in orange when the recorder stopped itself or the writer thread
  failed, with the reason as a tooltip. A tooltip also tells when the writer queue refused edits and the recorder had to catch up.
  In a narrow panel it is only the dot.
* **Settings and Skip AFK (v0.0.3).** The cog at the right end of the control bar opens the mod's settings window (the one Geode shows
  for the mod). The "afk" button next to Fit turns idle skipping on or off while you watch: it is the "Skip idle time" setting
  (`idle-skip`), so the choice is kept, the time line is drawn again from the new map of time and the playhead stays where it is in the
  recording. A panel too narrow for every button drops these two first (below about 204 points). While a popup of the game is open (the
  level settings, the custom song window, the export or settings window) the viewer takes no key, click or wheel turn: the popup owns them.
* **Bookmark.** The button or Alt+B puts "Bookmark N" (N counts per editor session) into the recording being made, at this moment,
  and a toast says so. It works whether or not the viewer is open. Bookmarks cannot be renamed or removed in this version.
* **Hotkeys** (Geode keybind settings; the table is `src/core/ui/hotkeys.cpp`, checked against `mod.json` by `tools/check_keybinds.py`):

| Action | Default | Works with the viewer closed |
|---|---|---|
| Show or hide the viewer | Alt+T | yes |
| Add a bookmark to the recording | Alt+B | yes |
| Fullscreen / collapse | Alt+F / Alt+C | no |
| Play / pause | Alt+P | no |
| Faster / slower | Alt+Up / Alt+Down | no |
| Jump back / forward (5 s of playing time; holding repeats) | Alt+Left / Alt+Right | no |
| Previous / next bookmark | Alt+PageUp / Alt+PageDown | no |
| Next camera mode | Alt+V | no |
| Go to the start / the end (on a recording that is being written, "the end" is the live edge) | Alt+Home / Alt+End | no |
| Go live (Phase 7) | Alt+L | no |
| Loop on / off (Phase 7) | Alt+O | no |

Messages in the picture area: "Opening the recording" (with progress), the reason when there is nothing to show, "The replay
stopped: ..." when the engine latched an error (the picture stays at the last good frame; Reload opens it again), "Could not jump
there: ..." for a seek that failed (playback goes on; the next seek that works clears it).

## 2. The pure core (`src/core/ui/`)

```
Viewer  =  ViewerUi (panel + layout + pointer)  +  ViewerSession (transport)  +  AsyncOpen (loader)  +  Chrome (what to draw)
```

| File | What it does |
|---|---|
| `panel.*` | `PanelModel`: mode (Hidden / Pip / Fullscreen / Window), the PiP rectangle, collapse, move / resize gestures **relative to their start** (so a pointer that returns finds the panel again), anchors to the right / top edge when the screen changes, `serialize()` / `restore()` of the place (`pip=x0,y0,x1,y1;c=0`; the mode is deliberately not part of it) |
| `layout.*` | `computeLayout`: the rectangles of title, REC, buttons, picture, time line; narrow panels drop the least important buttons first and never overlap two; `hitTest` (grips win over widgets, widgets over the time line, content and title) |
| `viewer_ui.*` | `ViewerUi`: pointer down / move / up / cancel and the wheel -> panel changes and `Command`s, and the verdict "the panel took this" (3 pt dead zone before a drag, double click 350 ms / 8 pt) |
| `commands.hpp`, `hotkeys.*` | the `Cmd` list; the 16 `Action`s (14 in Phase 6, go-live and loop in Phase 7) with their keybind setting keys and defaults, and the grammar check of a bind string |
| `session.*` | `ViewerSession`: the transport on top of a `ReplayView` (play, speed, fit, jump, bookmarks, camera, scrub, pan, zoom) and what a failed engine or seek means |
| `seek_governor.*` | at most one seek per frame, the newest wish wins, the next one waits twice the cost of the last (at most 250 ms), the end of a drag always arrives |
| `scrubber.*` | the time line's model (marks, session ticks, activity profile), x <-> fraction, hover text, next / previous bookmark |
| `rec_indicator.*` | `RecStatus` (plain data from the recorder) -> `RecView` (text, dot, tooltip) |
| `async_open.*` | `AsyncOpen`: the opening scan on a worker thread: progress, cancel, the finished engine handed over once, an exception is a failure |
| `chrome.*`, `format.*` | `Chrome`: everything drawn as two lists of plain shapes and texts in screen points (statics: frame, buttons, marks; dynamics: playhead, REC, time, tooltip), each with a revision so a frame in which nothing changed costs nothing; text helpers (clock, ellipsis by code points) |
| `viewer.*` | the facade the glue talks to; `IViewerHost` is what only the game's side can do (add a bookmark, reload, ask for a window, "my state changed", "save the place") |
| `window_math.*` | the arithmetic of the separate window: picture reduction, letterbox fit, window point -> picture fraction, refresh pacing |

## 3. Rules that matter (each one has tests)

* **One seek per frame.** A seek costs more than a frame at 50,000 objects (10-13 ms mean, 59 ms worst; Phase 5). Every user
  seek goes through the `SeekGovernor`; jumps by a few seconds and to bookmarks are relative to where the last wished seek goes,
  so holding a key moves on instead of waiting for each seek.
* **A scrub pauses the clock** and resumes it only if it was playing, and not at the end of the recording (play there would
  start again from 0). Play at the end of a finished recording starts again from the beginning, as a seek.
* **A jump to a bookmark lands just past it**, never more than 500 ms of recording time past it, even inside a long idle
  stretch that the warp made short.
* **The panel owns a press from its start to its release**, including a press that something inside cancels (a mode change, a
  replaced recording); the game never sees a press the panel took, nor that press's release (`viewer_input.cpp` remembers which
  presses were ours).
* **Opening never blocks the game.** The first scan of a recording runs on a worker thread; closing the viewer cancels it and
  joins. The worker touches nothing of the game. To read a recording that is still being written, the recorder is asked to flush
  first (`core/rec/flush_barrier.hpp`: a one-shot tap that makes the writer flush, then detaches itself); the worker waits for
  it with a timeout.
* **Failures stay in the viewer.** Every game-facing call is `noexcept` with a try/catch; three failed frames in a row switch the
  viewer off; a failed replay stays at its last good picture with a message; nothing here reads or writes the level.
* **Closed costs nothing.** The controller's node is invisible and its update is not scheduled while the viewer is hidden.

## 4. The glue (`src/gd/`)

* `viewer_controller.*` (`ViewerController`, a `CCNode`): one per editor session, in the **editor's scene as a sibling at z 99990**
  (above the editor and its popups), created by the editor lifecycle glue after the editor is up, gone with its scene. Per frame
  while visible: reads the pointer and the window size, reads the recorder's status every 100 ms, runs the viewer's frame, draws
  the chrome. Saves the panel's place in the mod's saved value `viewer-place` when a move or resize ends.
* `chrome_node.*`: draws the two draw lists with `CCDrawNode` (fills as polygons, outlines as segments) and `CCLabelBMFont`
  (`chatFont.fnt`); redraws a list only when its revision moved; nodes are reused.
* `viewer_input.*`: Geode's `MouseInputEvent`, `ScrollWheelEvent` and `KeyboardInputEvent` (late priority, only while a modal
  viewer is up) and one `listenForKeybindSettingPresses` per hotkey. Holding a jump key repeats; releases always reach the game.
* `recorder_host.*` (viewer part): `recorderStatus()`, `addBookmark()`, `recordingSource()` (the recording of this editor session,
  the flush barrier or, since Phase 7, the live hub it attaches to the writer, and the store's open counter so the viewer can tell
  that the file it reads belongs to this session) and `detachLiveTap()` (lets go of a hub, and only that one).
* The replay layer (Phase 5) gained: frame hooks (before / after its frame), `setActive`, and a scissor scale (section 5).
  Nothing was added to the hooks of the recorder.

## 5. The separate window (experimental, off by default)

Setting **"Separate window (experimental)"** (`separate-window`). With it on, the `[win]` button appears and moves the viewer
into an ordinary Windows window; `[win]` inside the window brings it back to PiP; closing the window
with the X of its title bar closes the viewer (Alt+T shows it again, in the window).

Design: a plain Win32 window without an OpenGL context of its own. The viewer is drawn (laid out for a screen as big as the
game's, so it is the same viewer) into an off-screen `CCRenderTexture`, the pixels are read back with `glReadPixels`, reduced by
a whole factor when wider than 1,600 pixels, and shown with GDI `StretchDIBits` (letterboxed). Mouse input in the window comes
back as the viewer's pointer input. The window takes no focus from the editor (`WS_EX_NOACTIVATE`). It refreshes only while
something moves (playing, input, a redraw) and at most about 30 times a second, slower when a frame is costly. Any fault (an
exception, a GL error, a render target that cannot be made) closes the window, puts the viewer back in PiP, and the window is not
offered again until the game restarts; a toast says so.

Known: while you drag or resize the window by its title bar, Windows runs a modal loop and the game stops drawing until you let
go. The window is not remembered between editor sessions. All of this is unverified in the game.

## 6. Settings and saved values

| Name | Kind | Default | Notes |
|---|---|---|---|
| 16 hotkeys (`key-...`) | keybind | see the table in section 1 | rebindable in the mod's settings; `tools/check_keybinds.py` checks names and duplicates |
| `separate-window` | bool | off | experimental |
| `viewer-place` | saved value | (top right) | the PiP rectangle and the collapsed flag; the mode is not saved: every editor session starts in the form the `viewer-mode` setting says (PiP by default) |
| `p0-benchmark`, `p5-selftest` | bool | off | developer measurements of earlier phases |

Phase 7 made everything else a setting too (viewer mode, playback, loop, live view, limits, recording and storage): the table is in
`docs/live-and-settings.md`.

## 7. How it was checked without the game

* `tests/ui/`: **381 tests** now (basics 15, panel 38, pointer 33, chrome 44, scrubber 28, session 26, viewer 56, async 11, window
  math 22, bookmark end-to-end with the real recorder 2 = 275 for the viewer of Phase 6, some of them added to in Phase 7; Phase 7's own: live
  transport 49, live follower 15, live viewer 13, live job 8, settings 13, reopen policy 8), about 717,000 checks, in plain C++23, C++20,
  ASan + UBSan and TSan. (At the end of Phase 6: 258 tests, about 179,000 checks.)
  They drive the viewer through the same calls the glue makes (`tests/ui/ui_rig.hpp`: a fake host that counts what it is
  asked, a fake clock and a fake scene port, over recordings generated from scripted editor sessions and read back by the real
  replay engine; the bookmark test goes through the real recorder).
* A mutation harness (scratch, not shipped): 617 hand-made faults in `src/core/ui/` (a drag that does not clamp, a press that
  leaks to the game, a seek per mouse move, an off-by-one in the factor of the window picture, a live viewer that never lets go of the
  live edge, a reopen that waits too little, ...; 366 of them from Phase 6, 251 from Phase 7); 593 are noticed (by a failing test or a crash); the other 24 were judged equivalent by reading the code, each with its reason in the reports.
* `tools/check_glue.sh`: the glue compiles against the real Geode headers and declarations generated from the real bindings
  (including a Windows-branch pass of `viewer_window.cpp` with hand-written Win32 declarations), the hook table is current, the
  isolation rules hold (the viewer glue names no game class; `src/core/ui` includes no Geode / cocos2d / Windows header), the 16
  hotkeys agree between table, `mod.json` and Geode's key names, and the 28 settings of `settings.def` agree with `mod.json`.

What none of this can show: whether the panel is where it should be, whether clicks land, whether Geode's input events behave as
read from the headers, whether the picture is clipped inside it, what it costs in the game, and anything about the separate window.
The list of what to look at first is in part 3 of the report.
