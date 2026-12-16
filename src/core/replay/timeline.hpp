// Pure logic: the shape of a recording over time, gathered in ONE pass over its events: where each session sits when the
// sessions are laid end to end ("recording time", rt), where the bookmarks are, where nothing happened (gaps) and how
// busy each stretch was (density). The pass can be run on a worker thread, and it is incremental, so a live recording
// that is still growing is handled by feeding the new events as they arrive. No GD headers.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "core/gdtl/model.hpp"

namespace ltl::replay {

using gdtl::TimeMs;

inline constexpr std::uint64_t kBinMs = 500;      // resolution of the density profile
inline constexpr std::uint64_t kMinGapMs = 500;   // the shortest gap the profile keeps (so idle thresholds from 500 ms up work)

struct SessionSpan {
	std::uint32_t ordinal = 0;           // the session's number in the file
	std::uint64_t rtStart = 0;           // where it starts on the recording timeline
	std::uint64_t duration = 0;          // time of the last thing seen in it (a live session grows)
	std::int64_t wallStartUnixMs = 0;
	std::uint32_t recordingFlags = 0;
	bool complete = false;               // it has a SessionEnd
	std::uint32_t endReason = 0;
	std::uint64_t events = 0;
	std::uint64_t rtEnd() const { return rtStart + duration; }
};

struct Mark {
	std::uint64_t rt = 0;
	std::uint32_t session = 0;           // index into Timeline::sessions
	std::string label;
	bool operator==(const Mark&) const = default;
};

struct Gap {
	std::uint64_t rt0 = 0, rt1 = 0;      // an interval of one session without activity, rt1 - rt0 >= kMinGapMs
	std::uint64_t length() const { return rt1 - rt0; }
	bool operator==(const Gap&) const = default;
};

struct Timeline {
	std::vector<SessionSpan> sessions;
	std::vector<Mark> bookmarks;
	std::vector<Gap> gaps;                      // sorted, disjoint, never across a session boundary
	std::vector<std::uint16_t> density;         // activity events per kBinMs bin of recording time (saturating)
	std::uint64_t activityEvents = 0;

	std::uint64_t total() const { return sessions.empty() ? 0 : sessions.back().rtEnd(); }
	// Index of the session that contains `rt` (the later one at a boundary); the last session for rt >= total.
	std::size_t sessionAt(std::uint64_t rt) const;
};

// An event is "activity" when it changes the level or is the user's own act (not a marker, not an unknown event).
bool isActivity(const gdtl::EventPayload& p);

class TimelineBuilder {
public:
	void beginSession(std::uint32_t ordinal, std::int64_t wallStartUnixMs, std::uint32_t recordingFlags);
	// t = time inside the open session. Events must come in file order (t non-decreasing).
	void event(TimeMs t, const gdtl::EventPayload& p);
	// A keyframe also extends the session's duration (the index counts it, so the two agree).
	void keyframeTime(TimeMs t);
	void endSession(bool complete, std::uint32_t endReason);

	// The timeline so far. The open session's trailing quiet stretch counts as a gap (when long enough).
	Timeline view() const;
	std::size_t sessionCount() const { return tl_.sessions.size(); }

private:
	void closeGap(TimeMs upTo);

	Timeline tl_;
	bool open_ = false;
	std::uint64_t lastActivity_ = 0;   // t of the last activity event of the open session (0 = session start)
};

} // namespace ltl::replay
