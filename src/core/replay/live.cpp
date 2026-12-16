#include "core/replay/live.hpp"

#include <algorithm>

namespace ltl::replay {

using namespace gdtl;

std::uint64_t approxEventBytes(const Event& e) {
	constexpr std::uint64_t kBase = 96, kObject = 160;
	return std::visit([](const auto& ev) -> std::uint64_t {
		using T = std::decay_t<decltype(ev)>;
		if constexpr (std::is_same_v<T, ObjectsCreated> || std::is_same_v<T, ObjectsTransformed> || std::is_same_v<T, ObjectsPropertyChanged>)
			return kBase + kObject * ev.objects.size();
		else if constexpr (std::is_same_v<T, ObjectsDeleted> || std::is_same_v<T, SelectionChanged>)
			return kBase + 8 * ev.ids.size();
		else if constexpr (std::is_same_v<T, LevelSettingsChanged>)
			return kBase + 96 * ev.changes.size();
		else if constexpr (std::is_same_v<T, Bookmark>)
			return kBase + ev.label.size();
		else if constexpr (std::is_same_v<T, UnknownEvent>)
			return kBase + ev.payload.size();
		else
			return kBase;
	}, e.payload);
}

namespace {
std::uint64_t approxSnapshotBytes(const Snapshot& s) { return 256 + 160 * s.objects.size() + 96 * s.settings.size() + 8 * s.selection.size(); }
}

LiveHub::LiveHub(std::uint64_t maxApproxBytes) : maxBytes_(maxApproxBytes) {}

void LiveHub::onAttach(const rec::LiveAttach& a) {
	std::lock_guard<std::mutex> lock(mu_);
	attached_ = true;
	sessionKnown_ = false;
	ended_ = failed_ = overflow_ = restarted_ = complete_ = false;
	header_ = SessionHeader{};
	base_ = 0;
	events_.clear();
	keyframes_.clear();
	duration_ = 0;
	approxBytes_ = 0;
	if (!a.sessionOpen) return;  // the next session will come through onSession()
	sessionKnown_ = true;
	header_.ordinal = a.session;
	base_ = a.sessionEvents;
	duration_ = a.t;
	if (a.state) {
		keyframes_.push_back(Kf{KeyframeInfo{a.t, a.sessionEvents, KeyframeReason::Manual, true}, a.state});
		approxBytes_ += approxSnapshotBytes(*a.state);
	}
}

void LiveHub::onSession(std::uint32_t ordinal) {
	std::lock_guard<std::mutex> lock(mu_);
	if (!attached_) return;
	if (sessionKnown_) {  // a second session while attached: this hub is finished, the viewer attaches again
		restarted_ = true;
		ended_ = true;
		return;
	}
	sessionKnown_ = true;
	header_.ordinal = ordinal;
	base_ = 0;
}

void LiveHub::onEvent(const Event& e) {
	std::lock_guard<std::mutex> lock(mu_);
	if (!attached_ || !sessionKnown_ || ended_ || overflow_) return;
	const std::uint64_t add = approxEventBytes(e);
	if (approxBytes_ + add > maxBytes_) {  // what is kept never exceeds the bound; what does not fit is the overflow
		overflow_ = true;
		return;
	}
	approxBytes_ += add;
	if (const auto* start = std::get_if<SessionStart>(&e.payload)) {
		header_.wallStartUnixMs = start->wallClockUnixMs;
		header_.recordingFlags = start->recordingFlags;
	} else if (std::holds_alternative<SessionEnd>(e.payload)) {
		complete_ = true;
	}
	events_.push_back(e);
	duration_ = (std::max)(duration_, e.t);
}

void LiveHub::onKeyframe(TimeMs t, KeyframeReason reason, std::shared_ptr<const Snapshot> snapshot) {
	std::lock_guard<std::mutex> lock(mu_);
	if (!attached_ || !sessionKnown_ || ended_ || overflow_ || !snapshot) return;
	const std::uint64_t add = approxSnapshotBytes(*snapshot);
	if (approxBytes_ + add > maxBytes_) {
		overflow_ = true;
		return;
	}
	approxBytes_ += add;
	keyframes_.push_back(Kf{KeyframeInfo{t, base_ + events_.size(), reason, true}, std::move(snapshot)});
	duration_ = (std::max)(duration_, t);
}

void LiveHub::onEnd(bool failed) {
	std::lock_guard<std::mutex> lock(mu_);
	if (!attached_) return;
	ended_ = true;
	if (failed) failed_ = true;
}

LiveHub::Status LiveHub::status() const {
	std::lock_guard<std::mutex> lock(mu_);
	Status s;
	s.attached = attached_;
	s.sessionKnown = sessionKnown_;
	s.ended = ended_;
	s.failed = failed_;
	s.overflowed = overflow_;
	s.restarted = restarted_;
	s.ordinal = header_.ordinal;
	s.baseEvents = base_;
	s.eventCount = base_ + events_.size();
	s.duration = duration_;
	s.approxBytes = approxBytes_;
	return s;
}

std::shared_ptr<ISessionData> LiveHub::session() { return std::make_shared<LiveSession>(shared_from_this()); }

// ---------------------------------------------------------------------------------------------

SessionHeader LiveSession::header() const {
	std::lock_guard<std::mutex> lock(hub_->mu_);
	return hub_->header_;
}

std::uint64_t LiveSession::eventCount() const {
	std::lock_guard<std::mutex> lock(hub_->mu_);
	return hub_->base_ + hub_->events_.size();
}

TimeMs LiveSession::duration() const {
	std::lock_guard<std::mutex> lock(hub_->mu_);
	return hub_->duration_;
}

bool LiveSession::complete() const {
	std::lock_guard<std::mutex> lock(hub_->mu_);
	return hub_->complete_;
}

Result<void> LiveSession::readEvents(std::uint64_t first, std::uint64_t count, std::vector<Event>& out) {
	std::lock_guard<std::mutex> lock(hub_->mu_);
	if (first < hub_->base_) return fail(ErrorCode::InvalidState, "that part of the session is not in the live data");
	const std::uint64_t total = hub_->base_ + hub_->events_.size();
	const std::uint64_t end = rangeEnd(first, count, total);
	for (std::uint64_t i = first; i < end; ++i) out.push_back(hub_->events_[static_cast<std::size_t>(i - hub_->base_)]);
	return {};
}

std::size_t LiveSession::keyframeCount() const {
	std::lock_guard<std::mutex> lock(hub_->mu_);
	return hub_->keyframes_.size();
}

KeyframeInfo LiveSession::keyframe(std::size_t i) const {
	std::lock_guard<std::mutex> lock(hub_->mu_);
	return hub_->keyframes_[i].info;
}

Result<std::shared_ptr<const Snapshot>> LiveSession::loadKeyframe(std::size_t i) {
	std::lock_guard<std::mutex> lock(hub_->mu_);
	if (i >= hub_->keyframes_.size()) return fail(ErrorCode::InvalidArgument, "no such keyframe");
	return hub_->keyframes_[i].snapshot;
}

bool LiveSession::refresh() {
	const std::uint64_t now = eventCount();
	const bool grew = now != seen_;
	seen_ = now;
	return grew;
}

Result<LiveOpening> openWithLive(std::shared_ptr<const Reader> reader, const std::shared_ptr<LiveHub>& hub) {
	if (!reader) return fail(ErrorCode::InvalidArgument, "no reader");
	LiveOpening out;
	LTL_ASSIGN(out.sessions, openFileSessions(reader));
	if (!hub) return out;
	out.status = hub->status();
	const LiveHub::Status& st = out.status;
	out.attachAgain = st.attached && (st.restarted || st.overflowed);
	if (!st.attached || !st.sessionKnown || st.overflowed) return out;  // an overflowed hub lost events: the viewer attaches again

	std::shared_ptr<ISessionData> tail = hub->session();
	if (st.ordinal < out.sessions.size()) {
		LTL_ASSIGN(auto head, FileSession::open(reader, st.ordinal, st.baseEvents));
		if (head->eventCount() < st.baseEvents)
			return fail(ErrorCode::InvalidState, "the file was read before the viewer attached: it lacks events that the live data does not have");
		out.sessions[st.ordinal] = std::make_shared<JoinedSession>(std::move(head), std::move(tail));
	} else if (st.ordinal == out.sessions.size() && st.baseEvents == 0) {
		out.sessions.push_back(std::move(tail));  // nothing of it reached the file when the file was read: all of it is live
	} else {
		return fail(ErrorCode::InvalidState, "the live session is further on than the file: read the file again");
	}
	out.live = !st.ended;
	return out;
}

} // namespace ltl::replay
