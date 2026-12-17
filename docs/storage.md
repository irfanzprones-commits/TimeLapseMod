# Storage: identity, files, autosave, crash recovery, retention (Phase 3)

Everything in this document is pure logic in `src/core/store/` (no GD headers) plus a thin Geode glue that fills `LevelInfo`
(`src/gd/gd_model.cpp`) and starts the stack (`src/gd/recorder_host.cpp`). It all runs on the **writer thread**; nothing here runs
on the editor thread and nothing here touches the level.

What is proven and what is not: the logic is tested against a fake editor and an in-memory recordings folder (`tests/store`, 96
tests). **Nothing has run in the game.** Section 9 lists what only the game can answer.

## 1. Rules this layer keeps

* **The level is never written to.** Not a flag, not an id, not a name. The mod recognises a level by what the level already says
  about itself and by the recordings it has made.
* **The online level id is never used** (it is zero for an unpublished level, and the same for every copy of a published one).
* **No database.** The `.gdtl` files are the only source of truth (their header and metadata chunks hold the identity), so a folder
  that is copied, restored from a backup or edited by hand is understood as it is.
* **When the evidence is weak, prefer a new recording over mixing two levels into one.** A split history can be merged later; a mixed
  one cannot be pulled apart.
* **Never block the editor and never lose a history because of a storage problem.** A recording that cannot be written is left alone
  and a new one is started; a folder that cannot be created is a logged error and the editor carries on unrecorded.
* All of it is local files. No network.

## 2. Identity of a level

A recording carries (header fields and metadata tags, see `docs/gdtl-format.md` section 3):

| What | Where | Meaning |
|---|---|---|
| `timelapseId` | header | random UUID v4, made when the recording is created (`makeUuidV4`, bytes from `std::random_device`) |
| `parentId` | header | the recording this one was copied from; all zero = none |
| `fingerprint` | header, refreshed by tag 7 | SHA-256 over `"LTL-FP1"`, the level name, the creation stamp and the sketch. **Not** the object count |
| level name | tag 1 | the name when the recording last saw the level |
| creation stamp | tag 5 | GD's creation stamp when there is a usable one (opaque string) |
| game level id | tag 8 | `GJGameLevel::m_autoBackupID` when usable (opaque string) |
| sketch | tag 9 | the bottom-k sample of the objects at the last save (below), at most 64 hashes, 513 bytes |

**Sketch.** Every object is reduced to a 64-bit hash of its geometry: object type, x, y, rotation, scale x, scale y and the flip flags
(splitmix64 mixing). Not the recording id, not any property. The sketch is the 64 smallest distinct hashes. Because a hash is
uniformly distributed, the sketch is a uniform random sample of the level's objects, whatever their number, and two sketches
estimate the share of objects two levels have in common (`similarity`, 0..1, merging both sketches and counting the common
share of the 64 smallest of the union; exact for levels with fewer than 64 objects). It costs 15-40 ns per object on the machine I measured
(0.8 ms for 50,000 objects; `tests/bench/bench_store.cpp`, in-memory folder, so without file-system costs). It runs once when a session
opens and once at each editor save, on the writer thread.

An empty level has an empty sketch and says nothing about identity: it matches by name only.

**What the game tells us** (`LevelInfo`, filled by `GDModel::readLevels` with every read guarded against faults):

| Field | Source in 2.2091 | Used when |
|---|---|---|
| `name` | `GJGameLevel::m_levelName` | always |
| `localId` | `GJGameLevel::m_autoBackupID` | only if no other level in the level list has the same value (see below) |
| `created` | **nothing**: no creation stamp is available in the 2.2091 bindings, so it stays empty | never, for now |

`m_autoBackupID` is documented in the bindings only as *"k126, also editor level id api is out of a job now"*. What the game puts in
it, and whether the game's own "clone" copies it, is **unverified**. So it is treated as evidence, not as truth: an id (or stamp)
that appears on more than one level of the list (the open level included) is cleared for all of them (`clearSharedIds`), and a level
with no usable id is matched by name and objects. The log line for every session says `[level id present]` or
`[the game gave no usable level id]`, and the log of the start says how many ids were cleared as shared.

## 3. Which recording does the opened level belong to? (`matching.cpp`)

For each recording in the folder the level is compared with what the recording remembers (name, id, stamp, sketch). The first rule
that applies decides the relation:

| # | Condition | Relation | Result |
|---|---|---|---|
| 1 | both have a game id and they are equal | `SameLocalId` | continue |
| 2 | both have a game id and they differ | `CopyOf` if the objects look alike (similarity ≥ 0.5), else unrelated | new recording (with parent) / ignore |
| 3 | no id on one side; both have a stamp and it is equal | `SameCreated` | continue |
| 4 | no id on one side; both have a stamp and it differs | like 2 | |
| 5 | no usable id or stamp; **same name** | `LikelySame` if similarity ≥ 0.2 (or one side has no sketch) else unrelated | continue / ignore |
| 6 | no usable id or stamp; different name; objects look alike (≥ 0.5) | `LikelyRenamed` if **no other level** in the level list still has the recording's old name, else `CopyOf` | continue (renamed) / new recording (with parent) |
| 7 | anything else | unrelated | |

