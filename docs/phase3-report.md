# Phase 3 report: identity and storage

Scope (from the brief): UUID, fingerprint, copy detection, autosave, crash recovery, retention limits.
Done when: **rename / copy / import behave correctly, and a crash loses at most the autosave interval.**

Nothing in this report has run in Geometry Dash. Every result below is from the pure logic, tested with a fake editor and an
in-memory recordings folder, plus one run on the real file system of the build machine (Linux) with the independent Python reader.
The Geode build itself has not been done either.

## 1. What was built

**Identity and storage logic** (`src/core/store/`, no GD headers; full description in `docs/storage.md`)

| File | What it does |
|---|---|
| `uuid.*` | UUID v4 from an `IEntropy` (`std::random_device`; deterministic fake in tests); text form, parse |
| `sha256.*` | SHA-256, incremental, checked against the published vectors and against Python `hashlib` at every padding boundary |
| `identity.*` | the **sketch** (bottom-64 sample of per-object geometry hashes), `similarity`, the **fingerprint** (SHA-256 of name + creation stamp + sketch, not the object count), read / write of the identity metadata tags |
| `matching.*` | `decide()`: which recording a just-opened level belongs to; the rename / copy / import rules |
| `catalog.*` | the recordings folder read from the files themselves (header, effective tags, index), cached by size + mtime; duplicate ids (hand-copied files); unreadable files left alone |
| `directory.*` | `IDirectory` (real folder and in-memory folder for tests); names cannot leave the folder |
| `retention.*`, `policy.hpp` | the retention planner (age, total size, minKeep, never the active file, orphans first) and the storage settings with defaults |
| `session_store.*` | `SessionStore`, the recorder's `ISessionStorage`: one file per level, create / continue, repairs a cut-off session, applies retention, updates the stored identity at each editor save |
| `../level_info.*` | `LevelInfo` (name, game id, creation stamp as plain strings) and `clearSharedIds` |

**Changes to earlier layers**
* `src/core/gdtl`: metadata tags 8 (game level id) and 9 (sketch); `Writer::flush(Durability::Os | Device)` with `io_sync.cpp`
  (`fsync` / `FlushFileBuffers`); `Writer::closeDanglingSession()` (a `SessionEnd{Recovered}` for a cut-off session). The Phase 1
  `openForAppend` and `appendMeta` are now used by the store. The file layout did not change (version 1.0).
* `src/core/rec`: `storage.hpp` (the `ISessionStorage` interface the pipeline writes through), the pipeline's autosave
  (`flushIfDue`, `msUntilFlushDue`, durable flush), the level's identity travelling with `SessionParams` and the save message.
* `src/gd`: `gd_model` reads the level name, `m_autoBackupID` and the other levels of `LocalLevelManager::m_localLevels` (every read
  fault-guarded, bounded); `recorder_host` builds the `StdDirectory`, the `SessionStore` and the `WriterThread` with the autosave
  settings. The hooks themselves did not change.
* `tools/gdtl_inspect.py` shows the identity (parent, game id, stamp, sketch, effective name); `tools/gdstub/gen.py` also
  compiles `io_sync.cpp`'s Windows branch (`CreateFileW`, `FlushFileBuffers`) with `_WIN32` forced.

**Tests and docs:** `tests/store/` (96 tests: `test_basics`, `test_catalog`, `test_matching`, `test_session_store`, `test_stack`, plus the
scaffolding `memdir`, `recfile`, `entropy`, `stack`), `tests/bench/bench_store.cpp`, `docs/storage.md`, `docs/gdtl-format.md` (tags 8 and 9).

## 2. The "done when" checks

**Rename, copy, import** (`test_matching.cpp`, `test_session_store.cpp`, and end to end through the recorder in `test_stack.cpp`):

| Case | Result |
|---|---|
| same level reopened | continues its file (`the_same_level_continues_its_recording`, `the_next_session_of_the_same_level_goes_into_the_same_file`) |
| renamed, old name gone from the list | continues; the recorded name is updated, the file keeps its name (`a_renamed_level_continues_when_the_old_name_is_gone`, `renaming_a_level_keeps_its_file_and_updates_the_recorded_name`) |
| renamed **and** edited | still continues (`a_renamed_and_edited_level_still_continues`) |
| copy while the original still exists | new file, new UUID, `parentId` = the original's; the original's file is byte-for-byte untouched (`a_copy_gets_its_own_file_and_the_original_stays_untouched`); a copy edited later is still a copy |
| import of an existing level (other game id, or other name) | new recording with a parent when it looks like an existing one (`importing_a_level_that_already_exists_makes_a_new_recording_when_the_game_ids_differ`) |
| different level, same name | its own recording, no parent (`a_different_level_that_reuses_a_name_gets_its_own_recording`) |
| level restored from an old backup | continues (same name, 20% or more in common) |
| long histories: rename, copy, rename back | one recording per level (`rename_then_copy_then_rename_back_over_a_long_history`) |
| the game gives no id | all of the above also with ids missing (`stack_rename_copy_and_import_without_any_game_id`); ids shared by several levels are discarded (`an_id_that_two_levels_share_is_used_for_neither`) |
| Phase 2 recordings (no identity tags) | found by name, continued, upgraded (`a_recording_of_phase_2_is_continued_and_gains_its_identity`) |
| hand-copied duplicate files, unreadable files | newest copy used / left alone, never deleted |

