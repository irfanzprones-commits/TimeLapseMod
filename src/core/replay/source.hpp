// Pure logic: where the replay engine reads a session from. One ISessionData is ONE session of a recording: random access
// to its events and its keyframes, by the session's own event index. Implementations:
//   * FileSession   - a session of a .gdtl file (gdtl::Reader), decoded chunk by chunk on demand
//   * LiveSession   - the session that is being recorded right now, fed by the recorder (live.hpp)
//   * JoinedSession - the flushed start of a session (from the file) followed by its live continuation
// The engine never needs the whole recording in memory: it asks for a few hundred events at a time. No GD headers.
#pragma once
#include <cstdint>
#include <memory>
#include <vector>
#include "core/gdtl/model.hpp"
#include "core/gdtl/reader.hpp"
#include "core/result.hpp"

namespace ltl::replay {

using gdtl::TimeMs;

// The end of the range [first, first + count) cut to `limit` events, without wrapping around when `count` means "everything".
// An empty range gives `first` (or more), so a loop "while (at < end)" does nothing.
inline std::uint64_t rangeEnd(std::uint64_t first, std::uint64_t count, std::uint64_t limit) {
	if (first >= limit) return first;
	return count >= limit - first ? limit : first + count;
}

struct SessionHeader {
	std::uint32_t ordinal = 0;
	std::int64_t wallStartUnixMs = 0;
	std::uint32_t recordingFlags = 0;
};

struct KeyframeInfo {
	TimeMs t = 0;
	std::uint64_t eventIndex = 0;  // events of THIS session written before the keyframe: it reflects exactly events [0, eventIndex)
	gdtl::KeyframeReason reason = gdtl::KeyframeReason::Manual;
	bool reasonKnown = false;      // only the first keyframe of a file session has its reason read (it tells whether the session has a start keyframe)
};

// A session's data. NOT thread-safe unless an implementation says so (LiveSession is): use one from one thread at a time.
class ISessionData {
public:
	virtual ~ISessionData() = default;
	virtual SessionHeader header() const = 0;
	virtual std::uint64_t eventCount() const = 0;       // a live session grows
	virtual TimeMs duration() const = 0;                // the largest time in the session (events and keyframes)
	virtual bool complete() const = 0;                  // the session has ended: nothing will be added
	// Appends events [first, first + count) (clipped to eventCount()) to `out`. An error means the data cannot be read.
	virtual Result<void> readEvents(std::uint64_t first, std::uint64_t count, std::vector<gdtl::Event>& out) = 0;
	virtual std::size_t keyframeCount() const = 0;      // sorted by eventIndex (and time)
	virtual KeyframeInfo keyframe(std::size_t i) const = 0;
	virtual Result<std::shared_ptr<const gdtl::Snapshot>> loadKeyframe(std::size_t i) = 0;
	// Takes in whatever has arrived since the last call. Returns true if the session grew.
	virtual bool refresh() { return false; }
};

class FileSession final : public ISessionData {
public:
	// `limitEvents`: the session is cut after this many events (a file that is still being written: only what was flushed
	// when the viewer attached counts; the rest comes live).
	static Result<std::shared_ptr<FileSession>> open(std::shared_ptr<const gdtl::Reader> reader, std::uint32_t ordinal,
		std::uint64_t limitEvents = UINT64_MAX);

	SessionHeader header() const override { return header_; }
	std::uint64_t eventCount() const override { return eventCount_; }
	TimeMs duration() const override { return duration_; }
	bool complete() const override { return complete_; }
	Result<void> readEvents(std::uint64_t first, std::uint64_t count, std::vector<gdtl::Event>& out) override;
	std::size_t keyframeCount() const override { return keyframes_.size(); }
	KeyframeInfo keyframe(std::size_t i) const override { return keyframes_[i].info; }
	Result<std::shared_ptr<const gdtl::Snapshot>> loadKeyframe(std::size_t i) override;

private:
	struct EventChunk {
		std::size_t chunk = 0;
		std::uint64_t first = 0;   // session-local index of the chunk's first event
		std::uint32_t count = 0;
	};
	struct KeyframeChunk {
		std::size_t chunk = 0;
		KeyframeInfo info;
	};
	FileSession() = default;
	Result<std::shared_ptr<const std::vector<gdtl::Event>>> chunkEvents(std::size_t slot);

	std::shared_ptr<const gdtl::Reader> reader_;
	SessionHeader header_;
	std::vector<EventChunk> chunks_;
	std::vector<KeyframeChunk> keyframes_;
	std::uint64_t eventCount_ = 0;
	TimeMs duration_ = 0;
	bool complete_ = false;

	// small caches: scrubbing and playing re-read the same chunks and keyframes
	std::vector<std::pair<std::size_t, std::shared_ptr<const std::vector<gdtl::Event>>>> eventCache_;
	std::vector<std::pair<std::size_t, std::shared_ptr<const gdtl::Snapshot>>> keyframeCache_;
};

// Every session of a file, in order.
Result<std::vector<std::shared_ptr<ISessionData>>> openFileSessions(std::shared_ptr<const gdtl::Reader> reader);

// `head` holds events [0, n) of a session and `tail` the events from n on (tail uses the session's own event indices, so
// its first event has index n). Keyframes of both are offered.
class JoinedSession final : public ISessionData {
public:
	JoinedSession(std::shared_ptr<ISessionData> head, std::shared_ptr<ISessionData> tail);

	SessionHeader header() const override { return head_->header(); }
	std::uint64_t eventCount() const override;
	TimeMs duration() const override;
	bool complete() const override { return tail_->complete(); }
	Result<void> readEvents(std::uint64_t first, std::uint64_t count, std::vector<gdtl::Event>& out) override;
	std::size_t keyframeCount() const override { return keyframes_.size(); }
	KeyframeInfo keyframe(std::size_t i) const override;
	Result<std::shared_ptr<const gdtl::Snapshot>> loadKeyframe(std::size_t i) override;
	bool refresh() override;

private:
	void rebuildKeyframes();

	std::shared_ptr<ISessionData> head_, tail_;
	std::uint64_t split_ = 0;  // head_->eventCount() (fixed when joined)
	struct Ref { bool inTail = false; std::size_t index = 0; };
	std::vector<Ref> keyframes_;
	std::size_t tailKeyframesSeen_ = 0;
};

} // namespace ltl::replay
