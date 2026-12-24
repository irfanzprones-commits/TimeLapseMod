# Level Timelapse

Level Timelapse quietly records how you build a level in the editor, then lets you watch it back as a timelapse: every block placed, moved, recoloured and deleted, in the order you did it.

> **Alpha, not yet tested in the game.** The recording, storage, replay and viewer logic is covered by automated tests, and the code compiles against the real Geode 6.0.0 headers and the GD 2.2091 bindings. But this build has **not** been loaded into Geometry Dash yet. Expect rough edges, and please report what you find (see *Reporting problems* below).

## What it does

* **Records your edits.** Place, delete, move, rotate, scale, paste, duplicate, undo and redo are all captured as a small event log, one file per level. Playtesting pauses the recording automatically.
* **Replays them as a timelapse.** A picture-in-picture viewer opens inside the editor and plays your level being built, from 0.25x up to 64x speed.
* **Skips the boring parts.** Long pauses are compressed, and an optional adaptive speed slows down for busy stretches. Fit-to-length plays the whole recording in a time you choose.
* **Shows you what changed.** Edited objects light up briefly, and the camera can follow the edits, follow the editor, fit the whole level, or stay where you put it.
* **Goes live.** Open the viewer while you edit and it catches up quickly, then follows about a second behind your newest edit. A red **LIVE** button shows the state and takes you back to the live edge.
* **Scrubber with bookmarks.** Drag along the time line, add bookmarks, and jump between them.
* **Survives crashes.** Recordings are autosaved every 5 seconds by default, so a crash loses at most that much. A cut-off recording is repaired the next time the file is opened.
* **Recognises your level.** Renaming a level, copying it, or importing it is handled, so a recording follows the level it belongs to.

## Getting started

1. Install the mod and open any level in the editor. Recording starts by itself.
2. Build something. Save and leave when you are done.
3. Open the editor again. Show or hide the viewer with the **time lapse button in the editor's pause menu**, or press **Alt+T**.

## The viewer's two tabs

* **Viewer**: the replay.
* **FFmpeg / Export** (Windows): video settings, what to export, and FFmpeg. It shows whether FFmpeg was found and where. **Download** fetches it, **Browse** or **Type path** points at your own copy, **Test** checks again. **Export video** then renders the file; keep the level open until it finishes.

## Hotkeys

Every hotkey can be rebound in the mod's settings.

| Key | Action |
|---|---|
| Alt+T | Show or hide the viewer |
| Alt+F | Fullscreen |
| Alt+C | Collapse the panel |
| Alt+P | Play / pause |
| Alt+Up / Alt+Down | Faster / slower |
| Alt+Left / Alt+Right | Jump back / forward |
| Alt+Home / Alt+End | Go to the start / end |
| Alt+B | Add a bookmark |
| Alt+PageUp / Alt+PageDown | Previous / next bookmark |
| Alt+V | Next camera mode |
| Alt+L | Go live |
| Alt+O | Loop on / off |

## Your recordings and your disk

Recordings are ordinary files in the mod's save folder, under `recordings/`. They stay on your computer: the mod uploads nothing. The only thing it ever downloads is FFmpeg, and only after you agree.

By default old recordings are cleaned up once all of them together take more than **4 GB**, and at least the **5** newest are always kept. The recording being written is never deleted. You can change the size limit, add an age limit, or turn cleanup off in the settings. Turning **Record my edits** off stops all recording and writes nothing.

## Settings

There are 28 settings in six groups: Recording, Storage, Viewer, Playback, Live view and Performance, plus the 16 hotkeys. Each one explains itself and says whether it applies immediately or the next time you open the editor.

Two switches at the bottom are for development only and are off by default (the replay-layer benchmark and self-test). Leave them off unless you were asked to run them.

## Known limits

* Geometry Dash **2.2091**, Geode **6.1.0**, and the **Node IDs** mod. Video export and the separate window are **Windows only**.
* **Android and iOS are new and untested**: recording and the viewer are meant to work (open it from the pause menu), with no pinch zoom yet.
* The **separate window** option (for a second monitor) is experimental and is off by default. If it misbehaves, the viewer goes back into the editor.
* The recorder does not store camera movement yet, so the "follow editor" camera behaves like "follow edits".
* A live viewer has no Reload button. Some playback settings apply the next time a recording is opened.
* Very large levels, or a very small live-view memory setting, can make the live view reopen itself. If that happens three times in 90 seconds it switches itself off for that editor session and shows a message.

## Reporting problems

The most useful things to send are:

* The lines starting with `[LTL]` from the Geode log. At the end of every editor session two of them, beginning `recording ended`, report what recording cost and what it captured.
* A line saying `the hooks missed N objects` with N above 0, if you see one. It means some game function changes objects that the mod does not hook yet.
* The first compile error, if the mod fails to build.
* Which hotkey, button or setting did not do what its description says.

A recording can be inspected outside the game with `tools/gdtl_inspect.py` from the source repository, which is useful to attach to a report.
