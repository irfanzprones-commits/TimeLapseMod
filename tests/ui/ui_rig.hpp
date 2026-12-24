// TEST SCAFFOLDING for the Phase 6 viewer tests. Nothing here is part of the mod.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "core/replay/source.hpp"
#include "core/ui/viewer.hpp"
#include "scaffold.hpp"
#include "view_rig.hpp"

namespace ut {

using namespace ltl;

// The game's side of the viewer, as far as the viewer can tell: it counts what it is asked to do, and a test can make it act
// (the real host calls back into the viewer from inside some of these).
struct FakeHost : ui::IViewerHost {
	int bookmarks = 0, reloads = 0, windowOn = 0, windowOff = 0, states = 0, places = 0;
	int settingsOpened = 0;
	ui::ExportView exportState;                  // what the fake export tab shows
	std::vector<bool> exportTabs;                // every opening / closing of the tab
	std::vector<ui::ExportControl> exportPresses;
	std::vector<bool> skipAfk;  // every Skip AFK press, as the state it left
	std::vector<std::string> log;
	std::vector<std::string> notices;
	std::function<void()> onState;       // runs inside stateChanged()
	std::function<void(bool)> onWindow;  // runs inside requestWindow()
	void addBookmark() override { ++bookmarks; log.push_back("bookmark"); }
	void reload() override { ++reloads; log.push_back("reload"); }
	void requestWindow(bool on) override {
		(on ? windowOn : windowOff)++;
		log.push_back(on ? "window-on" : "window-off");
		if (onWindow) onWindow(on);
	}
	void stateChanged() override {
		++states;
		log.push_back("state");
		if (onState) onState();
	}
	const ui::ExportView* exportView() override { return &exportState; }
	void exportTabChanged(bool open) override { exportTabs.push_back(open); }
	void exportPress(ui::ExportControl c) override { exportPresses.push_back(c); }
	void openSettings() override { ++settingsOpened; }
	void skipAfkChanged(bool on) override { skipAfk.push_back(on); }
	void placeSettled() override { ++places; log.push_back("place"); }
	void notice(const std::string& text) override { notices.push_back(text); log.push_back("notice"); }
	int calls() const { return bookmarks + reloads + windowOn + windowOff + states + places + static_cast<int>(notices.size()); }
};

// The script without the bookmarks the generator put in (they carry no replay state: the oracle is unaffected).
inline sim::Script withoutBookmarks(sim::Script sc) {
	std::vector<sim::Step> kept;
	std::uint64_t removed = 0;
	for (sim::Step& s : sc.steps) {
		if (!s.isKeyframe && std::holds_alternative<gdtl::Bookmark>(s.event.payload)) {
			++removed;
			continue;
		}
		kept.push_back(std::move(s));
	}
	sc.steps = std::move(kept);
	sc.eventCount = sc.eventCount >= removed ? sc.eventCount - removed : 0;
	return sc;
}

// Exactly `count` bookmarks, spread over the script's events (whatever the generator put in is taken out first).
inline sim::Script withBookmarks(sim::Script sc, std::size_t count) {
	sc = withoutBookmarks(std::move(sc));
	std::vector<std::size_t> anchors;
	for (std::size_t i = 0; i < sc.steps.size(); ++i) {
		const sim::Step& s = sc.steps[i];
		if (!s.isKeyframe && !std::holds_alternative<gdtl::SessionStart>(s.event.payload) && !std::holds_alternative<gdtl::SessionEnd>(s.event.payload))
			anchors.push_back(i);
	}
	if (anchors.empty() || count == 0) return sc;
	std::vector<std::size_t> at;
	for (std::size_t k = 0; k < count; ++k) at.push_back(anchors[(anchors.size() - 1) * (k + 1) / (count + 1)]);
	// insert from the back so the indices stay valid
	for (std::size_t k = count; k-- > 0;) {
		const sim::Step& a = sc.steps[at[k]];
		sim::Step b;
		b.event = gdtl::Event{a.event.t, a.event.action, gdtl::Bookmark{"bm" + std::to_string(k)}};
		sc.steps.insert(sc.steps.begin() + static_cast<std::ptrdiff_t>(at[k] + 1), std::move(b));
		++sc.eventCount;
	}
	return sc;
}

// A real engine on a recorded script, a ReplayView on a fake port, and (when asked for) a ViewerSession on top.
struct Playback {
	rp::Recorded rec;
	std::unique_ptr<replay::ReplayEngine> engine;
	vt::FakeClock clock;
	vt::FakePort port;
	view::BlockMetrics metrics;
	view::ViewConfig cfg;
	std::unique_ptr<view::ReplayView> view;
	std::unique_ptr<ui::ViewerSession> session;
	view::Size vp{400, 300};
	double now = 10000.0;
	double seekClock = 0.0;
	double seekCostMs = 0.0;  // what every seek of the session appears to cost
	view::FrameReport last;
	std::uint64_t frames = 0;

