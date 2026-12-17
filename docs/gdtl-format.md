# `.gdtl` format, version 1.0

Normative description of the Level Timelapse recording file. The reference implementation is
`src/core/gdtl/`; an independent reader written from this document is `tools/gdtl_inspect.py`, and
`tests/crosscheck.py` checks that the two agree on the same bytes (see "Verification" at the end).

The format is **frozen by design**: everything a later phase or version needs to add is added by
the compatibility rules in section 12 (new event types, new tags, new chunk types, appended
payload fields), never by changing what is written here.

## 1. Conventions

| Term | Meaning |
|---|---|
| integers | little-endian, fixed width (`u8 u16 u32 u64`) |
| `varint` | unsigned LEB128: 7 bits per byte, low group first, high bit = "more". At most 10 bytes; the 10th byte may only be 0 or 1. Non-minimal encodings (e.g. `80 00`) are accepted. |
| `svarint` | `varint(zigzag(v))`, `zigzag(v) = (v << 1) ^ (v >> 63)` on int64 |
| `string` | `varint length` + that many bytes. Opaque bytes; UTF-8 by convention. |
| `f32` | IEEE-754 binary32, little-endian bit pattern |
| `CRC-32` | the zlib / IEEE 802.3 CRC (poly `0xEDB88320` reflected, init and final xor `0xFFFFFFFF`): `zlib.crc32` in Python. Check value: `crc32("123456789") = 0xCBF43926`. |
| `TimeMs` | `u64` milliseconds. |
| `ObjectId` | `u64` *recording object id*: assigned by the mod, increasing, never reused, 0 = invalid. |

## 2. File layout

```
+----------------+
| file header    |  fixed 96 bytes + TLV tags + CRC
+----------------+
| data chunk 0   |  \
| data chunk 1   |   |  append-only, in write order:
| ...            |   |  Events, Keyframe and Meta chunks
| data chunk N   |  /
+----------------+
| index chunk    |  derived data (written by close())
+----------------+
| footer         |  fixed 64 bytes, always the last 64 bytes of a cleanly closed file
+----------------+
```

*Data chunks are the recording.* The index chunk and the footer are **derived data**: they can
always be rebuilt from the data chunks (section 10), so dropping them never loses an event. Opening
a closed file for appending removes the old index + footer and writes new ones when it is closed.

## 3. File header

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | magic `89 47 44 54 4C 0D 0A 1A` (`\x89GDTL\r\n\x1a`) |
| 8 | 2 | `versionMajor` = 1 |
| 10 | 2 | `versionMinor` = 0 |
| 12 | 4 | `headerSize`: total header bytes including tags and CRC. 100 <= headerSize <= 1 MiB. The first chunk starts at this offset. |
| 16 | 4 | `flags` = 0 (reserved) |
| 20 | 4 | `gdVersion`, e.g. 2091 for GD 2.2091 (0 = unknown) |
| 24 | 8 | `createdUnixMs`: when this recording file was created |
| 32 | 16 | `timelapseId`: UUID v4 bytes |
| 48 | 16 | `parentId`: UUID of the recording this one was copied from; all zero = none |
| 64 | 32 | `fingerprint`: SHA-256 of the level when the recording was created; all zero = none. Phase 3 writes SHA-256 over `"LTL-FP1"`, the level name, the creation stamp and the sketch (never the object count); a reader must treat it as an opaque 32-byte value |
| 96 | `headerSize - 100` | metadata tags (below) |
| `headerSize - 4` | 4 | `CRC-32` of bytes `[0, headerSize - 4)` |

A reader checks, in this order: magic (`NotAGdtl`), `versionMajor` (`UnsupportedVersion` unless 1),
`headerSize`, then the CRC.

### Metadata tags (TLV)

`varint tag`, `varint length`, `length` bytes; repeated until the end of the block. Used in the
header and in Meta chunks. A tag that appears twice: the later one wins. Unknown tags must be
preserved by tools that rewrite files.

