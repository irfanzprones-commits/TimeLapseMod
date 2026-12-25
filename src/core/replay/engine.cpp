#include "core/replay/engine.hpp"

#include <algorithm>
#include <limits>

namespace ltl::replay {

using namespace gdtl;

namespace {
constexpr std::size_t kScanBatch = 2048;
constexpr std::uint64_t kNeverSkip = (std::numeric_limits<std::uint64_t>::max)();
}

Result<std::unique_ptr<ReplayEngine>> ReplayEngine::create(std::vector<std::shared_ptr<ISessionData>> sessions, const EngineConfig& cfg, ScanControl* ctl) {
	for (const auto& s : sessions)
		if (!s) return fail(ErrorCode::InvalidArgument, "a session is missing");
	std::unique_ptr<ReplayEngine> e(new ReplayEngine());
	e->cfg_ = cfg;
	e->cfg_.warp = sanitized(cfg.warp);
	if (e->cfg_.readBatch == 0) e->cfg_.readBatch = 1;
	e->sessions_ = std::move(sessions);
	e->clock_ = PlaybackClock(e->cfg_.clock);
	e->info_.resize(e->sessions_.size());
	LTL_TRY(e->scan(ctl));
	e->rebuildWarp(false);
	LTL_TRY(e->restore(0));
	e->pending_.rebuild = true;  // the consumer has seen nothing yet
	return e;
}

Result<std::unique_ptr<ReplayEngine>> ReplayEngine::createFromFile(std::shared_ptr<const Reader> reader, const EngineConfig& cfg, ScanControl* ctl) {
	LTL_ASSIGN(auto sessions, openFileSessions(std::move(reader)));
	return create(std::move(sessions), cfg, ctl);
}

// ---------------------------------------------------------------------------------------------
// the opening scan (and its incremental version for a live recording)
// ---------------------------------------------------------------------------------------------

Result<void> ReplayEngine::scanNew(std::size_t i, bool final, ScanControl* ctl) {
	ISessionData& s = *sessions_[i];
	SessionInfo& si = info_[i];
	std::vector<Event> buf;
	const std::uint64_t count = s.eventCount();
	while (si.scanned < count) {
		if (ctl && ctl->cancel.load()) return fail(ErrorCode::InvalidState, "cancelled");
		buf.clear();
		LTL_TRY(s.readEvents(si.scanned, kScanBatch, buf));
		if (buf.empty()) break;
		for (const Event& e : buf) builder_.event(e.t, e.payload);
		si.scanned += buf.size();
		if (ctl) ctl->eventsDone.fetch_add(buf.size());
	}
	const std::size_t keyframes = s.keyframeCount();
	for (; si.keyframesScanned < keyframes; ++si.keyframesScanned) builder_.keyframeTime(s.keyframe(si.keyframesScanned).t);
	if (final && !si.ended) {
		builder_.endSession(s.complete(), 0);
		si.ended = true;
	}
	return {};
}

Result<void> ReplayEngine::scan(ScanControl* ctl) {
	if (ctl) {
		std::uint64_t total = 0;
		for (const auto& s : sessions_) total += s->eventCount();
		ctl->eventsTotal.store(total);
		ctl->eventsDone.store(0);
	}
	for (std::size_t i = 0; i < sessions_.size(); ++i) {
		ISessionData& s = *sessions_[i];
		const SessionHeader h = s.header();
		builder_.beginSession(h.ordinal, h.wallStartUnixMs, h.recordingFlags);
		const bool last = i + 1 == sessions_.size();
		LTL_TRY(scanNew(i, !last || s.complete(), ctl));
		updateSessionInfo(i);
	}
	timeline_ = builder_.view();
	return {};
}

void ReplayEngine::updateSessionInfo(std::size_t i) {
	SessionInfo& si = info_[i];
	ISessionData& s = *sessions_[i];
	if (si.startKeyframe != SessionInfo::kNone || s.keyframeCount() == 0) return;
	const KeyframeInfo k = s.keyframe(0);
	if (k.reasonKnown && k.reason == KeyframeReason::SessionStart) {
		si.startKeyframe = 0;
		si.startEvent = k.eventIndex;
		si.startT = k.t;
	}
}

void ReplayEngine::rebuildWarp(bool keepPosition) {
	const std::uint64_t rt = appliedRt_;
	warp_ = TimeWarp::build(timeline_, cfg_.warp);
	clock_.setEnd(warp_.totalWarped());
	if (keepPosition) clock_.seek(warp_.toWarped(rt));
}

void ReplayEngine::setWarpConfig(const WarpConfig& cfg) {
	cfg_.warp = sanitized(cfg);
	rebuildWarp(true);
}

Result<bool> ReplayEngine::refresh(bool force) {
	bool grew = false;
	for (std::size_t i = 0; i < sessions_.size(); ++i) {
		ISessionData& s = *sessions_[i];
		const bool moreData = s.refresh();
		if (info_[i].ended) continue;
		if (moreData || s.eventCount() > info_[i].scanned || s.keyframeCount() > info_[i].keyframesScanned || s.complete()) {
			LTL_TRY(scanNew(i, s.complete() || i + 1 != sessions_.size(), nullptr));
			updateSessionInfo(i);
			grew = true;
		}
	}
	if (grew) {
		timeline_ = builder_.view();
		warpDirty_ = true;
	}
	if (warpDirty_ && (force || sinceWarpRebuildMs_ >= cfg_.warpRebuildIntervalMs)) {
		rebuildWarp(true);
		warpDirty_ = false;
		sinceWarpRebuildMs_ = 0;
	}
	return grew;
}

// ---------------------------------------------------------------------------------------------
// applying events
// ---------------------------------------------------------------------------------------------

Result<bool> ReplayEngine::fill(const Cursor& cur) {
	if (look_.session == cur.session && cur.local >= look_.first && cur.local < look_.first + look_.events.size()) return true;
	ISessionData& s = *sessions_[cur.session];
	look_.session = cur.session;
	look_.first = cur.local;
	look_.events.clear();
	if (cur.local >= s.eventCount()) return false;
	LTL_TRY(s.readEvents(cur.local, cfg_.readBatch, look_.events));
	return !look_.events.empty();
}

Result<void> ReplayEngine::advanceTo(State& st, Cursor& cur, std::uint64_t target, ChangeSet* cs) {
	while (cur.session < sessions_.size()) {
		ISessionData& s = *sessions_[cur.session];
		const std::uint64_t rtStart = timeline_.sessions[cur.session].rtStart;
		const bool lastSession = cur.session + 1 == sessions_.size();
		SessionInfo& si = info_[cur.session];

		if (!cur.resetDone) {
			if (si.startKeyframe == SessionInfo::kNone) updateSessionInfo(cur.session);
			if (si.startKeyframe == SessionInfo::kNone) {
				// A live session whose start keyframe has not arrived yet: wait, so that the level is not played without it.
				// The recorder writes the SessionStart event and the keyframe back to back, so a session that already holds more than
				// that event (a recording cut off by a crash) is never going to get one: its events play without a reset.
				if (lastSession && !s.complete() && s.keyframeCount() == 0 && s.eventCount() <= 1) return {};
				cur.resetDone = true;
			} else if (cur.local >= si.startEvent) {
				if (rtStart + si.startT > target) return {};
				LTL_ASSIGN(auto snapshot, s.loadKeyframe(si.startKeyframe));
				++stats_.keyframesLoaded;
				State next = State::fromSnapshot(*snapshot);
				// no event says what differs from the previous session: the colour channels are in the level header
				const bool newSettings = next.settings != st.settings;
				st = std::move(next);
				cur.resetDone = true;
				if (cs) {
					cs->settingsChanged = cs->settingsChanged || newSettings;
					cs->rebuild = true;  // the level jumped (a new session starts from the level as it was loaded)
					++stats_.resetsPlayed;
				}
				continue;
			}
		}

		LTL_ASSIGN(const bool have, fill(cur));
		if (!have) {
			if (s.complete() || !lastSession) {  // only the last session can still be growing
				++cur.session;
				cur.local = 0;
				cur.resetDone = false;
				continue;
			}
			return {};
		}
		const Event& e = look_.events[static_cast<std::size_t>(cur.local - look_.first)];
		if (rtStart + e.t > target) return {};
		if (cs) cs->noteEvent(st, e);
		st.apply(e);
		++cur.local;
		++stats_.eventsApplied;
	}
	return {};
}

ReplayEngine::RestorePoint ReplayEngine::findRestorePoint(std::uint64_t rt) const {
	RestorePoint rp;
	if (sessions_.empty()) return rp;
	const std::size_t j = timeline_.sessionAt(rt);
	const std::uint64_t t = rt - (std::min)(rt, timeline_.sessions[j].rtStart);
	for (std::size_t s = j + 1; s-- > 0;) {
		const ISessionData& session = *sessions_[s];
		const std::uint64_t limit = s == j ? t : kNeverSkip;
		std::size_t lo = 0, hi = session.keyframeCount();  // how many keyframes have time <= limit
		while (lo < hi) {
			const std::size_t mid = lo + (hi - lo) / 2;
			if (session.keyframe(mid).t <= limit) lo = mid + 1;
			else hi = mid;
		}
		if (lo > 0) {
			rp.found = true;
			rp.session = s;
			rp.keyframe = lo - 1;
			rp.info = session.keyframe(lo - 1);
			return rp;
		}
	}
	return rp;
}

Result<void> ReplayEngine::restore(std::uint64_t rt) {
	State next;
	Cursor c;
	const RestorePoint rp = findRestorePoint(rt);
	if (rp.found) {
		LTL_ASSIGN(auto snapshot, sessions_[rp.session]->loadKeyframe(rp.keyframe));
		++stats_.keyframesLoaded;
		next = State::fromSnapshot(*snapshot);
		c.session = rp.session;
		c.local = rp.info.eventIndex;
		updateSessionInfo(rp.session);
		const SessionInfo& si = info_[rp.session];
		c.resetDone = si.startKeyframe == SessionInfo::kNone || c.local >= si.startEvent;
	}
	LTL_TRY(advanceTo(next, c, rt, nullptr));

	ChangeSet difference;
	diffStates(state_, next, difference);
	pending_.merge(difference);
	state_ = std::move(next);
	cur_ = c;
	appliedRt_ = rt;
	++stats_.restores;
	return {};
}

Result<void> ReplayEngine::moveTo(std::uint64_t rt, bool allowRestore) {
	rt = (std::min)(rt, timeline_.total());
	if (rt < appliedRt_) return restore(rt);
	if (allowRestore) {
		const RestorePoint rp = findRestorePoint(rt);
		if (rp.found) {
			std::uint64_t skip = 0;
			if (rp.session > cur_.session) skip = kNeverSkip;
			else if (rp.session == cur_.session && rp.info.eventIndex > cur_.local) skip = rp.info.eventIndex - cur_.local;
			if (skip != 0 && skip >= cfg_.restoreThresholdEvents) return restore(rt);
		}
		++stats_.forwardSeeks;
	}
	LTL_TRY(advanceTo(state_, cur_, rt, &pending_));
	appliedRt_ = rt;
	return {};
}

// ---------------------------------------------------------------------------------------------
// moving
// ---------------------------------------------------------------------------------------------

Result<void> ReplayEngine::tick(std::uint64_t realDtMs) {
	sinceWarpRebuildMs_ += realDtMs;
	clock_.advance(realDtMs);
	std::uint64_t rt = warp_.toRecording(clock_.position());
	if (clock_.position() + 1.0 < warp_.toWarped(appliedRt_)) return moveTo(rt, true);  // the clock was moved back from outside
	rt = (std::max)(rt, appliedRt_);  // playing never goes back; this also absorbs the rounding of the warp's inverse
	return moveTo(rt, false);
}

Result<void> ReplayEngine::seekRecording(std::uint64_t rt) {
	rt = (std::min)(rt, timeline_.total());
	clock_.seek(warp_.toWarped(rt));
	return moveTo(rt, true);
}

Result<void> ReplayEngine::seekWarped(double warped) {
	clock_.seek(warped);
	return moveTo(warp_.toRecording(clock_.position()), true);
}

Result<void> ReplayEngine::seekFraction(double fraction) {
	if (!(fraction > 0.0)) fraction = 0.0;
	if (fraction > 1.0) fraction = 1.0;
	return seekWarped(fraction * warp_.totalWarped());
}

ChangeSet ReplayEngine::takeChanges() {
	ChangeSet out = std::move(pending_);
	pending_ = ChangeSet();
	return out;
}

Position ReplayEngine::position() const {
	Position p;
	p.warped = clock_.position();
	p.recording = appliedRt_;
	p.session = timeline_.sessionAt(appliedRt_);
	p.t = timeline_.sessions.empty() ? 0 : appliedRt_ - (std::min)(appliedRt_, timeline_.sessions[p.session].rtStart);
	p.fraction = warp_.totalWarped() > 0.0 ? p.warped / warp_.totalWarped() : 0.0;
	p.atEnd = clock_.atEnd();
	return p;
}

} // namespace ltl::replay
