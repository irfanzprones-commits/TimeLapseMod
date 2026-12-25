v0.0.9-alpha

Status: the fix is in pure logic and covered by a new view test. It has NOT been built against the real Geode SDK or run in Geometry Dash.

Fixes

• Objects on custom colour channels turned white after leaving the editor and coming back, also in older timelapses. Playback that ran from one editor visit into the next kept the colour channels of the earlier one.


v0.0.8-alpha

Status: object_book.cpp passes the project's compile check against stand-in headers. It has NOT been built against the real Geode SDK or run in Geometry Dash.

Fixes

• Types with no object left in the level can now get their default colours from a built-in table (from the MIT-licensed GDRWeb project), so deleted black saws should not show white. An object in the editor still takes priority.


v0.0.7-alpha

Status: object_book.cpp passes the project's compile check against stand-in headers. It has NOT been built against the real Geode SDK or run in Geometry Dash.

Fixes

• Black saws and monsters that came out white: default colour channels are now read from an object of the same type in the editor.
• Cogwheels such as 1734: the detail sprite (the black body) is now added before the game sets up the pieces.
• A main sprite the game marks as not drawn is no longer drawn on top of its own quarters.

Known limit

• A type with no object left in the level still uses the bare copy's defaults, so it can show white.


v0.0.6-alpha

Status: object_book.cpp passes the project's compile check against stand-in headers. It has NOT been built against the real Geode SDK or run in Geometry Dash.

Fixes

• v0.0.5-alpha did not fix object 1734: the log showed the game had built only its main sprite. The viewer now runs the game's setupCustomSprites on objects that come out with no child sprites, which should add the missing quarters and black body. Unproven until tried.
• Black detail pieces with no detail channel now default to black.


v0.0.5-alpha

Status: the view and viewer tests passed with these code changes. The changed game-facing file (object_book.cpp) has NOT been compiled, and nothing here has been run in Geometry Dash. Treat every item below as unproven until you have tried it.

Fixes

• Big sawblades (for example object 1734) should no longer lose pieces in the viewer. Child sprites the game keeps hidden are now captured for objects that are not animated. It is not yet confirmed that this brings back the whole black body.
• Parts with a fixed colour no longer take blending from the base colour channel, which could make black parts invisible.

Changes

• The log gets an extra "[LTL] object ... sprites" line for objects with hidden sprites or a black detail channel, listing each sprite's depth, zOrder, visibility, opacity and colour.


v0.0.4-alpha

Status: the automated tests pass, and the changed game-facing files were type-checked against stand-in headers. This version has NOT been compiled against the real Geode SDK or bindings, and has not been run in Geometry Dash. Treat every item below as unproven until you have tried it.

Fixes

• The viewer drew the ground 3 blocks too high. Recordings keep level-data heights (floor = 0), but the floor was drawn at the editor's height (90). The export area picker had the same offset.
• Objects could miss pieces (sawblades showing only an outline). The detail sprite is now attached the way the game does it for a standalone object, the object's own hidden pieces are included, and black hazards keep their black.
• The viewer sat at a z-order above the game's popups; it now sits between the editor and popups.
• AFK button: its "on" colour was hidden while the pointer was over it, so a click seemed to do nothing. It stays visibly on, and a message says how much pause time it affects.
• FFmpeg: it is only "ready" after `ffmpeg -version` runs. It is looked for in the mod's download, config and resources folders, the game folder, PATH and the usual Windows install folders. Quoted paths and folders are accepted. The download no longer passes full paths to curl (which broke non-English user names), stops if the connection stalls, shows a percentage and is test-run after unpacking.

New

• The Export popups are replaced by an FFmpeg / Export tab in the viewer window.
• A time lapse button in the editor's pause menu (needs the Node IDs mod), using the mod's icon.
• Android and iOS build targets: touch input for the viewer; video export shows a notice there.


v0.0.3-alpha

This version was checked against the real Geode 6.1.0 headers and the GD 2.2091 bindings (every glue file compiles against them, the hook and isolation checks pass) and with the automated tests. It has not been run inside Geometry Dash: the three fixes below come from reading the game's own code and the reports, so treat each as unproven until you have tried it. Every object type the viewer builds now writes one line to the Geode log ("[LTL] object ..."); if something still looks wrong, that log is what tells what the game gave the viewer.

