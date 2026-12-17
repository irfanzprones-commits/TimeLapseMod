// Pure logic: the messages the editor-thread Recorder sends to the writer-thread Pipeline.
// No GD headers. Everything in a message is plain data (no pointers into the game), so a message can
// sit in the queue for as long as the disk needs without touching anything the game owns.
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>
#include "core/gdtl/model.hpp"
#include "core/level_info.hpp"
#include "core/rec/live_tap.hpp"

namespace ltl::rec {

// An opaque handle for a game object: the pointer value, never dereferenced by pure logic.
using Handle = std::uintptr_t;

// What the recorder says about the session it starts (becomes the SessionStart event).
struct SessionParams {
	std::int64_t wallClockUnixMs = 0;
	std::int32_t utcOffsetMinutes = 0;
	std::uint32_t gdVersion = 0;
	std::string modVersion;
	std::uint32_t recordingFlags = 0;
	std::uint32_t cosmeticSampleMs = 0;
	// What the storage layer needs to find (or create) the level's recording: the level as the game describes it
	// and the other levels that exist right now (to tell a rename from a copy). Plain text copied on the editor
	// thread; it is not written as an event.
	LevelInfo level;
	std::vector<LevelInfo> otherLevels;
};

namespace msg {

// First message of a session. `initial` is every object (rids already assigned) and the level header
// as the editor has them at `at`; it becomes the SessionStart keyframe and the pipeline's shadow state.
struct BeginSession {
	std::uint64_t at = 0;  // steady clock ms; session time 0
	SessionParams params;
	gdtl::Snapshot initial;
};

struct Observed {
	gdtl::ObjectRecord record;  // the object as the editor holds it now (record.rid is the recording id)
	gdtl::CreateOrigin origin = gdtl::CreateOrigin::Placed;  // only used when the object is new to the pipeline
};

// "These objects may have changed": the pipeline diffs them against its shadow state and writes the
// events (created / deleted / transformed / property changed / level settings) that explain the difference.
struct Edit {
	std::uint64_t at = 0;
	std::uint64_t action = 0;  // user-action id shared by every message of one action (0 = none)
	std::uint32_t undoSteps = 0, redoSteps = 0;  // markers written first
	std::vector<Observed> observed;
	std::vector<gdtl::ObjectId> gone;            // objects the editor no longer has
	// Complete membership, sent only after the recorder lost a message (resync): every shadow object that
	// is not listed here is removed. Normally empty / absent.
	std::optional<std::vector<gdtl::ObjectId>> present;
	std::optional<std::vector<gdtl::SettingEntry>> settings;  // the complete level header as the editor has it now
	bool thorough = false;  // the batch comes from an all-object pass (statistics: repairs the hooks did not catch)
};

struct Pause {
	std::uint64_t at = 0;
	std::int64_t wallClockUnixMs = 0;
	gdtl::PauseReason reason = gdtl::PauseReason::Manual;
};

struct Resume {
	std::uint64_t at = 0;
	std::int64_t wallClockUnixMs = 0;
};

struct Bookmark {
	std::uint64_t at = 0;
	std::string label;
};

// Write a keyframe from the shadow state now (editor save, resume), optionally flushing the file.
struct KeyframeNow {
	std::uint64_t at = 0;
	gdtl::KeyframeReason reason = gdtl::KeyframeReason::Manual;
	bool flush = false;
	std::optional<LevelInfo> level;  // EditorSave only: the level as it was just saved (its name may have changed)
};

// Final keyframe, SessionEnd event, index + footer; the file is complete afterwards.
struct EndSession {
	std::uint64_t at = 0;
	std::int64_t wallClockUnixMs = 0;
	gdtl::SessionEndReason reason = gdtl::SessionEndReason::Unknown;
};

// A viewer wants to watch the recording live (Phase 4): the pipeline flushes what it has written, hands the tap the
// current state and from then on tells it about everything it writes. Detach stops that. Both are free control messages.
// One tap is attached at a time: attaching another one replaces (and ends) the first.
struct AttachTap {
	std::shared_ptr<ILiveTap> tap;
};
struct DetachTap {
	// When set, only that tap is let go. A viewer that closes after a newer one has attached (the old editor's viewer is
	// destroyed late) must not take the newer viewer's tap with it. Null: whatever tap is attached.
	const ILiveTap* only = nullptr;
};

} // namespace msg

using Message = std::variant<msg::BeginSession, msg::Edit, msg::Pause, msg::Resume, msg::Bookmark, msg::KeyframeNow, msg::EndSession,
	msg::AttachTap, msg::DetachTap>;

// How much queue budget a message uses (about "objects it carries"); control messages are free.
inline std::size_t weightOf(const Message& m) {
	return std::visit(
		[](const auto& x) -> std::size_t {
			using T = std::decay_t<decltype(x)>;
			if constexpr (std::is_same_v<T, msg::BeginSession>) return x.initial.objects.size();
			else if constexpr (std::is_same_v<T, msg::Edit>) return x.observed.size() + x.gone.size() + (x.present ? x.present->size() : 0);
			else return 0;
		},
		m);
}

// Where the recorder sends messages. push() never blocks. A message flagged `droppable` may be refused
// (returns false) when the receiver is overloaded; the recorder then resynchronises with a full pass.
class IMessageSink {
public:
	virtual ~IMessageSink() = default;
	virtual bool push(Message&& m, bool droppable) = 0;
	// false once the receiver has given up (for example the disk failed): the recorder then stops capturing.
	virtual bool healthy() const { return true; }
};

} // namespace ltl::rec
