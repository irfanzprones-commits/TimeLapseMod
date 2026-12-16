#include "core/replay/source.hpp"

#include <algorithm>

namespace ltl::replay {

using namespace gdtl;

namespace {
constexpr std::size_t kEventCacheSlots = 6;
constexpr std::size_t kKeyframeCacheSlots = 3;
}

Result<std::shared_ptr<FileSession>> FileSession::open(std::shared_ptr<const Reader> reader, std::uint32_t ordinal, std::uint64_t limitEvents) {
	if (!reader) return fail(ErrorCode::InvalidArgument, "no reader");
	const Index& idx = reader->index();
	if (ordinal >= idx.sessions.size()) return fail(ErrorCode::InvalidArgument, "the recording has no session " + std::to_string(ordinal));
	const SessionInfo& info = idx.sessions[ordinal];

	std::shared_ptr<FileSession> s(new FileSession());
	s->reader_ = reader;
	s->header_ = SessionHeader{ordinal, info.wallStartUnixMs, info.recordingFlags};

	// the session's chunks, in file order; event indices are counted from the session's first event
	bool haveFirst = false;
	std::uint64_t firstSeq = 0, total = 0;
	struct RawKf { std::size_t chunk; TimeMs t; std::uint64_t seq; };
	std::vector<RawKf> rawKf;
	for (std::size_t i = 0; i < idx.chunks.size(); ++i) {
		const ChunkInfo& c = idx.chunks[i];
		if (c.h.session != ordinal) continue;
		if (c.is(ChunkType::Events)) {
			if (!haveFirst) {
				haveFirst = true;
				firstSeq = c.h.firstSeq;
			}
			if (c.h.firstSeq < firstSeq || c.h.firstSeq - firstSeq != total) return fail(ErrorCode::Corrupt, "the event chunks of session " + std::to_string(ordinal) + " are not contiguous");
			s->chunks_.push_back(EventChunk{i, total, c.h.count});
			total += c.h.count;
		} else if (c.is(ChunkType::Keyframe)) {
			rawKf.push_back(RawKf{i, c.h.tStart, c.h.firstSeq});
		}
	}
	const std::uint64_t limit = (std::min)(total, limitEvents);
	s->eventCount_ = limit;
	for (const RawKf& k : rawKf) {
		const std::uint64_t at = haveFirst && k.seq >= firstSeq ? k.seq - firstSeq : 0;
		if (at > limit) break;
		s->keyframes_.push_back(KeyframeChunk{k.chunk, KeyframeInfo{k.t, at, KeyframeReason::Manual, false}});
	}
	s->complete_ = info.hasEnd && limit >= total;
	s->duration_ = info.durationMs;
	if (limit < total) {
		// cut short: the session lasts until its last event that is still in
		s->duration_ = 0;
		if (limit > 0) {
			std::vector<Event> last;
			LTL_TRY(s->readEvents(limit - 1, 1, last));
			if (!last.empty()) s->duration_ = last.back().t;
		}
		for (const KeyframeChunk& k : s->keyframes_) s->duration_ = (std::max)(s->duration_, k.info.t);
	}
	// the first keyframe says whether the session has a start keyframe (a replay of a later session begins by loading it)
	// (only the reason is read: a session of a 50,000-object level would otherwise decode its whole start keyframe just to be opened)
	if (!s->keyframes_.empty()) {
		LTL_ASSIGN(const KeyframeReason reason, reader->readKeyframeReason(s->keyframes_.front().chunk));
		s->keyframes_.front().info.reason = reason;
		s->keyframes_.front().info.reasonKnown = true;
	}
	return s;
}

Result<std::shared_ptr<const std::vector<Event>>> FileSession::chunkEvents(std::size_t slot) {
	const std::size_t chunk = chunks_[slot].chunk;
	for (std::size_t i = 0; i < eventCache_.size(); ++i) {
		if (eventCache_[i].first == chunk) {
			auto hit = eventCache_[i];
			eventCache_.erase(eventCache_.begin() + static_cast<std::ptrdiff_t>(i));
			eventCache_.push_back(hit);
			return hit.second;
		}
	}
	LTL_ASSIGN(std::vector<Event> events, reader_->readEvents(chunk, false));
	auto shared = std::make_shared<const std::vector<Event>>(std::move(events));
	eventCache_.emplace_back(chunk, shared);
	if (eventCache_.size() > kEventCacheSlots) eventCache_.erase(eventCache_.begin());
	return shared;
}

Result<void> FileSession::readEvents(std::uint64_t first, std::uint64_t count, std::vector<Event>& out) {
	const std::uint64_t end = rangeEnd(first, count, eventCount_);
	std::uint64_t at = first;
	while (at < end) {
		const auto it = std::upper_bound(chunks_.begin(), chunks_.end(), at, [](std::uint64_t v, const EventChunk& c) { return v < c.first; });
		if (it == chunks_.begin()) return fail(ErrorCode::Corrupt, "event index before the first chunk");
		const std::size_t slot = static_cast<std::size_t>(it - chunks_.begin()) - 1;
		LTL_ASSIGN(auto events, chunkEvents(slot));
		const std::uint64_t base = chunks_[slot].first;
		if (events->size() != chunks_[slot].count) return fail(ErrorCode::Corrupt, "an event chunk holds a different number of events than its header says");
		const std::uint64_t upTo = (std::min)(end, base + events->size());
		for (std::uint64_t i = at; i < upTo; ++i) out.push_back((*events)[static_cast<std::size_t>(i - base)]);
		at = upTo;
	}
	return {};
}

Result<std::shared_ptr<const Snapshot>> FileSession::loadKeyframe(std::size_t i) {
	if (i >= keyframes_.size()) return fail(ErrorCode::InvalidArgument, "no such keyframe");
	const std::size_t chunk = keyframes_[i].chunk;
	for (std::size_t k = 0; k < keyframeCache_.size(); ++k) {
		if (keyframeCache_[k].first == chunk) {
			auto hit = keyframeCache_[k];
			keyframeCache_.erase(keyframeCache_.begin() + static_cast<std::ptrdiff_t>(k));
			keyframeCache_.push_back(hit);
			return hit.second;
		}
	}
	LTL_ASSIGN(Keyframe kf, reader_->readKeyframe(chunk));
	auto shared = std::make_shared<const Snapshot>(std::move(kf.snapshot));
	keyframeCache_.emplace_back(chunk, shared);
	if (keyframeCache_.size() > kKeyframeCacheSlots) keyframeCache_.erase(keyframeCache_.begin());
	return shared;
}

Result<std::vector<std::shared_ptr<ISessionData>>> openFileSessions(std::shared_ptr<const Reader> reader) {
	if (!reader) return fail(ErrorCode::InvalidArgument, "no reader");
	std::vector<std::shared_ptr<ISessionData>> out;
	for (std::uint32_t i = 0; i < reader->index().sessions.size(); ++i) {
		LTL_ASSIGN(auto s, FileSession::open(reader, i));
		out.push_back(std::move(s));
	}
	return out;
}

// ---------------------------------------------------------------------------------------------

JoinedSession::JoinedSession(std::shared_ptr<ISessionData> head, std::shared_ptr<ISessionData> tail)
	: head_(std::move(head)), tail_(std::move(tail)), split_(head_->eventCount()) {
	rebuildKeyframes();
}

void JoinedSession::rebuildKeyframes() {
	keyframes_.clear();
	for (std::size_t i = 0; i < head_->keyframeCount(); ++i)
		if (head_->keyframe(i).eventIndex <= split_) keyframes_.push_back(Ref{false, i});
	for (std::size_t i = 0; i < tail_->keyframeCount(); ++i)
		if (tail_->keyframe(i).eventIndex >= split_) keyframes_.push_back(Ref{true, i});
	tailKeyframesSeen_ = tail_->keyframeCount();
}

std::uint64_t JoinedSession::eventCount() const { return (std::max)(split_, tail_->eventCount()); }
TimeMs JoinedSession::duration() const { return (std::max)(head_->duration(), tail_->duration()); }

KeyframeInfo JoinedSession::keyframe(std::size_t i) const {
	const Ref r = keyframes_[i];
	return r.inTail ? tail_->keyframe(r.index) : head_->keyframe(r.index);
}

Result<std::shared_ptr<const Snapshot>> JoinedSession::loadKeyframe(std::size_t i) {
	if (i >= keyframes_.size()) return fail(ErrorCode::InvalidArgument, "no such keyframe");
	const Ref r = keyframes_[i];
	return r.inTail ? tail_->loadKeyframe(r.index) : head_->loadKeyframe(r.index);
}

Result<void> JoinedSession::readEvents(std::uint64_t first, std::uint64_t count, std::vector<Event>& out) {
	const std::uint64_t end = rangeEnd(first, count, eventCount());
	if (first < split_) {
		const std::uint64_t upTo = (std::min)(end, split_);
		LTL_TRY(head_->readEvents(first, upTo - first, out));
		first = upTo;
	}
	if (first < end) LTL_TRY(tail_->readEvents(first, end - first, out));
	return {};
}

bool JoinedSession::refresh() {
	const bool grew = tail_->refresh();
	if (tail_->keyframeCount() != tailKeyframesSeen_) rebuildKeyframes();
	return grew;
}

} // namespace ltl::replay