Fixes

• Closing the custom song window (Escape or Back) could crash the game inside SongSelectNode::customSongLayerClosed. Nothing in this mod uses that window, but the game calls the node that opened it through a pointer that can outlive it. The mod now checks that node is still on screen before the game calls it (the pointer is only compared, never used) and, if the game's closing code still faults, closes the window itself. A window whose opener is alive closes exactly as before.
• Popups of the game (level settings, the custom song window, the export and settings windows) now own the keyboard and the mouse while they are open. Before, a fullscreen viewer swallowed every key, so Escape left fullscreen instead of closing the popup, and a click on a popup's button under the viewer's panel went to the panel.
• Objects came out white, without their pieces. The viewer now wakes an object the way the game does for an object on screen (saws, monsters and orbs are created asleep and hidden), also takes the picture of animated objects (their animated sprite and child sprite), recolours pieces by asking the game which ones follow which colour, takes an object's default colour channel with the game's own rule, and keeps the colour a piece was created in when the object has no channel for it (it used to force white).
• The ground was drawn as up to 16 rows of square tiles; it is now ONE row of the game's ground picture, as tall as the picture is, hanging from the floor line. The floor line is the game's own picture (floorLine_NN_001.png), blended like the line colour channel says.

New

• A Settings button (a cog) on the control bar opens the mod's settings window.
• A Skip AFK button ("afk") on the control bar turns idle skipping on or off while you watch. It is the "Skip idle time" setting, so the choice is kept; the time line is redrawn and the playhead stays where it is in the recording.
• Export: FFmpeg is checked as soon as you press Export. If it is missing you get "FFmpeg is not installed" (a notice, and the same words in the export window and its dialogs).
• The default viewer panel is wider (264 x 170) so every button and the time still fit; a narrow panel drops the two new buttons first.
• Version 0.0.3-alpha (mod.json, CMake).


v0.0.2-alpha

None of this has been run inside Geometry Dash yet. Like v0.0.1-alpha, all changes were verified with automated tests and header/binding checks rather than live gameplay.

Visuals & Rendering

• Changed the viewer to draw objects the way the editor does: the game's own sprites, detail layers and extra pieces (such as the eyes and teeth of monsters), glow, colour channels with opacity and blending, per-object hue/saturation/brightness, player colours, and the light background colour.
• Added the editor's background, ground and grid to the viewer, with two new settings to switch the background and the grid and ground off.
• Raised the default node cap from 12,000 to 60,000 objects drawn at once (range 1,000 to 100,000).
• Fixed objects that are black or light blue by default coming out white; they now take their default colour channel.
• Fixed every object turning into a plain coloured block when zooming out; real sprites are now drawn at every zoom level.

Video Export & FFmpeg

• Added video export through FFmpeg. The new Export button (or Alt+E) opens an export window with area selection (drag over the editor), trimming by timestamps such as 0:34-1:23, skipping idle time, and a progress window with Cancel.
• Added FFmpeg handling: use your own ffmpeg.exe, or let the mod download it with curl (HTTPS only, and the file is kept only if its SHA-256 checksum matches). A failed export writes ffmpeg/last-export.log.

Settings, Hotkeys & Fixes

• Added 13 settings for the editor look and export (codec, resolution, frame rate, quality, preset, speed, idle skipping, end hold, FFmpeg path and download, export folder). There are now 41 settings and 17 hotkeys.
• Fixed a Windows build error: near and far are macros in the Windows headers, so two variables with those names stopped the build; they have been renamed.
• Known unchecked areas: In-game visual accuracy of the new rendering, export window layout, area drag behavior, FFmpeg download flow, and export performance/speed.


# v0.0.1-alpha

First public alpha. It was built in seven phases, listed here newest first. **None of it has been run inside Geometry Dash yet.** Everything below was checked with automated tests, with tools that compare the code against the real Geode 6.0.0 headers and the GD 2.2091 bindings, and with stand-ins for the game. Treat each in-game behaviour as unproven until you have tried it.

Targets: Geode 6.0.0, Geometry Dash 2.2091, Windows.