| Tag | Value | Meaning |
|---|---|---|
| 1 | string | level name |
| 2 | string | mod version that wrote the file |
| 3 | string | platform, e.g. `windows` |
| 4 | string | display name chosen by the user (rename) |
| 5 | string | GD's level creation stamp (opaque) |
| 6 | string | free-form note |
| 7 | 32 bytes | fingerprint at the last save (overrides the header's) |
| 8 | string | the game's own per-level id when it has a usable one (Phase 3; never the online level id) |
| 9 | bytes | sketch: `varint n` (n <= 64) then `n` ascending, distinct `u64` hashes; a bottom-k sample of the level's object geometry at the last save (Phase 3, `docs/storage.md` section 2). A value that does not parse is read as "no sketch" |
| 10 .. 999 | | reserved for future use |
| 1000 + | | free for experiments |

The *effective* tags of a file are the header tags overlaid with every Meta chunk in file order.

## 4. Chunks

Every data chunk, and the index chunk, is `chunk header (64 bytes)` + `payload (storedSize bytes)`.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | sync `47 44 43 4B` (`GDCK`) |
| 4 | 1 | `type` (below) |
| 5 | 1 | `codec` (below) |
| 6 | 2 | `flags` = 0 (reserved) |
| 8 | 4 | `storedSize`: payload bytes as stored |
| 12 | 4 | `rawSize`: payload bytes after decompression |
| 16 | 4 | `payloadCrc`: CRC-32 of the stored payload bytes |
| 20 | 4 | `count`: events (Events), objects (Keyframe), entries (Index), tags (Meta) |
| 24 | 4 | `session`: 0-based session ordinal (0 for Index and Meta chunks) |
| 28 | 4 | reserved = 0 |
| 32 | 8 | `tStart`: time of the first event / the keyframe |
| 40 | 8 | `tEnd`: time of the last event (equals `tStart` for a keyframe) |
| 48 | 8 | `firstSeq`: global 0-based ordinal of the chunk's first event; for a Keyframe, the number of events written before it |
| 56 | 4 | reserved = 0 |
| 60 | 4 | `headerCrc`: CRC-32 of bytes `[0, 60)` |

| `type` | Chunk | Payload |
|---|---|---|
| 1 | Events | event records (section 6) |
| 2 | Keyframe | snapshot (section 8) |
| 3 | Index | index sections (section 9) |
| 4 | Meta | metadata tags (section 3) |
| other | unknown | **skipped** by readers; kept in the chunk table; preserved by tools |

| `codec` | Meaning |
|---|---|
| 0 | stored: `storedSize == rawSize` |
| 1 | LZ4 *block* format (no frame header), byte-compatible with the reference LZ4 block format |
| 2 | reserved (zlib / deflate) |
| other | a chunk this reader cannot decode (section 10 says what happens) |

The reference writer uses codec 1 only when the payload is at least 64 bytes **and** compression
saves at least ~3% (`compressed + raw/32 < raw`); otherwise it stores the chunk (codec 0).

Limits: `rawSize <= 32 MiB`; `storedSize <= rawSize + rawSize/255 + 16`.

### 4.1 Sessions and time

*Design sec. 6.6.* Every event time is **milliseconds since the start of the session it belongs
to** (steady clock), so time restarts at 0 in each session. The true gaps are stored (idle
compression is applied only when playing back).

* A **session** begins with a `SessionStart` event. Sessions are numbered 0, 1, 2, ... in file
  order, without gaps. A chunk's `session` field is that ordinal.
* **A chunk never spans two sessions**: a `SessionStart` event always begins a new Events chunk.
* Within a session, event times and keyframe times are non-decreasing in file order. The
  reference writer enforces this by raising a smaller time to the previous one (and counting it).
* The position of a point in the whole recording is `(session, t)`, ordered lexicographically.
  How a viewer lays the sessions out on one timeline (for example, concatenated, with the
  inter-session gap shown as an idle gap) is the viewer's business; the index stores each session's
  duration and wall-clock start for that purpose.

### 4.2 Keyframe placement

A Keyframe chunk is written **between** two Events chunks: the writer closes the open Events chunk
first. A keyframe therefore reflects *every* event that precedes it in the file and *none* that
follow, even when events share its timestamp. `firstSeq` of a keyframe is the count of preceding
events, so "keyframe + forward replay" means: restore the keyframe, then apply every event whose
global ordinal is `>= firstSeq`.

## 5. Shared encodings

**Id list**: `varint n`, then `n` x `svarint (id - previousId)` (previous starts at 0). Order is
preserved. Consecutive ids cost one byte each.

**Setting list**: `varint n`, then per entry: `string key`, `u8 flags` (bit 0 = removed), and, if
not removed, `string value`. (A removed entry carries no value.)

**Property value**: `u8 tag` then:

| tag | value |
|---|---|
| 0 | none: "removed / back to default" (meaningful only in `ObjectsPropertyChanged`) |
| 1 | `svarint` integer |
| 2 | `f32` |
| 3 | `string` |
| 4 | int list: `varint n`, `n` x `svarint` |

An unknown tag makes the whole event undecodable (it is then treated as an unknown event, see 6.2).

**Property list**: `varint n`, then `n` x (`varint key`, property value). The keys are opaque to
the format; the recorder uses GD's save-string property keys.

### 5.1 Float columns (lossless coordinates)

Positions, rotations and scales are float32 and **must round-trip bit-exactly** (a replay has to
reproduce the editor's object list exactly). A column of floats is coded one value at a time:

* **fixed form**, used when `v` is finite, `|v * 1000| < 9e15`, and, with `q = llround(v * 1000)`,
  `float((double)q / 1000.0)` has exactly the bits of `v`: write `varint(zigzag(q - prevQ) << 1)`
  and set `prevQ = q`;
* **raw form** otherwise (arbitrary floats, NaN, infinities, `-0.0`, huge values): write `varint(1)`
  then the 4 bytes of `v`; `prevQ` is unchanged.

`prevQ` starts at 0 at the beginning of every column. A reader reconstructs
`float((double)q / 1000.0)` and rejects `|q| > 9e15`; a tag that is odd but not 1 is reserved and
invalid. Grid-aligned and short-decimal coordinates become small deltas; everything else still
round-trips exactly.

### 5.2 Object table

Used by `ObjectsCreated`, `ObjectsTransformed`, `ObjectsPropertyChanged` and by keyframes.

```
varint count
varint columns                       bit set = column present (below)
rid column:   count x svarint (rid - previousRid)          previous starts at 0; ALWAYS present
then, for each present column in this order, one value per object:
  key        varint
  x          float column            y            float column
  rotation   float column            scaleX       float column        scaleY  float column
  flags      varint                  zLayer       svarint             zOrder  svarint
  colorBase  varint                  colorDetail  varint
  props      property list (one per object)
```

| Bit | Column | Default when absent |
|---|---|---|
| 0 | key (GD object type id) | 0 |
| 1 | x | 0 |
| 2 | y | 0 |
| 3 | rotation (degrees) | 0 |
| 4 | scaleX | 1 |
| 5 | scaleY | 1 |
| 6 | flags (bit 0 = flipX, bit 1 = flipY, bits 2-31 reserved for the recorder) | 0 |
| 7 | zLayer | 0 |
| 8 | zOrder | 0 |
| 9 | colorBase (colour channel id, 0 = object default) | 0 |
| 10 | colorDetail | 0 |
| 11 | props | empty |

* In `ObjectsCreated` and keyframes the writer sends `key | x | y` always and every other column
  only if at least one object deviates from the default (compared by bit pattern, so `-0.0` counts as
  non-default). Absent columns decode as defaults, so the objects are reproduced exactly.
* In `ObjectsTransformed` / `ObjectsPropertyChanged` the `columns` value is explicit and **means
  "these fields changed"**: only those columns carry data, and the others are *not* part of the
  event. The two event types differ only in the intent they convey; both are applied the same way
  (section 7). Any bit combination below bit 12 is valid.
* A column bit at or above bit 12 makes the event undecodable. New columns are never added to
  existing events (section 12).

## 6. Events

### 6.1 Event record (Events chunk payload = `count` records, back to back)

| Field | Encoding |
|---|---|
| `dt` | `varint`: milliseconds since the previous event of the chunk (for the first event, since the chunk's `tStart`, i.e. always 0) |
| `typeAndFlag` | `varint`: `(type << 1) \| hasAction`. Type ids are < 2^62. |
| `action` | `varint`, only if `hasAction` = 1. Action ids group the events of one user gesture (design sec. 6.5); 0 / absent = not part of a multi-event action. |
| `length` | `varint`: payload byte length |
| `payload` | `length` bytes |

Example: `dt = 5 ms`, `ObjectsDeleted` (type 17), action 3, ids `{1, 2, 4}`:

```
05  23  03  04  03 02 02 04
dt  (17<<1)|1  action  length 4  count 3, deltas +1 +1 +2 (zigzag 2,2,4)
```

After decoding all records the chunk must be fully consumed and the last event time must equal
`tEnd`; otherwise the chunk is corrupt.

### 6.2 Unknown and undecodable events

An event whose type id this reader does not know is **skipped using its length**; its `dt` still
advances the running time, so its neighbours keep exact timestamps. A *known* type whose payload
cannot be decoded (a newer writer used a property tag or column this reader lacks) is treated the
same way. Readers expose both as an opaque event (type, payload bytes) so tools can copy them
without loss; a replay ignores them, and the next keyframe corrects the state.

A decoder reads the fields it knows and **ignores trailing bytes** in a payload (forward
compatibility: later versions append fields).

### 6.3 Event types

Type ids are part of the format and never change. **Cosmetic** events are ids 64..127: they are
off by default and enabled together by Cinematic Recording Mode.

| Id | Event | Payload |
|---|---|---|
| 1 | SessionStart | `svarint wallClockUnixMs`, `svarint utcOffsetMinutes`, `varint gdVersion`, `string modVersion`, `varint recordingFlags`, `varint cosmeticSampleMs` |
| 2 | SessionEnd | `svarint wallClockUnixMs`, `varint reason` |
| 3 | RecordingPaused | `svarint wallClockUnixMs`, `varint reason` |
| 4 | RecordingResumed | `svarint wallClockUnixMs` |
| 5 | Bookmark | `string label` |
| 16 | ObjectsCreated | `u8 origin`, object table (columns chosen automatically, section 5.2) |
| 17 | ObjectsDeleted | id list |
| 18 | ObjectsTransformed | object table (explicit columns, normally within `x y rotation scaleX scaleY flags`) |
| 19 | ObjectsPropertyChanged | object table (explicit columns, normally within `key zLayer zOrder colorBase colorDetail props`) |
| 20 | LevelSettingsChanged | setting list |
| 21 | UndoApplied | `varint steps` |
| 22 | RedoApplied | `varint steps` |
| 64 | CameraMoved | `f32 x`, `f32 y` (centre of the visible area, level coordinates), `f32 zoom` (1 = 100%) |
| 65 | SelectionChanged | id list (the complete selection after the change) |
| 66 | CursorMoved | `f32 x`, `f32 y` (level coordinates) |
| 67 | MouseClick | `f32 x`, `f32 y`, `u8 button` (0 left, 1 right, 2 middle), `u8 pressed` (1 down, 0 up) |
| 68 | LayerChanged | `svarint editorLayer` (-1 = all), `f32 gridSize`, `f32 zoom` |

Enumerations (unknown values are preserved, never rejected):

| Field | Values |
|---|---|
| `ObjectsCreated.origin` | 0 placed, 1 pasted, 2 duplicated (lets the viewer show a "paste flash") |
| `SessionEnd.reason` | 0 unknown, 1 saved and exited, 2 exited without saving, 3 game closed, 4 recovered (synthesised after a crash) |
| `RecordingPaused.reason` | 0 manual, 1 idle, 2 playtest, 3 other |
| `SessionStart.recordingFlags` | bit 0 camera, 1 selection, 2 cursor, 3 clicks, 4 layer, 8 Cinematic Recording Mode on: which cosmetic channels this session recorded |
| `SessionStart.cosmeticSampleMs` | minimum spacing of cosmetic samples (0 = unspecified) |

`UndoApplied` / `RedoApplied` are **markers**: the state change they cause is recorded as its own
events.

## 7. Replay semantics (what a consumer does with the events)

State = `{ objects by rid, level settings by key, camera?, selection, nextRid }`.

| Event | Effect |
|---|---|
| ObjectsCreated | insert each record (replacing an existing rid); `nextRid = max(nextRid, rid + 1)` |
| ObjectsDeleted | remove each id (unknown ids ignored) |
| ObjectsTransformed, ObjectsPropertyChanged | for each record whose rid exists, assign the listed `columns`; `props` entries **set** the key, or **remove** it when the value is "none" (tag 0); unknown rids ignored |
| LevelSettingsChanged | set `key = value`, or remove the key when `removed` |
| CameraMoved | `camera = {x, y, zoom}` |
| SelectionChanged | `selection = ids` |
| everything else | no replay state (markers, cosmetic samples) |

`tests/format/sim.hpp` contains a reference implementation used only by the tests.

## 8. Keyframe payload (snapshot)

```
u8      reason      0 session start, 1 editor save, 2 interval, 3 event count, 4 session end, 5 resume, 6 manual
varint  nextRid
setting list        the complete level header (no removed entries)
u8      hasCamera   bit 0; if set: f32 x, f32 y, f32 zoom
id list             the selection (empty if selection recording is off)
object table        every object, full records
```

Bytes after these fields are ignored. A keyframe is *self-sufficient*: restoring it and applying the
following events reproduces the editor state, which is what makes seeking independent of earlier
chunks. `count` in the chunk header equals the object count.

## 9. Index chunk and footer

The index chunk (type 3) payload is a list of sections: `u8 id`, `varint length`, bytes. Unknown
sections are skipped.

| Section | Content |
|---|---|
| 1 chunk table | `varint n`, then `n` x 72 bytes: `u64 offset` + the chunk's 64-byte header. Lists **every data chunk** in file order (never the index chunk). Required. |
| 2 session table | `varint n`, then per session: `varint ordinal`, `u8 flags` (bit 0 hasStart, bit 1 hasEnd), `svarint wallStartUnixMs`, `svarint utcOffsetMinutes`, `varint gdVersion`, `string modVersion`, `varint recordingFlags`, `varint durationMs`, `varint eventCount`, `varint firstChunk`, `varint chunkCount`, `varint endT`, `svarint wallEndUnixMs`, `varint endReason` |
| 3 bookmark table | `varint n`, then `n` x (`varint session`, `varint t`, `string label`) |
| 4 flags | `varint`: bit 0 = the recording contains cosmetic events |

Session fields: `durationMs` is the largest time seen in the session (events and keyframes);
`eventCount` sums its Events chunks; `firstChunk` is the position in the chunk table of its first
Events/Keyframe chunk and `chunkCount` the number of such chunks; `hasEnd` is false for a session that
was cut short (crash). The browser reads totals from here without touching any event.

### Footer (last 64 bytes of a closed file)

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | `indexOffset`: offset of the Index chunk header |
| 8 | 4 | `indexSize`: Index chunk total bytes (header + payload) |
| 12 | 4 | `chunkCount`: data chunks |
| 16 | 8 | `eventCount` |
| 24 | 8 | `recordedMs`: sum over sessions of the session duration |
| 32 | 4 | `keyframeCount` |
| 36 | 4 | `sessionCount` |
| 40 | 4 | `flags`: bit 0 = cosmetic events present |
| 44 | 4 | `indexPayloadCrc`: CRC-32 of the index chunk's stored payload |
| 48 | 8 | reserved = 0 |
| 56 | 4 | `footerCrc`: CRC-32 of bytes `[0, 56)` |
| 60 | 4 | end marker `47 44 54 45` (`GDTE`) |

## 10. Reading algorithm

**Open.** Read the header (section 3). Then:

1. *Fast path.* Accept the footer and index if **all** hold: the footer's end marker and CRC are
   valid; `indexOffset + indexSize + 64 == fileSize`; the Index chunk header CRC and its payload
   CRC (which equals `indexPayloadCrc`) are valid; the index decodes; the table totals equal the
   footer's; the chunk table is contiguous from `headerSize` and ends at `indexOffset`. Payload
   CRCs of data chunks are **not** read at this point; they are verified when a chunk is read (and
   by a full `verify`). This keeps opening a recording to a few small reads.
2. *Recovery (rebuild).* Otherwise scan from `headerSize`. At each position: parse a chunk header
   (sync, header CRC); the chunk must fit in the file; skip Index chunks (derived data); otherwise
   verify the payload CRC; for Events chunks decompress and decode every event record (this feeds
   the session and bookmark tables exactly as the writer did); accept the chunk. **Stop at the
   first chunk that fails any test**: a torn or corrupt tail is dropped. An Events chunk that
   cannot be decompressed or framed (for example an unsupported codec) also ends the valid data.
   A chunk whose session ordinal skips ahead of the next expected one ends the valid data.
   `validEnd` is the end of the last accepted data chunk; the bytes after it are reported as
   discarded.

The two paths produce identical tables for an undamaged file.

**Chunks of unknown type** are accepted, listed, and skipped. **Unknown event types** are skipped
(6.2). Readers never trust an index offset without re-checking the chunk header and CRC when they
read the chunk.

## 11. Writing algorithm

* `create`: write the header. `appendEvent`: the first event of a session must be `SessionStart`;
  it flushes the open Events chunk and starts the next session. An Events chunk is closed after 4096
  events or 256 KiB of raw payload (writer options), at a `SessionStart`, before a keyframe or a
  Meta chunk, on `flush()`, and on `close()`. Each chunk is written with a single write.
* `appendKeyframe(t, reason, snapshot)`: closes the open Events chunk, then writes the keyframe.
* `flush()` makes everything appended so far durable *without* writing a footer: after a crash the
  recording is recovered up to the last flush (a torn last chunk is dropped).
* `close()`: flush, write the Index chunk, then the footer, flush the file.
* `openForAppend`: open with the reader (recovering if needed), **truncate the file to `validEnd`**
  (removing the old index + footer or a torn tail), then append. The next event must be a
  `SessionStart`. Refuses a file with a newer major version.
* After an I/O error a writer refuses further work with the same error; the file stays recoverable.

## 12. Compatibility rules

* **Major version** (header): changes that old readers cannot skip. This build reads major 1 only.
* **Minor version**: compatible additions only; a reader of minor `m` opens files of any minor.
* New **event types** always get new ids; old readers skip them (6.2).
* Existing event payloads only ever **grow by appending fields**; decoders ignore trailing bytes.
  Object-table columns, property-value tags and enumerations are never repurposed: new columns or
  tags mean a new event type.
* New **chunk types**, **index sections** and **metadata tags** are skipped / preserved by old readers.
* New **codecs** use new ids (2 is reserved for zlib / deflate); a chunk with a codec the reader
  lacks cannot be read (a fast-path open still works; a recovery scan stops there).
* Reserved header, chunk and footer fields are written as zero and ignored on read.

## 13. Limits

| Item | Limit |
|---|---|
| chunk `rawSize` | 32 MiB |
| file header | 1 MiB |
| objects in one object table | 4,000,000 |
| level setting entries in one list | 1,048,576 |
| properties on one object | 1024 |
| event type id | < 2^62 |

Decoders check every count against the bytes that remain before allocating, so a corrupt count
cannot cause a large allocation; a hostile file can still cost memory proportional to its size.

## 14. Sizes (informative; measured, not guaranteed)

Event record sizes before compression:

| Event | Bytes |
|---|---|
| UndoApplied | 4 |
| ObjectsDeleted, 1 id / 1000 consecutive ids | 6 / 1007 |
| ObjectsTransformed, 1 object (x, y) | 13 |
| ObjectsPropertyChanged, set a group list on 1 object | 13 |
| ObjectsCreated, 1 grid block | 14 |
| CursorMoved / MouseClick / CameraMoved | 12 / 14 / 16 |
| ObjectsTransformed, 1000 grid objects (x, y) | 5294 |
| ObjectsCreated, 100 pasted level-like objects | 1204 |

Keyframes (50,000 objects built left to right: grid positions, a few rotations, 7% grouped): about
597 KB raw, 114 KB with LZ4 (about 2.3 bytes per object). A deliberately hostile data set (random
positions, random property strings) is 25.8 bytes per object raw and 19.1 compressed. The numbers
come from `tests/bench/bench_format.cpp` and depend on the data; run it for your own machine.

## 15. Verification

* `tests/format/*`: the byte layouts above are pinned by tests (header, chunk header, footer, an
  event record, event type ids); round trips are bit-exact for every float32 pattern; truncating a
  recording at every byte offset recovers exactly the chunks that were complete; damaging every byte
  of the footer or the index falls back to a rebuild with an identical index; mutated files never
  crash the reader (ASan/UBSan).
* `tools/gdtl_inspect.py`: a separate reader written from this document (its own CRC, LZ4 and
  varint code; it also decodes the index and checks the session and bookmark tables against the
  events). `tests/crosscheck.py` feeds identical bytes (intact, truncated, bit-flipped, with
  appended garbage) to both and requires the same answers.