The same scenario (open "Space Run", rename it, copy it) also ran against the **real file system** with the real `StdFile` writer; the
Python reader, written independently, read both files as intact: one file with the new name (from a Meta chunk), one with the first
file's id as its parent.

**A crash loses at most the autosave interval** (`test_stack.cpp`, property tests with a manual clock and a fake editor that edits
for minutes): for random crash instants, with the autosave interval at 1 s, 2.5 s, 5 s and 20 s, a process crash and a power cut
(durable autosave), 40 + 40 + 36 + 30 cases:
the events found in the file afterwards are an **exact prefix** of the events the same session produces without the crash, and
they include **every event the pipeline appended more than `interval + 2 ms` before the crash**; the next session closes the cut-off
one as `Recovered`, continues the same file, and the result replays to the same level the editor has
(`stack_a_crash_then_the_next_session_replays_to_the_editor`). Without the durable autosave, a process crash has the same bound
and a power cut still leaves a valid file with every earlier session intact. Also covered: torn half chunks at the end of the file,
repeated crashes in a row, autosave cadence (about one flush per interval while editing, none when nothing changed), the durable
mode syncing to the device and the plain mode not.

**Retention:** age rule, size rule (recordings of vanished levels first, then oldest), `minKeep`, the active recording never deleted,
unreadable files and other files never deleted, a file that cannot be deleted does not stop the others, everything off when
disabled (`retention_*` tests in `test_basics` and `test_session_store`).

**Mutation checks:** I removed each of these from the code in turn and confirmed that some test fails: the autosave, the recovery of
a cut-off session, the rename / copy decision (inverted), the identity update at a save.

**Test results** (all suites: Phase 0, Phase 1 format 80, Phase 2 recorder 104, Phase 3 storage 96, all warning-clean with
`-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow`):

| Build | Phase 1 format | Phase 2 recorder | Phase 3 storage |
|---|---|---|---|
| plain, C++23, `-O1` | 80 / 0 failed | 104 / 0 failed | 96 / 0 failed |
| C++20 (the `std::expected` shim) | 80 / 0 failed | 104 / 0 failed | 96 / 0 failed |
| AddressSanitizer + UBSan | 80 / 0 failed | 104 / 0 failed | 96 / 0 failed |
| ThreadSanitizer (threaded suites only) | not run (single-threaded) | 104 / 0 failed, no race reported | 96 / 0 failed, no race reported |

(The Phase 0 planning tests also pass in the first three builds.) Every row was run by `tests/build_tests.sh <mode>`.

Cost of opening a session (benchmark, in-memory folder, so **without** disk time; run on the build machine, which is not yours): a 50,000-object
level among 100 recordings: new recording 2 ms, continuing a recording 1 ms; the sketch of 50,000 objects 0.8 ms; a folder of 300
recordings (58 MB) is scanned in 6 ms the first time and 0.4 ms afterwards. All on the writer thread.

## 3. Open problems and assumptions

**Known (I have seen it in the bindings or in the tests):**
* The 2.2091 bindings have **no creation date** for a level, so the creation stamp is always empty and never takes part in matching.
* `GJGameLevel::m_autoBackupID` is documented only as "k126, also editor level id api is out of a job now". I use it as an optional
  per-level id because it is the only per-level id the bindings show; every rule works without it.
* Two levels with the same name, no usable id and 20% or more objects in common cannot be told apart; they share a recording.
* Two game processes at once are not guarded (no inter-process file lock).
* The bound "at most the autosave interval" is counted from the moment the pipeline appends an event. The recorder holds an action
  back until the editor settles (250 ms, and up to 1 s for popup-driven detection), so the real worst case is the interval plus
  that latency. Without the durable autosave a **power cut** is not bounded by the mod (a process crash is).
* The size limit is checked when a session opens, not while it runs; one recording is never trimmed (a log warning above 1 GB).
* The storage settings are constants (`StoragePolicy`) until Phase 7 puts them in the mod settings.

**Only suspected (cannot be known without the game):**
* That `m_autoBackupID` is set for every level, is stable from one session to the next and differs for a copy. If it is not stable, the
  cost is a new recording (with a parent) at every open: the history is split, never mixed. Quick test in game: open a level,
  close it, open it again, and read the `recording file ...` log line: `continues` is right, `new recording` is the symptom.
* That the open level is the same object as its entry in `LocalLevelManager::m_localLevels` (I skip it by pointer). If it is not,
  its own id would look "shared" and a rename would look like a copy (safe, split history). The log line at the start reports how many
  ids were cleared as shared; a level list with unique ids should report 0.
* That the game's own "clone" renames the copy or gives it another id. If it keeps name and id and the objects, the matching sees
  the same level (and continues the original's recording).
* How long `FlushFileBuffers` takes on your drive (every 5 s while you edit, writer thread only).

## 4. Deliberately left out

* Any UI: recordings list, rename / delete / merge by hand, the settings page (Phases 6 and 7).
* Merging two recordings, splitting one, exporting; anything that rewrites a recording (the format is append-only).
* Cosmetic events (off by default; their types exist since Phase 1, recording them is the later cinematic feature).
* Compressing or thinning old recordings, per-level limits, cloud sync or any network use.
* Reading the level's own save data for identity (the rules only use what the game's level object says).
