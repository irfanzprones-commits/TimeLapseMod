# Video export (FFmpeg)

Opened with the **Export** button in the viewer's control row (a film frame with a play triangle) or **Alt+E** (rebindable, "Viewer: export a
video"). It turns the recording of the open editor into a video file.

## What you can set

| | |
|---|---|
| **Resolution** | 480p, 720p, 1080p, 1440p, 2160p. With an area selected the video takes the *shape of the area* inside this size (so there are no bars; both sides are even numbers) |
| **Frame rate** | 24, 30, 60 |
| **Codec** | h264 (libx264), h265 (libx265), vp9 (libvpx-vp9, `.webm`), av1 (libsvtav1), and the graphics-card encoders h264-nvenc / h264-amf / h264-qsv. A codec the FFmpeg build lacks fails with FFmpeg's own message |
| **Quality** | CRF / CQ / QP, 12 - 32 in the dialog, 0 - 51 in the settings (lower = better) |
| **Encoder effort** | ultrafast, veryfast, medium, slow (the settings only) |
| **Speed** | 1x ... 64x, or *fit* to 0:30 / 1:00 / 2:00 / 5:00 (the speed is chosen so the kept parts take that long) |
| **Skip idle (AFK) time** | a stretch with no edit longer than *Idle after* (5 s by default, settings) is shortened to half a second |
| **Camera** | follow the edits (as in the viewer) or fit the whole level as it grows |
| **Area** | **Select** hides the viewer and lets you drag a rectangle over the editor; the camera is then fixed on that part of the level and the video is cropped to it. **Clear** goes back to the whole level |
| **Keep** | the pieces of the recording to use: `0:34-1:23`, `0:34-1:23, 2:00-2:30`, `2:00-` (to the end), `-0:30` (from the start). Times are *recording time*, the ones the viewer shows on its time line and scrubber tooltip. Several pieces are cut together; overlaps are merged |
| **Hold the last picture** | the finished level stays 2 s at the end (settings) |
| **FFmpeg program** (setting) | your own `ffmpeg.exe`. If set, it is the only one used (a wrong path is an error, not a silent fallback) |
| **Export folder** (setting) | where videos go; empty = `exports` in the mod's save folder. Files are named `<level> <date> <time>.mp4` |
| **Offer to download FFmpeg** (setting) | see below |

The dialog shows the result before you start: length, frames, size and how much faster than recorded. *Export* is disabled while the
recording is being read, or when the pieces or settings make no video.

The choices are written back to the settings when you export, so the next dialog starts from them.

## FFmpeg

Looked for in this order: the **FFmpeg program** setting; `ffmpeg.exe` in the mod's save folder (`ffmpeg/`); `ffmpeg.exe` on `PATH`.
If none is found and *Offer to download FFmpeg* is on, **Export** asks once and then:

1. fetches `https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip.sha256` and the zip with **`curl.exe`** (HTTPS only, redirects
   only to HTTPS), about 110 MB;
2. checks the zip against its SHA-256 and throws it away if they differ;
3. unpacks it with **`tar.exe`** (both are part of Windows 10 and later) and keeps `ffmpeg.exe` in the mod's save folder.

## How a frame is made

For every output frame the exporter moves its own copy of the recording to the right moment, lets the same replay layer the viewer uses catch
up completely, draws it into an off-screen target of the video's size and reads the pixels back. The pixels go to FFmpeg's standard input
through a pipe, on a thread of their own, so a slow encoder never stalls the game; when FFmpeg falls behind, the exporter waits instead of
piling frames up. The game's frame rate does not matter to the result: frame *n* is always the same picture. The video is tagged BT.709,
limited range, which is what players assume for HD video.

Exporting works on a **private copy** of the recording (read when the dialog opens) and never touches the editor or the live viewer; the
editor can be used while it runs, but the progress window is modal. **Cancel** (or closing the window, after a confirmation) stops FFmpeg
and deletes the unfinished file. The last FFmpeg messages are in `last-export.log` in the mod's `ffmpeg` folder.

## What is not in the video

Everything that the replay layer does not draw (see `docs/replay-layer.md`, section 3): animations (an animated object shows its first
frame), particles, trigger icons, the editor's dimming of other editor layers. The highlights that mark edits are drawn as in the viewer.

## Limits

* At most three hours of video (a longer plan asks for a higher speed).
* The output size is limited by what the graphics card allows for one texture; a size it refuses is reported.
* One export at a time.
* Windows only for the helper programs (the code that starts them has a second branch used by the tests).

## Tests

`tests/video/` (9 tests): the time and piece syntax, the even frame size from an area, the command lines and file names, the frame plan
(idle skipping, several pieces, fit-to-length), finding FFmpeg, the download with a real `curl` and `tar` against a local file (accepted when
its checksum matches, refused and cleaned up when not), a real `ffmpeg` fed frames through the encoder (frame count, size and colour
tags checked with `ffprobe`), and a failing and a cancelled encoder. The checks that need `curl`, `tar`, `sha256sum` or `ffmpeg` are
skipped when they are not installed. Plain, ASan + UBSan and TSan runs are clean.
