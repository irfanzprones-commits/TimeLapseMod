#include "core/ui/session.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/ui/scrubber.hpp"

namespace ltl::ui {

namespace {
double clamp01(double v) { return !(v > 0.0) ? 0.0 : (v > 1.0 ? 1.0 : v); }
constexpr std::uint64_t kMaxLandingMs = 500;  // a jump to a bookmark lands at most this far past it in recording time
} // namespace

ViewerSession::ViewerSession(view::ReplayView& view, NowFn nowMs, SessionConfig cfg, LiveStatusFn live)
	: view_(view), now_(std::move(nowMs)), cfg_(cfg), governor_(cfg.governor), liveFn_(std::move(live)), follower_(cfg.live), loop_(cfg.loop) {
	if (!now_) now_ = [] { return 0.0; };
	if (liveFn_) {
		const LiveStatus s = liveFn_();
		liveStale_ = s.stale;
		if (s.live) startLive();
	}
}

// New settings while the viewer is open. What is going on (a drag, a seek on its way, the live state) is not disturbed: the numbers
// are read when they are used. Only a different governor starts over (the settings never change it).
void ViewerSession::setConfig(const SessionConfig& cfg) {
	if (cfg.loop != cfg_.loop) loop_ = cfg.loop;  // the setting changed: it wins over what the loop key did; otherwise the key's choice stays
	const SeekGovernorConfig& a = cfg_.governor;
	const SeekGovernorConfig& b = cfg.governor;
	const bool governorChanged = a.costFactor != b.costFactor || a.maxIntervalMs != b.maxIntervalMs || a.epsilon != b.epsilon;
	cfg_ = cfg;
	follower_.setConfig(cfg.live);
	if (governorChanged) {
		governor_ = SeekGovernor(cfg.governor);
		havePending_ = false;
		scrubbing_ = false;
		resumePending_ = false;
		seekFailure_.clear();
	}
}

void ViewerSession::noteSeek(const Result<void>& r) {
	// A seek that fails (a read error) leaves the engine usable and the same seek may work next time: it is told, not latched.
	if (r) seekFailure_.clear();
	else seekFailure_ = describe(r.error());
}

replay::PlaybackClock& ViewerSession::clock() const { return view_.engine().clock(); }

// ---- transport

void ViewerSession::togglePlay() {
	if (scrubbing_) return;  // the drag decides what the clock does until it ends
	if (resumePending_) {    // the drag ended and the button still says "playing": the press means pause
		resumePending_ = false;
		return;
	}
	replay::PlaybackClock& c = clock();
	if (c.playing()) {
		c.pause();
		follower_.detach();
		return;
	}
	// play at the end of a finished recording starts again from 0: as a seek, so the view knows the picture jumped
	if (c.atEnd() && c.end() > 0.0 && c.endBehavior() == replay::EndBehavior::Stop && !governor_.pending()) {
		noteSeek(view_.seekFraction(0.0));
	}
	c.play();
}

void ViewerSession::speedUp() { clock().speedUp(); }
void ViewerSession::slowDown() { clock().slowDown(); }
void ViewerSession::resetSpeed() { clock().setSpeed(1.0); }

void ViewerSession::toggleFit() {
	replay::PlaybackClock& c = clock();
	if (c.fitting()) c.clearFit();
	else c.fitToDuration(cfg_.fitTargetMs);
}

// Skip AFK. The recording is never changed: only the map between what happened and what is played (replay/warp.hpp). The engine keeps the
// playhead where it is in the recording, so the picture does not move; the time line is drawn again from the new map.
void ViewerSession::toggleSkipIdle() {
	replay::ReplayEngine& e = view_.engine();
	replay::WarpConfig w = e.config().warp;
	w.idleCompression = !w.idleCompression;
	e.setWarpConfig(w);
	havePending_ = false;  // a jump on its way was a fraction of the other time line
}

bool ViewerSession::skipIdle() const { return view_.engine().config().warp.idleCompression; }

// ---- seeking

double ViewerSession::baseFraction() const {
	if (havePending_ && (governor_.pending() || scrubbing_)) return pendingFraction_;
	return view_.engine().position().fraction;
}

std::uint64_t ViewerSession::baseRecording() const {
	const replay::ReplayEngine& e = view_.engine();
	if (havePending_ && (governor_.pending() || scrubbing_)) return e.warp().toRecording(pendingFraction_ * e.warp().totalWarped());
	return e.position().recording;
}

void ViewerSession::requestFraction(double fraction) {
	if (std::isnan(fraction)) return;
	pendingFraction_ = clamp01(fraction);
	havePending_ = true;
	governor_.jump(pendingFraction_);
}

void ViewerSession::requestRecording(std::uint64_t rt) {
	const replay::TimeWarp& w = view_.engine().warp();
	if (!(w.totalWarped() > 0.0)) return;
	double target = w.toWarped(rt) + cfg_.bookmarkNudgeMs;
	// Inside a stretch of idle time that is played in half a second, half a warped millisecond is many seconds of the recording: the
	// position would end up further past the bookmark than "previous bookmark" counts as being at it, and that key would find the
	// same bookmark again. There, land a little past it in recording time instead.
	if (w.toRecording(target) > rt + kMaxLandingMs) target = w.toWarped(rt + kMaxLandingMs / 2);
	requestFraction(target / w.totalWarped());
}

void ViewerSession::jump(double deltaWarpedMs) {
	if (scrubbing_) return;
	const double total = view_.engine().warp().totalWarped();
	if (!(total > 0.0) || !std::isfinite(deltaWarpedMs)) return;
	follower_.detach();
	requestFraction(baseFraction() + deltaWarpedMs / total);
}

void ViewerSession::goToStart() {
	if (scrubbing_) return;
	follower_.detach();
	requestFraction(0.0);
}

void ViewerSession::goToEnd() {
	if (scrubbing_) return;
	if (follower_.active()) {  // the end of a recording that is being written is the live edge
		goLive();
		return;
	}
	requestFraction(1.0);
}

void ViewerSession::goLive() {
	if (scrubbing_ || !follower_.active()) return;
	replay::PlaybackClock& c = clock();
	if (!(c.speed() >= 1.0)) c.setSpeed(1.0);  // a speed below 1x never keeps up with the end
	follower_.engage();
	seekToLiveFollowPoint();
	resumePending_ = false;
	c.play();
}

void ViewerSession::seekToLiveFollowPoint() {
	const replay::TimeWarp& w = view_.engine().warp();
	const double total = w.totalWarped();
	if (!(total > 0.0)) return;
	const double target = follower_.followPoint(total, 0.0);
	// Close enough (or past it): no seek, the catch-up closes the rest in a frame or two. A seek on its way elsewhere is replaced by this one.
	if (!governor_.pending() && clock().position() + LiveFollower::kSlipMs >= target) return;
	requestFraction(target / total);
}

void ViewerSession::previousBookmark() {
	if (scrubbing_) return;
	std::uint64_t rt = 0;
	if (ui::previousBookmark(view_.engine().timeline(), baseRecording(), rt)) {
		follower_.detach();
		requestRecording(rt);
	}
}

void ViewerSession::nextBookmark() {
	if (scrubbing_) return;
	std::uint64_t rt = 0;
	if (ui::nextBookmark(view_.engine().timeline(), baseRecording(), rt)) {
		follower_.detach();
		requestRecording(rt);
	}
}

void ViewerSession::scrubBegin() {
	if (scrubbing_) return;
	scrubbing_ = true;
	resumeAfterScrub_ = resumePending_ || clock().playing();
	resumePending_ = false;
	follower_.detach();
	clock().pause();
	governor_.begin();
	havePending_ = false;
}

void ViewerSession::scrubTo(double fraction) {
	if (!scrubbing_ || std::isnan(fraction)) return;
	pendingFraction_ = clamp01(fraction);
	havePending_ = true;
	governor_.request(pendingFraction_);
}

void ViewerSession::scrubEnd(double fraction) {
	if (!scrubbing_) return;
	scrubbing_ = false;
	if (!std::isnan(fraction)) {
		pendingFraction_ = clamp01(fraction);
		havePending_ = true;
	}
	governor_.end(havePending_ ? pendingFraction_ : std::nan(""));
	resumePending_ = resumeAfterScrub_;
	resumeAfterScrub_ = false;
}

void ViewerSession::beforeFrame(double nowMs) {
	if (!failed_) pollLive();
	if (const auto f = governor_.next(nowMs)) {
		const double t0 = now_();
		const auto r = view_.seekFraction(*f);
		const double cost = now_() - t0;
		governor_.done(nowMs + (cost > 0.0 ? cost : 0.0), cost);
		++seeks_;
		noteSeek(r);
	}
	if (resumePending_ && !governor_.pending() && !scrubbing_) {
		resumePending_ = false;
		replay::PlaybackClock& c = clock();
		// play() at the end of a finished recording would start again from 0; a recording that is being written has no end to stop at
		if (!c.atEnd() || c.endBehavior() == replay::EndBehavior::Hold) c.play();
	}
	if (!failed_) followLive(nowMs);

	// loop: a finished recording that has just played to its end (not one the user left or paused at its end) starts again
	replay::PlaybackClock& c = clock();
	if (loop_ && !follower_.active() && wasPlaying_ && !c.playing() && c.atEnd() && c.end() > 0.0 && !scrubbing_ && !resumePending_ &&
		!governor_.pending() && !failed_) {
		noteSeek(view_.seekFraction(0.0));
		c.play();
	}
	wasPlaying_ = c.playing();
}

void ViewerSession::noteFrame(const view::FrameReport& r) {
	if (r.engineFailed) failWith(r.error.empty() ? std::string("the replay stopped") : r.error);
}

// ---- a recording that is being written

void ViewerSession::startLive() {
	replay::PlaybackClock& c = clock();
	c.setEndBehavior(replay::EndBehavior::Hold);  // the end moves on: playing waits at it instead of stopping
	follower_.begin();
	if (!follower_.engaged()) return;  // follow is off: the viewer opens like a finished recording, the LIVE button goes live
	if (!(c.speed() >= 1.0)) c.setSpeed(1.0);
	// The catch-up starts with the session being recorded: the sessions before it are history.
	const replay::Timeline& tl = view_.engine().timeline();
	if (tl.sessions.size() > 1) requestRecording(tl.sessions.back().rtStart);
	c.play();
}

void ViewerSession::endLive() {
	follower_.end();
	replay::PlaybackClock& c = clock();
	c.clearSpeedOverride();
	c.clearCeiling();
	c.setEndBehavior(replay::EndBehavior::Stop);
}

void ViewerSession::failWith(std::string why) {
	failed_ = true;
	failure_ = std::move(why);
	endLive();
	clock().pause();
}

bool ViewerSession::refreshEngine(bool force) {
	const auto r = view_.engine().refresh(force);
	if (r) return true;
	failWith(describe(r.error()));
	return false;
}

// Once per frame, before anything moves: take in what was recorded since the last frame.
void ViewerSession::pollLive() {
	if (!liveFn_) return;
	const LiveStatus s = liveFn_();
	if (s.stale) liveStale_ = true;
	if (!follower_.active()) return;
	if (!s.live) {  // it ended (or failed, or ran out of memory): take in the last of it; what is shown is a finished recording
		if (refreshEngine(true)) endLive();
		return;
	}
	refreshEngine(false);
}

void ViewerSession::followLive(double nowMs) {
	if (!follower_.active()) return;
	replay::PlaybackClock& c = clock();
	if (!haveGrowthStamp_ || c.end() != lastEdgeMs_) {
		lastEdgeMs_ = c.end();
		lastGrowthMs_ = nowMs;
		haveGrowthStamp_ = true;
	}
	LiveFollower::Frame f;
	f.edgeMs = c.end();
	f.positionMs = c.position();
	f.userSpeed = c.speed();
	f.playing = c.playing();
	f.seeking = scrubbing_ || governor_.pending() || resumePending_;
	f.quietMs = nowMs > lastGrowthMs_ ? nowMs - lastGrowthMs_ : 0.0;
	const LiveFollower::Plan p = follower_.update(f);
	if (p.overrideSpeed) c.setSpeedOverride(p.speed);
	else c.clearSpeedOverride();
	if (p.ceiling) c.setCeiling(p.ceilingMs);
	else c.clearCeiling();
}

// ---- the camera

void ViewerSession::cameraNext() {
	view::CameraController& cam = view_.camera();
	using view::CameraMode;
	switch (cam.mode()) {
		case CameraMode::FollowEdits: cam.setMode(CameraMode::FollowEditor); break;
		case CameraMode::FollowEditor: cam.setMode(CameraMode::FitLevel); break;
		case CameraMode::FitLevel: cam.setMode(CameraMode::Free); break;
		case CameraMode::Free: cam.setMode(CameraMode::FollowEdits); break;
	}
}

void ViewerSession::pan(view::Vec2 d) {
	view::CameraController& cam = view_.camera();
	const double z = cam.camera().zoom;
	if (!(z > 0.0) || !std::isfinite(d.x) || !std::isfinite(d.y)) return;
	cam.panBy({-d.x / z, -d.y / z});
}

void ViewerSession::zoom(double factor, view::Vec2 anchor, const view::Rect& content) {
	view::CameraController& cam = view_.camera();
	const view::Camera c = cam.camera();
	if (!(factor > 0.0) || !std::isfinite(factor) || !(c.zoom > 0.0) || content.isEmpty()) return;
	const view::Vec2 mid = content.center();
	const view::Vec2 anchorLevel{c.center.x + (anchor.x - mid.x) / c.zoom, c.center.y + (anchor.y - mid.y) / c.zoom};
	cam.zoomBy(factor, anchorLevel);
}

// ---- what the controls show

TransportInfo ViewerSession::transport() const {
	const replay::ReplayEngine& e = view_.engine();
	const replay::PlaybackClock& c = e.clock();
	TransportInfo t;
	t.scrubbing = scrubbing_;
	// the play button keeps showing "playing" through a drag and until the final seek is done
	t.playing = c.playing() || (scrubbing_ && resumeAfterScrub_) || resumePending_;
	t.speed = c.effectiveSpeed();
	t.fitting = c.fitting();
	t.fitSaturated = c.fitSaturated();
	t.fitTargetMs = cfg_.fitTargetMs;
	const replay::Position pos = e.position();
	const double total = e.warp().totalWarped();
	const bool wished = havePending_ && (scrubbing_ || governor_.pending());
	t.fraction = wished ? pendingFraction_ : pos.fraction;
	t.positionMs = wished ? e.warp().toRecording(pendingFraction_ * total) : pos.recording;
	t.totalMs = e.timeline().total();
	t.skippedMs = e.warp().skippedMs();
	t.bookmarks = e.timeline().bookmarks.size();
	t.camera = view_.camera().mode();
	t.cameraFallback = view_.camera().usingFallback();
	t.atEnd = pos.atEnd;
	t.live = follower_.state();
	t.loop = loop_;
	t.skipIdle = e.config().warp.idleCompression;
	if (follower_.active() && t.totalMs > t.positionMs) t.liveBehindMs = t.totalMs - t.positionMs;
	return t;
}

} // namespace ltl::ui
