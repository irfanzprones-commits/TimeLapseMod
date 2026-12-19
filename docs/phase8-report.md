# Phase 8: editor-accurate drawing and the video export

What was asked: (1) objects in the viewer should match the editor 1:1 - texture, detail, colour, opacity, **glow** - and the viewer lacks the
editor's background and grid; (2) every object turned into a plain block after zooming out; (3) FFmpeg export: auto-download with `curl` or
a custom `ffmpeg.exe`, area selection, trimming by time stamps, skipping idle time, and export settings (folder, codec, resolution, ...).

**Nothing here has been built with Geode or run in Geometry Dash.** The pure logic is tested; the game-facing code is compile-checked
against the real Geode headers and bindings; what the game does with it is untested. Part 4 says exactly what that leaves open.

## 1. Why the two bugs happened (read from the code, matching the screenshots)

* **Wrong look.** The replay layer drew each object as its *base sprite frame only*, tinted with a colour from a table in which channel 0
  ("the object's own default"), unknown channels and channels without a colour were all white. So: no detail sprite, no glow, no extra
  sprites (the eye and teeth of the monsters in the screenshot are separate pieces), no opacity, no blending, no per-object HSV, and every
  object that is black or light-blue *by default* came out white (the white monsters in the second screenshot).
* **Blocks when zooming out.** `SceneConfig` swapped real sprites for a tinted rectangle of the plain block frame below 7 points
  (`boxBelowPx`), and for aggregate squares below 2.5 points; that is the third screenshot. While objects were waiting for a node (the
  per-frame budget) the squares covered them too.

## 2. What changed

| Part | Files |
|---|---|
| Colour channels with opacity, blending, copy + HSV shift, player colours, the light background (pure, tested) | `src/core/view/colors.*` |
| One object's look: channel defaults, per-object HSV, glow, warp, text, Z layer / order (pure, tested) | `src/core/view/look.*` |
| The quads and the game's draw order, the grid and the ground (pure, tested) | `src/core/view/quads.*` |
| The game's own sprites per object type, with colour roles found by asking the game's colour functions | `src/gd/object_book.*` |
| The layer: one vertex buffer, background art, ground, grid; no level of detail; export hooks | `src/gd/replay_layer.*` |
| Settings: 13 new (editor look, export), `max-nodes` 12,000 -> 60,000, LOD thresholds 0 in the game | `settings.def`, `mod.json`, `core/settings/settings.cpp` |
| Viewer: Export button, `Alt+E`, `exportVideo()` on the host interface | `src/core/ui/*`, `src/gd/viewer_controller.*` |
| Export core: time / piece syntax, FFmpeg command line, frame plan, process + encoder thread, locating and downloading FFmpeg (pure, tested against real curl / tar / ffmpeg) | `src/core/video/*` |
| Export glue: paths and the draft, the runner (renders frames off-screen), the two windows, the area picker | `src/gd/export_*.{hpp,cpp}`, `area_select.*`, `open_job.*` |
| Checkers and stand-ins extended for all of it | `tools/check_isolation.py`, `check_settings.py`, `gdstub/gen.py`, `tests/gdstub/*` |

Details: `docs/replay-layer.md` section 3 (drawing), `docs/video-export.md` (export).

## 3. What was verified here

| Claim | How | Result |
|---|---|---|
| Colours: opacity, blending, copied channels with HSV, player colours, LBG, per-object HSV, channel defaults, glow switch, warp, text, level art | `tests/view/test_look.cpp` (5), `test_basics.cpp` | pass |
| Quads: colours and opacity per role, premultiplied, glow first and additive, sort by Z order, stale quads dropped, clockwise rotation, mirrored flips, grid coarsening, ground at height 90 | `tests/view/test_quads.cpp` (4) | pass |
| The existing view logic still holds (scene, index, camera, highlights, LOD kept for the pure config) | `tests/view` 136 tests, plain and ASan + UBSan | pass |
| Time and piece syntax (`0:34-1:23`, en dash, open ends, merging), even frame size from an area, command lines, file names, Windows argument quoting, frame plan (idle skipping, pieces, fit-to-length) | `tests/video` (9 tests) | pass |
| FFmpeg download: HTTPS-only flags, accepted only when the SHA-256 matches, unpacked, a bad checksum leaves nothing behind | real `curl`, `tar`, `sha256sum` against a local file | pass |
| Encoding: frames through the pipe to a **real ffmpeg**: 25 frames in, 25 frames out at the right size, BT.709 tags; a failing and a cancelled encoder report and never hang | real `ffmpeg` + `ffprobe` | pass; ASan + UBSan and TSan clean |
| Viewer UI with the Export button and hotkey (17 hotkeys, 41 settings) | `tests/ui` 381 tests | pass |
| All 18 glue units compile against the real Geode 6.0.0 headers and the 2.2091 bindings; the Windows branch of the process code compiles | `tools/gdstub/gen.py` | pass |
| Every game function called has a Windows address or inline body in the bindings | checked by hand against `GeometryDash.bro` | yes |
| The layer names no game class; the object book touches only throw-away objects; the area picker reads only `m_levelEditorLayer` / `m_objectLayer` | `tools/check_isolation.py` | pass |
| mod.json and `settings.def` agree, hotkeys consistent | `check_settings.py`, `check_keybinds.py` | pass |

