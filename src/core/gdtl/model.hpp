// Pure logic: the in-memory event model of a Level Timelapse recording. No GD headers.
// Wire formats are in codec.cpp and docs/gdtl-format.md. Rules for evolving this model are in the
// spec ("Compatibility"): new event types are always added with NEW type ids (old readers skip
// them); existing payloads only ever grow by appending fields.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>
#include "core/bytes.hpp"

namespace ltl::gdtl {

// Milliseconds since the START OF THE SESSION the event belongs to (steady clock; design sec. 6.6).
using TimeMs = std::uint64_t;
// The mod's own recording object id (design sec. 6.3): monotonically increasing, never reused, 0 = invalid.
using ObjectId = std::uint64_t;

// ---------------------------------------------------------------------------------------------
// Objects
// ---------------------------------------------------------------------------------------------

// Generic object property (anything that is not a first-class ObjectRecord field: groups, HSV,
// trigger settings, editor layer, modded properties...). `key` is opaque to this library; the
// recorder uses GD's save-string property keys. monostate = "removed / back to default" and is
// only meaningful inside ObjectsPropertyChanged.
using PropValue = std::variant<std::monostate, std::int64_t, float, std::string, std::vector<std::int64_t>>;
struct Prop {
	std::uint32_t key = 0;
	PropValue value;
};

namespace obj_flag {
inline constexpr std::uint32_t kFlipX = 1u << 0;
inline constexpr std::uint32_t kFlipY = 1u << 1;
// bits 2..31: reserved for the recorder (kept verbatim)
} // namespace obj_flag

// Columns of an object table. Creation events and keyframes carry whatever columns are needed to
// represent the objects exactly (absent column = default value); ObjectsTransformed /
// ObjectsPropertyChanged carry exactly the columns that the user action changed.
namespace col {
inline constexpr std::uint32_t kKey = 1u << 0;
inline constexpr std::uint32_t kX = 1u << 1;
inline constexpr std::uint32_t kY = 1u << 2;
inline constexpr std::uint32_t kRotation = 1u << 3;
inline constexpr std::uint32_t kScaleX = 1u << 4;
inline constexpr std::uint32_t kScaleY = 1u << 5;
inline constexpr std::uint32_t kFlags = 1u << 6;
inline constexpr std::uint32_t kZLayer = 1u << 7;
inline constexpr std::uint32_t kZOrder = 1u << 8;
inline constexpr std::uint32_t kColorBase = 1u << 9;
inline constexpr std::uint32_t kColorDetail = 1u << 10;
inline constexpr std::uint32_t kProps = 1u << 11;
inline constexpr std::uint32_t kAll = (1u << 12) - 1;
inline constexpr std::uint32_t kTransform = kX | kY | kRotation | kScaleX | kScaleY | kFlags;
inline constexpr std::uint32_t kProperty = kKey | kZLayer | kZOrder | kColorBase | kColorDetail | kProps;
} // namespace col

struct ObjectRecord {
	ObjectId rid = 0;
	std::uint32_t key = 0;            // GD object type id
	float x = 0, y = 0;               // level coordinates
	float rotation = 0;               // degrees
	float scaleX = 1, scaleY = 1;
	std::uint32_t flags = 0;          // obj_flag::*
	std::int32_t zLayer = 0, zOrder = 0;
	std::uint32_t colorBase = 0;      // colour channel ids, 0 = the object's default
	std::uint32_t colorDetail = 0;
	std::vector<Prop> props;
};

struct SettingEntry {  // level header setting: GD stores them as string key / string value
	std::string key;
	std::string value;     // ignored (not stored) when `removed`
	bool removed = false;  // LevelSettingsChanged only: the key was removed / reset
};

// ---------------------------------------------------------------------------------------------
// Event type ids (the numbers are part of the file format and never change)
// ---------------------------------------------------------------------------------------------
namespace evt {
inline constexpr std::uint64_t kSessionStart = 1;
inline constexpr std::uint64_t kSessionEnd = 2;
inline constexpr std::uint64_t kRecordingPaused = 3;
inline constexpr std::uint64_t kRecordingResumed = 4;
inline constexpr std::uint64_t kBookmark = 5;
inline constexpr std::uint64_t kObjectsCreated = 16;
inline constexpr std::uint64_t kObjectsDeleted = 17;
inline constexpr std::uint64_t kObjectsTransformed = 18;
inline constexpr std::uint64_t kObjectsPropertyChanged = 19;
inline constexpr std::uint64_t kLevelSettingsChanged = 20;
inline constexpr std::uint64_t kUndoApplied = 21;
inline constexpr std::uint64_t kRedoApplied = 22;
// 64..127: cosmetic events (off by default, enabled by Cinematic Recording Mode)
inline constexpr std::uint64_t kCosmeticFirst = 64;
inline constexpr std::uint64_t kCosmeticLast = 127;
inline constexpr std::uint64_t kCameraMoved = 64;
inline constexpr std::uint64_t kSelectionChanged = 65;
inline constexpr std::uint64_t kCursorMoved = 66;
inline constexpr std::uint64_t kMouseClick = 67;
inline constexpr std::uint64_t kLayerChanged = 68;
// 128 and up: reserved for future event types
} // namespace evt

inline constexpr bool isCosmeticType(std::uint64_t type) {
	return type >= evt::kCosmeticFirst && type <= evt::kCosmeticLast;
}

// ---------------------------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------------------------

// Which cosmetic channels the recorder had enabled for a session (SessionStart.recordingFlags).
namespace rec_flag {
inline constexpr std::uint32_t kCamera = 1u << 0;
inline constexpr std::uint32_t kSelection = 1u << 1;
inline constexpr std::uint32_t kCursor = 1u << 2;
inline constexpr std::uint32_t kClicks = 1u << 3;
inline constexpr std::uint32_t kLayer = 1u << 4;
inline constexpr std::uint32_t kCinematic = 1u << 8;  // Cinematic Recording Mode was on
} // namespace rec_flag

struct SessionStart {
	std::int64_t wallClockUnixMs = 0;   // real clock at the session start
	std::int32_t utcOffsetMinutes = 0;
	std::uint32_t gdVersion = 0;        // e.g. 2091 (GD 2.2091)
	std::string modVersion;
	std::uint32_t recordingFlags = 0;   // rec_flag::*
	std::uint32_t cosmeticSampleMs = 0; // minimum spacing of cosmetic samples (0 = unspecified)
};

enum class SessionEndReason : std::uint32_t {
	Unknown = 0, SavedAndExited = 1, ExitedWithoutSaving = 2, GameClosed = 3, Recovered = 4,
};
struct SessionEnd {
	std::int64_t wallClockUnixMs = 0;
	SessionEndReason reason = SessionEndReason::Unknown;
};

enum class PauseReason : std::uint32_t { Manual = 0, Idle = 1, Playtest = 2, Other = 3 };
struct RecordingPaused {
	std::int64_t wallClockUnixMs = 0;
	PauseReason reason = PauseReason::Manual;
};
struct RecordingResumed {
	std::int64_t wallClockUnixMs = 0;
};

struct Bookmark {
	std::string label;
};

enum class CreateOrigin : std::uint8_t { Placed = 0, Pasted = 1, Duplicated = 2 };  // design sec. 6.2
struct ObjectsCreated {
	CreateOrigin origin = CreateOrigin::Placed;
	std::vector<ObjectRecord> objects;  // full records, fully encoded (absent columns = defaults)
};

struct ObjectsDeleted {
	std::vector<ObjectId> ids;
};

// Final state of the affected objects after one user action. Only the columns named in `columns`
// (col::*) are meaningful; the other fields of each record are ignored (and decode as defaults).
struct ObjectsTransformed {
	std::uint32_t columns = 0;
	std::vector<ObjectRecord> objects;
};
struct ObjectsPropertyChanged {
	std::uint32_t columns = 0;
	std::vector<ObjectRecord> objects;  // props: set (value) or remove (monostate) per key
};

struct LevelSettingsChanged {
	std::vector<SettingEntry> changes;
};

// Markers only: the resulting state change is recorded as its own events (design sec. 6.2).
struct UndoApplied { std::uint32_t steps = 1; };
struct RedoApplied { std::uint32_t steps = 1; };

// ---- cosmetic events ----
struct CameraMoved {   // centre of the visible area in level coordinates, and the editor zoom (1 = 100%)
	float x = 0, y = 0, zoom = 1;
};
struct SelectionChanged {
	std::vector<ObjectId> ids;
};
struct CursorMoved {   // editor cursor in level coordinates
	float x = 0, y = 0;
};
struct MouseClick {
	float x = 0, y = 0;     // level coordinates
	std::uint8_t button = 0;  // 0 left, 1 right, 2 middle
	bool pressed = true;      // true = down, false = up
};
struct LayerChanged {
	std::int32_t editorLayer = 0;  // GD's current editor layer (-1 = all, as GD uses it)
	float gridSize = 30;
	float zoom = 1;
};

// An event this build cannot interpret: an unknown type id (written by a newer version), or a
// known type whose payload could not be decoded (`undecodable`). The payload is preserved
// byte-for-byte so tools such as trim/merge can copy it without loss. Replays ignore it.
struct UnknownEvent {
	std::uint64_t type = 0;
	Bytes payload;
	bool undecodable = false;  // set by the reader only; ignored by the writer
};

using EventPayload = std::variant<
	SessionStart, SessionEnd, RecordingPaused, RecordingResumed, Bookmark,
	ObjectsCreated, ObjectsDeleted, ObjectsTransformed, ObjectsPropertyChanged, LevelSettingsChanged,
	UndoApplied, RedoApplied,
	CameraMoved, SelectionChanged, CursorMoved, MouseClick, LayerChanged,
	UnknownEvent>;

struct Event {
	TimeMs t = 0;              // ms since the start of the session; non-decreasing within a session
	std::uint64_t action = 0;  // 0 = not part of a multi-event action; else the action id (design sec. 6.5)
	EventPayload payload;
};

std::uint64_t eventTypeId(const EventPayload& p);
const char* eventName(std::uint64_t typeId);  // "ObjectsCreated", ..., "Unknown"
bool isCosmetic(const Event& e);

// ---------------------------------------------------------------------------------------------
// Snapshots / keyframes
// ---------------------------------------------------------------------------------------------
struct CameraState { float x = 0, y = 0, zoom = 1; };

enum class KeyframeReason : std::uint8_t {
	SessionStart = 0, EditorSave = 1, Interval = 2, EventCount = 3, SessionEnd = 4, Resume = 5, Manual = 6,
};

// Everything the replay needs to continue from this point without reading earlier chunks.
struct Snapshot {
	ObjectId nextRid = 1;                 // next recording id to hand out
	std::vector<SettingEntry> settings;   // full level header (removed == false)
	std::optional<CameraState> camera;    // last camera state, if camera recording was on
	std::vector<ObjectId> selection;      // current selection, if selection recording was on
	std::vector<ObjectRecord> objects;    // every object, full records
};

struct Keyframe {
	KeyframeReason reason = KeyframeReason::Manual;
	std::uint32_t session = 0;   // from the chunk header
	TimeMs t = 0;                // from the chunk header
	std::uint64_t eventSeq = 0;  // events recorded before this keyframe (from the chunk header)
	Snapshot snapshot;
};

// Bit-exact comparison (floats compare by bit pattern, so -0.0 != +0.0 and NaN == the same NaN).
// For ObjectsTransformed / ObjectsPropertyChanged only the columns named in `columns` are compared.
bool exactlyEqual(const ObjectRecord& a, const ObjectRecord& b);
bool exactlyEqual(const ObjectRecord& a, const ObjectRecord& b, std::uint32_t columns);
bool exactlyEqual(const PropValue& a, const PropValue& b);
bool exactlyEqual(const Event& a, const Event& b);
bool exactlyEqual(const Snapshot& a, const Snapshot& b);

} // namespace ltl::gdtl
