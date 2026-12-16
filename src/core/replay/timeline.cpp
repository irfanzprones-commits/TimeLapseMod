#include "core/replay/timeline.hpp"

#include <algorithm>
#include <limits>

namespace ltl::replay {

bool isActivity(const gdtl::EventPayload& p) {
	using namespace gdtl;
	return !(std::holds_alternative<SessionStart>(p) || std::holds_alternative<SessionEnd>(p) || std::holds_alternative<RecordingPaused>(p) ||
		std::holds_alternative<RecordingResumed>(p) || std::holds_alternative<Bookmark>(p) || std::holds_alternative<UndoApplied>(p) ||
		std::holds_alternative<RedoApplied>(p) || std::holds_alternative<UnknownEvent>(p));
}

std::size_t Timeline::sessionAt(std::uint64_t rt) const {
	if (sessions.empty()) return 0;
	const auto it = std::upper_bound(sessions.begin(), sessions.end(), rt, [](std::uint64_t v, const SessionSpan& s) { return v < s.rtStart; });
	return it == sessions.begin() ? 0 : static_cast<std::size_t>(it - sessions.begin()) - 1;
}

void TimelineBuilder::beginSession(std::uint32_t ordinal, std::int64_t wallStartUnixMs, std::uint32_t recordingFlags) {
	if (open_) endSession(false, 0);  // defensive: a session that was never ended
	SessionSpan s;
	s.ordinal = ordinal;
	s.rtStart = tl_.total();
	s.wallStartUnixMs = wallStartUnixMs;
	s.recordingFlags = recordingFlags;
	tl_.sessions.push_back(s);
	open_ = true;
	lastActivity_ = 0;
}

void TimelineBuilder::closeGap(TimeMs upTo) {
	if (upTo > lastActivity_ && upTo - lastActivity_ >= kMinGapMs) {
		const std::uint64_t base = tl_.sessions.back().rtStart;
		tl_.gaps.push_back(Gap{base + lastActivity_, base + upTo});
	}
}

void TimelineBuilder::event(TimeMs t, const gdtl::EventPayload& p) {
	if (!open_) return;
	SessionSpan& s = tl_.sessions.back();
	++s.events;
	s.duration = (std::max)(s.duration, t);
	if (const auto* start = std::get_if<gdtl::SessionStart>(&p)) {
		s.wallStartUnixMs = start->wallClockUnixMs;
		s.recordingFlags = start->recordingFlags;
	} else if (const auto* end = std::get_if<gdtl::SessionEnd>(&p)) {
		s.complete = true;
		s.endReason = static_cast<std::uint32_t>(end->reason);
	} else if (const auto* bm = std::get_if<gdtl::Bookmark>(&p)) {
		tl_.bookmarks.push_back(Mark{s.rtStart + t, static_cast<std::uint32_t>(tl_.sessions.size() - 1), bm->label});
	}
	if (isActivity(p)) {
		closeGap(t);
		lastActivity_ = (std::max)(lastActivity_, static_cast<std::uint64_t>(t));
		++tl_.activityEvents;
		const std::size_t bin = static_cast<std::size_t>((s.rtStart + t) / kBinMs);
		if (tl_.density.size() <= bin) tl_.density.resize(bin + 1, 0);
		if (tl_.density[bin] != (std::numeric_limits<std::uint16_t>::max)()) ++tl_.density[bin];
	}
}

void TimelineBuilder::keyframeTime(TimeMs t) {
	if (!open_) return;
	SessionSpan& s = tl_.sessions.back();
	s.duration = (std::max)(s.duration, t);
}

void TimelineBuilder::endSession(bool complete, std::uint32_t endReason) {
	if (!open_) return;
	SessionSpan& s = tl_.sessions.back();
	closeGap(s.duration);
	if (complete) s.complete = true;
	if (endReason != 0) s.endReason = endReason;
	open_ = false;
}

Timeline TimelineBuilder::view() const {
	Timeline copy = tl_;
	if (open_) {
		const SessionSpan& s = copy.sessions.back();
		if (s.duration > lastActivity_ && s.duration - lastActivity_ >= kMinGapMs) copy.gaps.push_back(Gap{s.rtStart + lastActivity_, s.rtStart + s.duration});
	}
	return copy;
}

} // namespace ltl::replay