Not a result of this work: `tools/check_glue.sh` stops at its hook-doc step because `docs/hook_table.md` was generated from other
bindings than GitHub's current ones (two address differences of `ObjectToolbox`, which the mod no longer calls); it did so on the original
zip too. Its other stages were run one by one. One recorder test (`pipeline_counters_can_be_read_from_another_thread`) failed once in a
full run on this one-core machine and passed 3 of 3 alone; nothing in `src/core/rec` changed.

## 4. What is open (suspected, not known)

Drawing - the first three are what decides whether it looks like the editor:
1. `GameObject::createWithKey` must work on an object that belongs to no layer, and `updateMainColor` / `updateSecondaryColor` /
   `setGlowColor` must colour its sprites (they are the functions the game itself uses to apply a channel; their 16-byte bodies look like
   forwarders). If a call faults, the SEH guard catches it and that type is drawn as a plain block; after 20 failures the book stops
   asking. Look at the monsters and a glowing block first.
2. The default channel (`m_baseColor->m_defaultColorID`) of a type must be set by `createWithKey`. If it reads 0, objects keep the colour
   the game gave their sprites - then default-black objects may still be wrong.
3. The recording must hold the properties used: 41-44 (HSV), 96 (no glow), 131 / 132 (warp: **my reading of the keys, not checked**),
   31 (text). The recorder keeps every key it does not model, so they should be there.
4. Draw order assumptions: blending below normal inside a Z layer; sprite-sheet order GameSheet < 02 < 03 < 04; glow below everything of the
   layer. The light-background formula (background, 0.2 less saturation, mixed towards player 1 by the background's brightness) is from
   memory of the game, not from its code.
5. Ground at height 90 with `groundSquare_NN_001.png`, background `game_bg_NN_001.png` placed to cover the picture (no parallax), grid 30
   units, black at 35 %. Level header keys kA6 / kA7 / kA17 / kA18 for background, ground, line, font.
6. Premultiplied-alpha blending as the engine's own sprites; the GL calls are those of Geode's `Label`.

Export:
7. The off-screen picture: a `CCRenderTexture` of up to 3840 x 2160 pixels, read back with `glReadPixels` between `begin` and `end`. The
   game's content scale factor decides how many points that is; a size the card refuses is reported.
8. The dialogs: the layout was never seen on a screen (positions, the `navArrowBtn_001.png` arrows, `TextInput` filter). Expect to move
   things. `Popup` is Geode 6's non-template class, taken from the real header.
9. The area drag: the editor's object layer coordinates are taken to be the level's (recorded `y` includes the ground offset, so a block on
   the ground is at 105). Touch priority -600 is meant to put it above the editor.
10. The download: the URL and its `.sha256` sibling exist as of this writing (checked by search, not downloaded); `curl.exe` and `tar.exe`
    ship with Windows 10 and later. SmartScreen or antivirus may object to a new `ffmpeg.exe`.
11. Speed: nothing was measured. Frame time of the new layer, scene building cost at 60,000 nodes, export frames per second.

## 5. What to try first in the game

1. Open the viewer on a level with monsters and glowing blocks: do the colours, details and glow match the editor? Zoom all the way out.
2. Settings -> *Show the background*, *Show the grid and ground*: toggle them.
3. **Export** (or Alt+E): wait for "Reading the recording", pick 720p / 30 fps / 8x, press Export. If FFmpeg is missing, accept the download.
4. Try *Select* (drag over the editor), *Keep* with `0:10-0:30`, and the progress window's Cancel.
5. Look at `exports/` in the mod's save folder and at `ffmpeg/last-export.log` if anything failed.
