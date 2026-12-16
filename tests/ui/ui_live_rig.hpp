// TEST SCAFFOLDING for the Phase 7 live-viewer tests. Nothing here is part of the mod.
//
//   LiveRig   a recorder that plays a generated script into a real Writer and a real LiveHub IN REAL TIME (every frame the
//             script's events up to "now" are written, the way the pipeline does it), and on the other side the viewer: a real
//             engine opened with openWithLive(), a ReplayView on a fake port and a ViewerSession with the status function the
//             game's side will give it. A frame is one frame of the game: the recorder writes, the session's beforeFrame, the
//             view's frame, the session's noteFrame.
#pragma once
#include <memory>
#include <string>
#include <vector>
#include "live_rig.hpp"
#include "ui_rig.hpp"

namespace ut {

// A script with steady editing: events about every half second, no idle gaps and no pauses (so recording time = playing time),
// or with them (idle = true).
inline sim::Script liveScript(std::uint64_t seed, std::uint32_t sessions = 1, std::uint32_t events = 500, bool idle = false) {
	Rng rng(seed);
	sim::ScriptOptions o;
	o.sessions = sessions;
	o.eventsPerSession = events;
	o.keyframeEvery = 60;
	o.maxCreate = 6;
	o.idleGaps = idle;
	o.pauses = idle;
	o.randomKeyframes = false;
	o.cosmetic = false;
	return sim::makeScript(rng, o);
}

struct LiveRig {
	sim::Script script;                  // before the tee: the tee keeps a reference to it
	std::unique_ptr<lv::Tee> tee;
	std::shared_ptr<replay::LiveHub> hub;
	bool openedLive = false;
	std::unique_ptr<replay::ReplayEngine> engine;
	vt::FakeClock clock;
	vt::FakePort port;
	view::BlockMetrics metrics;
	view::ViewConfig cfg;
	std::unique_ptr<view::ReplayView> view;
	std::unique_ptr<ui::ViewerSession> session;
	view::Size vp{400, 300};
	double now = 10000.0;                // the frame time (ms)
	double base = 10000.0;               // the frame time at which the session's time was 0
	double seekClock = 0.0;
	double seekCostMs = 0.0;             // what every seek of the session appears to cost
	view::FrameReport last;
	std::uint64_t frames = 0;
	std::vector<std::shared_ptr<FlakySession>> flaky;  // when the engine was made flaky

	LiveRig(const LiveRig&) = delete;
	LiveRig& operator=(const LiveRig&) = delete;

	// `recordedMs` of the session are recorded before the viewer opens (and the viewer opens then, unless `open` is false).
	explicit LiveRig(sim::Script sc, double recordedMs, const ui::SessionConfig& scfg = {}, std::uint64_t hubBytes = 256ull << 20, bool open = true,
		bool makeFlaky = false)
		: script(std::move(sc)) {
		port.clock = &clock;
		tee = std::make_unique<lv::Tee>(script);
		recordUntil(recordedMs);
		now = base + recordedMs;
		if (open) openViewer(scfg, hubBytes, makeFlaky);
	}
	~LiveRig() {
		session.reset();
		if (view) view->releaseAll();
	}

	static double timeOf(const sim::Step& s) { return static_cast<double>(s.isKeyframe ? s.t : s.event.t); }

	// The recorder: writes every step of the script up to `sessionMs` of the session's time (units: a session start and its
	// keyframe are written together).
	void recordUntil(double sessionMs) {
		while (tee->played() < tee->units() && timeOf(script.steps[tee->stepsPlayed()]) <= sessionMs) tee->playUnit();
	}
	bool recorderDone() const { return tee->played() >= tee->units(); }

	// The engine and the view on it, the way the game's side builds them (the Viewer facade makes its own session on top of them).
	void openEngine(std::uint64_t hubBytes = 256ull << 20, bool makeFlaky = false) {
		hub = tee->attach(hubBytes);
		auto opened = replay::openWithLive(tee->reader(), hub);
		REQUIRE_OK(opened);
		openedLive = opened->live;
		std::vector<std::shared_ptr<replay::ISessionData>> sessions = std::move(opened->sessions);
		if (makeFlaky) {
			for (auto& s : sessions) {
				flaky.push_back(std::make_shared<FlakySession>(s));
				s = flaky.back();
			}
		}
		auto e = replay::ReplayEngine::create(std::move(sessions));
		REQUIRE_OK(e);
		engine = std::move(*e);
		view = std::make_unique<view::ReplayView>(*engine, port, metrics, cfg, [this] { return clock.now; });
	}
	// What the game's side gives the session and the viewer: the clock for the seeks and the report on the recording being written.
	ui::ViewerSession::NowFn seekNow() { return [this] { return seekClock += seekCostMs; }; }
	ui::LiveStatusFn liveStatus() { return [this] { return ui::liveStatusOf(hub->status(), openedLive); }; }

	void openViewer(const ui::SessionConfig& scfg, std::uint64_t hubBytes = 256ull << 20, bool makeFlaky = false) {
		openEngine(hubBytes, makeFlaky);
		session = std::make_unique<ui::ViewerSession>(*view, seekNow(), scfg, liveStatus());
	}

	// One frame of the game: the recorder writes what happened in it, then the viewer's frame.
	view::FrameReport frame(double dt = 16.0, bool record = true) {
		now += dt;
		++frames;
		if (record) recordUntil(now - base);
		session->beforeFrame(now);
		last = view->frame(view::FrameInput{dt, now, vp});
		session->noteFrame(last);
		return last;
	}
	void run(int n, double dt = 16.0, bool record = true) {
		for (int i = 0; i < n; ++i) frame(dt, record);
	}
	// Frames until `done()` (at most `maxFrames`); returns how many it took, or -1.
	template <class F>
	int runUntil(F done, int maxFrames = 2000, double dt = 16.0, bool record = true) {
		for (int i = 0; i < maxFrames; ++i) {
			if (done()) return i;
			frame(dt, record);
		}
		return done() ? maxFrames : -1;
	}

	replay::PlaybackClock& clk() { return engine->clock(); }
	// How far the playhead is from the end of the timeline (playing time, ms).
	double behind() { return clk().end() - clk().position(); }
	ui::LiveState state() const { return session->liveState(); }
	bool following() const { return state() == ui::LiveState::Following; }
	// Runs until the viewer follows; true when it did.
	bool runToFollowing(int maxFrames = 2000) { return runUntil([&] { return following(); }, maxFrames) >= 0; }

	// "" when the engine's picture is what a full replay of what was recorded gives at the engine's own time.
	std::string diffFromOracle() {
		const rp::Oracle o(script, tee->stepsPlayed());
		return rp::stateDiff(engine->state(), o.stateAt(engine->position().recording));
	}
};

} // namespace ut