Among several candidates the strongest relation wins, then the larger similarity, then the more recent recording, then the file name
(so the choice is the same every time). Recordings whose id is shared with a newer file (`duplicateId`) are never chosen.

The two thresholds: 0.5 for "these look alike" when the name says nothing; 0.2 when the name is the same (the name already says "the
same level", the objects only have to rule out a different level that reuses the name, and a level rolled back to an old backup, or
rebuilt, still counts).

What this gives, in the cases the design asks for (all covered in `tests/store/test_matching.cpp`, `test_session_store.cpp`,
`test_stack.cpp`, with and without a game id):

* **Rename**: the same objects under a new name, and the old name is gone from the level list → the same recording continues; the
  recorded name and fingerprint are updated; the file keeps its name.
* **Copy**: the objects look like a recording whose level still exists under its old name → a new recording with its own UUID and
  `parentId` = the original's UUID; the original's recording is not touched. A copy that is then edited is still a copy.
* **Import** (a level file that is already in the list under another name or id, or that arrives from another player): handled like
  a copy: a new recording, parent set when it looks like an existing one.
* **A different level that reuses a name** (objects very different): its own recording, no parent.
* **Edited between sessions** (edited outside the recorder, or in another GD profile): similarity is a share of the *objects*, so a
  level that changed a lot still continues when the name is the same; it only becomes a new recording below 20% in common.
* **Renamed and edited at the same time, old name still in the list**: treated as a copy, because the evidence for "rename" is
  exactly "the old name is gone".

## 4. Files and the catalog

* One file per level: `<stem>-<uuid8>.gdtl`, stem = the level name at creation with every character outside `[A-Za-z0-9_-]` replaced
  by `_` and cut at 40 characters, `uuid8` = the first 8 hex digits of the id. The name never changes when the level is renamed;
  it is only a label (the identity is inside the file). A name collision picks another id (16 tries).
* Folder: `<mod save dir>/recordings/`. `StdDirectory` refuses any name with a path separator or `..`; files whose names are not plain
  ASCII are never listed or touched.
* **Catalog** = a scan of the folder: for every `.gdtl` file the header, the effective metadata tags, the index (sessions, events, time),
  the size and the time. The result is cached by size + modification time, so a folder of 300 recordings is read once and later
  scans cost a directory listing. A file that cannot be read (header damaged, locked) is listed as `unreadable`: never matched, never
  counted by retention, never deleted.
* Two files with the same id (copied by hand): the newest wins, the others are marked `duplicateId` and ignored.
* A Phase 2 recording (name only, no id sketch) is found by its name, continued, and gets its identity at the session open.

## 5. A session opens (`SessionStore::openSession`)

1. Make sure the folder exists; compute the sketch and fingerprint of the objects the level has *now*.
2. Scan the catalog; `decide()` (section 3).
3. **Continue**: open the file for append, close a session the game left open (`closeDanglingSession` writes a `SessionEnd` with
   reason `Recovered`, see section 7), and add a Meta chunk with any identity tag that changed (new name, new sketch, mod version).
   **New recording**: create the file with `CreateNew`, write the header (UUID, parent, fingerprint, tags) and sync it to the device.
   If the matching file cannot be opened for writing (locked, damaged beyond repair): log it, leave it as it is, start a new recording.
4. Apply retention (section 8). The recording being written is never a candidate.
5. Hand the writer to the pipeline.