	explicit Playback(sim::Script sc, const view::ViewConfig& c = view::ViewConfig{}, const gdtl::WriterOptions& w = gdtl::WriterOptions{})
		: rec(rp::record(std::move(sc), w)), cfg(c) {
		engine = rp::engineOf(rec);
		port.clock = &clock;
		view = std::make_unique<view::ReplayView>(*engine, port, metrics, cfg, [this] { return clock.now; });
	}
	~Playback() {
		session.reset();
		if (view) view->releaseAll();
	}

	// Another engine on the same recording (one whose disk can be made to fail, say): the view is made again, the session dropped.
	void useEngine(std::unique_ptr<replay::ReplayEngine> e) {
		session.reset();
		view->releaseAll();
		view.reset();
		engine = std::move(e);
		view = std::make_unique<view::ReplayView>(*engine, port, metrics, cfg, [this] { return clock.now; });
	}

	ui::ViewerSession& makeSession(const ui::SessionConfig& sc = {}) {
		session = std::make_unique<ui::ViewerSession>(*view, [this] { return seekClock += seekCostMs; }, sc);
		return *session;
	}

	// One frame the way the layer does it: the session's governed seek first, then the view.
	view::FrameReport frame(double dt = 16.0) {
		now += dt;
		++frames;
		if (session) session->beforeFrame(now);
		last = view->frame(view::FrameInput{dt, now, vp});
		if (session) session->noteFrame(last);
		return last;
	}
	void frames_(int n, double dt = 16.0) {
		for (int i = 0; i < n; ++i) frame(dt);
	}
	double total() const { return engine->warp().totalWarped(); }
	double fraction() const { return engine->position().fraction; }
	std::string check() const {
		return vt::checkSceneOf(vt::SceneProbe{view->scene(), port, engine->state(), last.camera, vp});
	}
};

// A session whose disk can be told to fail.
class FlakySession final : public replay::ISessionData {
public:
	explicit FlakySession(std::shared_ptr<replay::ISessionData> inner) : in_(std::move(inner)) {}
	bool failEvents = false, failKeyframes = false;

	replay::SessionHeader header() const override { return in_->header(); }
	std::uint64_t eventCount() const override { return in_->eventCount(); }
	gdtl::TimeMs duration() const override { return in_->duration(); }
	bool complete() const override { return in_->complete(); }
	Result<void> readEvents(std::uint64_t first, std::uint64_t count, std::vector<gdtl::Event>& out) override {
		if (failEvents) return fail(ErrorCode::Io, "the disk said no (injected)");
		return in_->readEvents(first, count, out);
	}
	std::size_t keyframeCount() const override { return in_->keyframeCount(); }
	replay::KeyframeInfo keyframe(std::size_t i) const override { return in_->keyframe(i); }
	Result<std::shared_ptr<const gdtl::Snapshot>> loadKeyframe(std::size_t i) override {
		if (failKeyframes) return fail(ErrorCode::Io, "the disk said no (injected)");
		return in_->loadKeyframe(i);
	}
	bool refresh() override { return in_->refresh(); }

private:
	std::shared_ptr<replay::ISessionData> in_;
};

// A recording on a disk that can be made to fail, in a view.
struct FlakyRig {
	Playback p;
	std::vector<std::shared_ptr<FlakySession>> flaky;

	explicit FlakyRig(sim::Script sc) : p(std::move(sc)) {
		auto sessions = replay::openFileSessions(p.rec.reader);
		REQUIRE_OK(sessions);
		std::vector<std::shared_ptr<replay::ISessionData>> wrapped;
		for (const auto& inner : *sessions) {
			flaky.push_back(std::make_shared<FlakySession>(inner));
			wrapped.push_back(flaky.back());
		}
		auto engine = replay::ReplayEngine::create(wrapped);
		REQUIRE_OK(engine);
		p.useEngine(std::move(*engine));
	}
	void failing(bool on) {
		for (auto& f : flaky) f->failEvents = f->failKeyframes = on;
	}
	// A frame in two halves: the session's seek sees the disk as it is, the view's tick sees it as `tickFails` says.
	void frame(bool tickFails, double dt = 16.0) {
		p.now += dt;
		++p.frames;
		p.session->beforeFrame(p.now);
		failing(tickFails);
		p.last = p.view->frame(view::FrameInput{dt, p.now, p.vp});
		p.session->noteFrame(p.last);
	}
};

inline sim::Script smallScript(std::uint64_t seed, std::uint32_t sessions = 2, std::uint32_t events = 150) {
	return rp::scriptOf(seed, sessions, events, 40, false, false, 6);
}

} // namespace ut