## Phase 7: live view, loop and settings
- Added the **LIVE view**. Opening the viewer while you edit plays your recording quickly to catch up, then follows about a second behind your newest edit.
- Added the **LIVE button**: red while following, amber while catching up, plain with a red dot when you have paused or scrubbed away. It takes the place of Fit and Reload while a recording is being written. **Alt+L** goes live again.
- Added **Loop** (Alt+O, or the setting): a finished recording starts again from the beginning when it reaches its end.
- Added **28 settings** in six groups (Recording, Storage, Viewer, Playback, Live view, Performance). Every number the mod used to keep as a constant is now a setting with a default and a valid range.
- Added **16 hotkeys**, all rebindable (two new: go live and loop).
- Added a safety net for the live view: it reloads a stale picture once, and if the viewer has to reopen three times within 90 seconds it turns the live view off for that editor session and tells you.
- "Record my edits" off now means no recording work at all and no recordings folder.
- Fixed a case where a viewer letting go of its live feed late could have disconnected a newer viewer's feed.
- Fixed the recorder never retrying to start its writer thread after one failed start. It now retries the next time the editor opens.
- Fixed a leftover session model staying attached after the recorder was switched off.

## Phase 6: the viewer
- Added the viewer: a **picture-in-picture panel** you can move, resize and collapse, a **fullscreen** mode, and an experimental **separate window** (off by default, for a second monitor).
- Added playback controls: play/pause, a speed ladder from 0.25x to 64x, jump back and forward, fit-to-length.
- Added a **time line** with bookmark marks, session ticks and an activity profile, plus previous/next bookmark.
- Added the **REC indicator** (recording, paused, not recording, recording off) and a **bookmark button**.
- Added 14 rebindable hotkeys; **Alt+T** shows or hides the viewer.
- Opening a recording happens off the main thread, and dragging the time line performs at most one seek per frame, so the editor stays responsive.

## Phase 5: the replay layer
- Added an isolated replay layer that draws the replay without touching the editor or the level.
- Added camera modes: follow edits, follow editor, fit whole level, free.
- Added culling, a node cap (12,000 objects drawn at once by default) with a coloured-cell fallback for the rest, and a per-frame time budget.
- Added change highlights: created, pasted, duplicated, modified and deleted objects light up for 0.7 seconds by default.
- Added an optional in-game self-test (off by default) that measures a 50,000-object replay and writes `p5_selftest.csv`.

## Phase 4: the replay engine
- Added the replay engine: playback clock, speeds from 0.25x to 64x, fit-to-duration, and seeking.
- Added **idle compression**: a gap longer than 3 seconds plays in half a second.
- Added optional **adaptive speed** (off by default).
- Added the live subscription that lets the viewer follow a recording as it is written.
- Random seeks are tested to give the same picture as replaying from the start.

## Phase 3: identity and storage
- Added a UUID and a fingerprint per level, so renaming, copying and importing a level are told apart and each recording stays with the right level. One file per level.
- Added **autosave** (every 5 seconds by default, with an option to force data to the disk) and **crash recovery**: a cut-off session is repaired the next time the file is opened.
- Added **retention**: old recordings are removed past a size limit (4 GB by default) or an optional age limit, always keeping a minimum number (5 by default) and never the recording in progress.

## Phase 2: the recorder
- Added the recorder: 43 editor hooks plus 7 lifecycle hooks capturing create, delete, transform, property changes, paste, duplicate, undo, redo, level header changes and selection.
- Added sessions, automatic pause during playtesting, idle detection (2 minutes by default), keyframes for fast seeking, and bookmarks.
- Added a fallback that compares the editor's object list with the recording and repairs anything the hooks missed.
- All file writing happens on a separate low-priority thread. The cost on the editor thread is measured at microseconds per action on a fake editor. The real figure is printed to the Geode log at the end of every session.

## Phase 1: the recording format
- Added the `.gdtl` recording format: append-only, compressed, checksummed, with an index and footer, and recovery from a damaged or cut-off file.
- Added `tools/gdtl_inspect.py`, an independent reader used to cross-check the C++ code on about 1,700 generated files.

## Phase 0: replay benchmark
- Added an in-game benchmark (off by default) to measure how expensive drawing a replay would be. Written but never run.