At each editor save (the recorder's `onSave`), the shadow state's sketch and the level's name are compared with what the file
already says; only the tags that differ are written (one small Meta chunk). So: a rename in a session that never saves is *not*
written, and the next session finds the old name in the file and the new one in the level list, and handles it through
rule 6 as a rename. An unchanged level adds nothing to the file.

## 6. Autosave

The pipeline (`src/core/rec/pipeline.cpp`) flushes the recording every `autosaveIntervalMs` (default **5000 ms**, clamped to
1000–300000) **only when there is something new** (events appended since the last flush), on the writer thread, using
`Writer::flush(Durability::Device)` when `durableAutosave` is on (the default): the data chunks are written and then the file is
synced to the device (`fsync` / `FlushFileBuffers`, `src/core/gdtl/io_sync.cpp`). No footer is written at an autosave; the footer is
derived data and recovery rebuilds it (`docs/gdtl-format.md` section 10). A new recording's header is always synced at creation,
whichever mode is on, so a power cut cannot leave an empty `.gdtl` file.

The editor thread never waits for any of it: the recorder only pushes messages.

## 7. Crash model and recovery

*A crash* = the game process dies (crash, task manager, forced shutdown) in the middle of a session. *A power cut* = the machine
dies; what only the operating system's write cache held is gone.

* **What is lost**: the events appended after the last autosave flush. With the durable autosave: the same bound for a process crash and
  for a power cut. Without it (`durableAutosave = false`): the same bound for a process crash (the OS cache survives it), but a power
  cut can lose whatever the OS had not yet written (not bounded by the mod).
  The bound is measured from when the *pipeline appended* an event; the recorder itself holds an action back until the
  editor settles (`settleMs` = 250 ms; a popup that is watched by polling can add up to 1000 ms, `docs/recorder.md`), so
  "the most you lose" is the autosave interval plus that latency.
* **What the file looks like after a crash**: a prefix of the events, possibly with a half-written last chunk, no footer. The reader
  accepts it (the rebuild-by-scan path, `OpenReport::recovered`), cuts a torn tail, and every earlier chunk is intact (each chunk
  has its own CRC).
* **The next session**: the recording is found by the usual matching, opened for append, and the dangling session is closed with a
  `SessionEnd{reason = Recovered}` at the time of its last event. Nothing else is rewritten. A repeated crash does the same again;
  the tests crash the same recording many times.
* The catalog reports `recovered` (no usable footer) and `lastSessionOpen`.

Checked in `tests/store/test_stack.cpp` (property tests): for random crash times and for autosave intervals of 1, 2.5, 5 and 20 s,
the events that survive are an exact prefix of the events of the same session without the crash, and include every event appended more
than `interval + 2 ms` before the crash; the recording is then continued and replays to the same level the editor had.

## 8. Retention (`retention.cpp`, `policy.hpp`)

Defaults (`StoragePolicy`). The first six are mod settings since Phase 7 (`docs/live-and-settings.md`; `src/core/settings` maps them onto
the policy and `sanitized()` clamps whatever comes); `warnFileBytes` is a constant:

| Field | Mod setting | Default | Meaning |
|---|---|---|---|
| `retention.enabled` | `retention-enabled` | on | off = nothing is ever deleted |
| `retention.maxTotalBytes` | `retention-max-gb` (0 .. 1000, in GB) | 4 GB | 0 = no size limit |
| `retention.maxAgeDays` | `retention-max-age-days` | 0 (keep forever) | a recording whose last session ended longer ago is deleted |
| `retention.minKeep` | `retention-min-keep` | 5 | at least this many recordings always stay |
| `autosaveIntervalMs` | `autosave-seconds` (1 .. 300) | 5000 | |
| `durableAutosave` | `durable-autosave` | on | |
| `warnFileBytes` | (none) | 1 GB | a log warning when a recording is opened; nothing is trimmed |

A changed storage setting reaches the recorder at the next editor session: the store, the writer thread and the recorder are made again
then if any setting differs from the ones they were made from (`docs/recorder.md`).

When a session opens, after the recording to write to is chosen:

1. The recording being written is never deleted, and at least `minKeep` recordings stay, whatever the limits say.
2. Age: recordings whose last activity is older than `maxAgeDays`, oldest first.
3. Size: while the total is over `maxTotalBytes`: first the recordings of **levels that no longer exist** (no level in the level list looks like
   them), oldest first; then the others, oldest first.
4. Only readable `.gdtl` recordings are ever deleted. Unreadable files, files with other extensions and anything else are left alone.
   A file that cannot be deleted is logged and skipped; the others are still deleted and the session carries on.
5. Every deletion is logged with its reason. Nothing is deleted when a setting is off.

The policy is `sanitized()` so a nonsense value cannot switch the safeguards off (minKeep ≤ 100000, interval clamped).

## 9. What is not known until it runs in the game

* Whether `GJGameLevel::m_autoBackupID` holds a usable per-level id (stable across sessions, different for a copy). If it is not
  stable, the cost is fragmentation (a new recording per session, parent set), never mixing: the log line `recording file ...` says
  `continues` or `new recording` for each opened level, so one open-close-open of the same level shows which one it is.
* Whether the game's own "clone / duplicate level" changes the name and keeps the objects (then it is recognised as a copy through
  rule 6) or keeps the name (then the name rule would make it continue the original's recording: see section 10).
* How long `FlushFileBuffers` takes on your drive. It happens every 5 s only while you are editing and only on the writer thread.
* Whether the level list (`LocalLevelManager::m_localLevels`) is what the editor's level list shows at the time a level is opened.

## 10. Known limits (by design, or not solved)

* Two levels with the same name, no usable game id and sketches that overlap by 20% or more cannot be told apart; they share a recording.
  (A cloned level with the same name and no id would continue the original's recording until its objects differ below 20%.)
* Two game processes at once are not supported: there is no file locking between processes (the second would be writing into the
  same file). Geometry Dash does not normally run twice.
* The size limit is checked when a session opens, not while one runs; a single recording is never trimmed.
* The creation stamp is never available (no verified field), so a copy made by the game that keeps name and id is not detectable
  by stamp; that is what the object sample is for.
* The viewer (Phase 6) opens the recording of the editor session that is open; there is still no recordings list, and deleting,
  renaming a recording by hand and merging are not built.
* Retention treats "the level no longer exists" as "no level in the level list looks like the recording"; a level that is
  temporarily absent from the list (for example another GD profile) can make its recording the first one the size limit
  deletes. The default limit (4 GB) is large because of this.
