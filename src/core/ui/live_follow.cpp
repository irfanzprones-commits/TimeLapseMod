#include "core/ui/live_follow.hpp"

#include <algorithm>
#include <cmath>

namespace ltl::ui {

LiveStatus liveStatusOf(const replay::LiveHub::Status& s, bool openedLive) {
	LiveStatus r;
	if (!s.attached) return r;
	if (openedLive) {
		r.stale = s.restarted || s.overflowed;
		r.live = s.sessionKnown && !s.ended && !s.failed && !r.stale;
	} else {
		r.stale = s.sessionKnown;
	}
	return r;
}

namespace {
LiveConfig sanitized(LiveConfig c) {
	if (!std::isfinite(c.catchUpSpeed) || !(c.catchUpSpeed > 0.0)) c.catchUpSpeed = LiveConfig{}.catchUpSpeed;
	if (!std::isfinite(c.lagMs) || c.lagMs < 0.0) c.lagMs = LiveConfig{}.lagMs;
	return c;
}
} // namespace

LiveFollower::LiveFollower(LiveConfig cfg) : cfg_(sanitized(cfg)) {}

void LiveFollower::setConfig(const LiveConfig& cfg) { cfg_ = sanitized(cfg); }

void LiveFollower::begin() { state_ = cfg_.follow ? LiveState::CatchingUp : LiveState::Detached; }

void LiveFollower::end() { state_ = LiveState::Off; }

void LiveFollower::detach() {
	if (engaged()) state_ = LiveState::Detached;
}

void LiveFollower::engage() {
	if (active()) state_ = LiveState::CatchingUp;
}

double LiveFollower::followPoint(double edgeMs, double quietMs) const {
	const double lag = (std::max)(0.0, cfg_.lagMs - (std::max)(0.0, quietMs));
	return edgeMs > lag ? edgeMs - lag : 0.0;
}

LiveFollower::Plan LiveFollower::update(const Frame& f) {
	// How far the playhead is from the end, compared with the lag that is wanted. (The quiet-time relaxation of the follow point
	// is not part of this: the states are about the nominal lag, so that a quiet recording does not look like a hitch.)
	const double excess = (f.edgeMs - f.positionMs) - cfg_.lagMs;
	const bool tooSlow = !(f.userSpeed >= 1.0);  // below 1x playing never keeps up with a recording that is being written

	// While a seek is on its way the position is about to change: no verdict on where it is now (a jump back would be undone
	// by a verdict on the old position).
	if (!f.seeking) {
		switch (state_) {
			case LiveState::Off: break;
			case LiveState::Detached:
				if (cfg_.follow && f.playing && !tooSlow && excess <= kArriveMs) state_ = LiveState::Following;
				break;
			case LiveState::CatchingUp:
				if (!f.playing || tooSlow) state_ = LiveState::Detached;
				else if (excess <= kArriveMs) state_ = LiveState::Following;
				break;
			case LiveState::Following:
				if (!f.playing || tooSlow) state_ = LiveState::Detached;
				else if (excess > kSlipMs) state_ = LiveState::CatchingUp;
				break;
		}
	}

	Plan p;
	if (state_ == LiveState::CatchingUp) {
		p.overrideSpeed = true;
		p.speed = cfg_.catchUpSpeed;
	}
	if (engaged()) {
		p.ceiling = true;
		p.ceilingMs = followPoint(f.edgeMs, f.quietMs);
	}
	return p;
}

} // namespace ltl::ui
