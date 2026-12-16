// Phase 7 tests: the live viewer as the game's side meets it: the Viewer facade over a recording that is being written (a real writer,
// hub and engine behind it, the recorder playing a script in real time). The LIVE button, the go-live and loop keys and what they say,
// the one reload a stale recording asks for, the settings that change while the viewer is open, and a fuzz over the whole chain.
#include <string>
#include <utility>
#include <vector>
#include "core/ui/viewer.hpp"
#include "harness.hpp"
#include "rng.hpp"
#include "ui_live_rig.hpp"

using namespace ltl;
using namespace ltl::ui;
using ut::liveScript;

namespace {

constexpr double kScreenW = 569.0, kScreenH = 320.0;

// A viewer (with its fake host) on a real recording that is being written.
struct LiveViewer {
	ut::LiveRig lr;    // first: the viewer's session points into its view
	ut::FakeHost host;
	Viewer v;

	// `recordedMs` of the session are on disk before the viewer opens; `withLive` says whether the game's side gives the viewer the
	// report on the recording being written (it does whenever it has a hub).
	explicit LiveViewer(sim::Script sc, double recordedMs, ViewerConfig cfg = {}, bool withLive = true, std::uint64_t hubBytes = 256ull << 20)
		: lr(std::move(sc), recordedMs, SessionConfig{}, hubBytes, false), v(host, std::move(cfg)) {
		v.setScreen(Size{kScreenW, kScreenH});
		lr.openEngine(hubBytes);
		v.open();
		if (withLive) v.attach(*lr.view, lr.seekNow(), lr.liveStatus());
		else v.attach(*lr.view, lr.seekNow());
	}

	ViewerSession& s() { return *v.session(); }
	LiveState state() { return v.session() != nullptr ? s().liveState() : LiveState::Off; }
	bool following() { return state() == LiveState::Following; }
	const Layout& layout() const { return v.ui().layout(); }
	Vec2 c(Widget w) const { return layout().rect(w).center(); }
	bool click(Widget w) {
		const Vec2 p = c(w);
		const bool d = v.pointerDown(p, lr.now);
		const bool u = v.pointerUp(p, lr.now);
		return d && u;
	}
	double behind() { return lr.clk().end() - lr.clk().position(); }

	// One frame of the game: the recorder writes what happened in it, then the viewer's frame.
	view::FrameReport frame(double dt = 16.0, bool record = true) {
		lr.now += dt;
		++lr.frames;
		if (record) lr.recordUntil(lr.now - lr.base);
		v.beforeFrame(lr.now);
		lr.last = lr.view->frame(view::FrameInput{dt, lr.now, lr.vp});
		v.afterFrame(lr.last);
		return lr.last;
	}
	void run(int n, double dt = 16.0, bool record = true) {
		for (int i = 0; i < n; ++i) frame(dt, record);
	}
	template <class F>
	int runUntil(F done, int maxFrames = 2000, double dt = 16.0, bool record = true) {
		for (int i = 0; i < maxFrames; ++i) {
			if (done()) return i;
			frame(dt, record);
		}
		return done() ? maxFrames : -1;
	}
	bool runToFollowing(int maxFrames = 2000) { return runUntil([&] { return following(); }, maxFrames) >= 0; }
	const Chrome& chrome() { return v.chrome(lr.now); }
};

bool hasText(const DrawList& l, const std::string& s) {
	for (const DrawOp& op : l) {
		if (op.kind == DrawOp::Kind::Text && op.text.find(s) != std::string::npos) return true;
	}
	return false;
}

const DrawOp* rectWithBox(const DrawList& l, const Rect& r) {
	for (const DrawOp& o : l) {
		if (o.kind == DrawOp::Kind::Rect && o.box == r) return &o;
	}
	return nullptr;
}

bool reddish(Rgba c) { return c.r > c.g + 80 && c.r > c.b + 80; }

// Is there a line of this width with both ends inside the rectangle?
bool lineInside(const DrawList& l, const Rect& r, double width) {
	for (const DrawOp& o : l) {
		if (o.kind != DrawOp::Kind::Line || o.width != width) continue;
		if (r.contains(o.p[0]) && r.contains(o.p[1])) return true;
	}
	return false;
}

} // namespace

TEST(a_live_recording_gives_the_panel_a_live_button_in_place_of_fit_and_reload) {
	LiveViewer r(liveScript(21, 1, 500), 20000.0);
	REQUIRE(r.lr.openedLive);
	r.frame();
	CHECK(r.layout().visible(Widget::Live));
	CHECK(!r.layout().visible(Widget::Fit));
	CHECK(!r.layout().visible(Widget::Reload));
	CHECK(hasText(r.chrome().statics(), "LIVE"));
	CHECK(!hasText(r.chrome().statics(), "fit"));
	CHECK(r.state() != LiveState::Off);
	CHECK_EQ(r.host.reloads, 0);
	CHECK(r.host.notices.empty());
}

TEST(the_badge_is_red_while_following_and_the_button_goes_live_after_a_pause) {
	LiveViewer r(liveScript(22, 1, 500), 20000.0);
	REQUIRE(r.runToFollowing());
	r.frame();
	const DrawOp* on = rectWithBox(r.chrome().statics(), r.layout().rect(Widget::Live));
	REQUIRE(on != nullptr);
	CHECK(reddish(on->fill));
	// pause: the badge turns into a plain button, the recording grows on and the viewer stays where it is
	CHECK(r.click(Widget::Play));
	r.run(120);
	CHECK(r.state() == LiveState::Detached);
	CHECK(r.layout().visible(Widget::Live));
	const DrawOp* off = rectWithBox(r.chrome().statics(), r.layout().rect(Widget::Live));
	REQUIRE(off != nullptr);
	CHECK(!reddish(off->fill));
	CHECK(r.behind() > 1500.0);
	// the tip says how far behind
	r.v.pointerMove(r.c(Widget::Live), r.lr.now);
	CHECK(hasText(r.chrome().dynamics(), "Go live ("));
	// a click on it goes live: it catches up and follows again, with nothing to say about it
	CHECK(r.click(Widget::Live));
	CHECK(r.state() == LiveState::CatchingUp || r.state() == LiveState::Following);
	CHECK(r.runToFollowing());
	CHECK(r.behind() < 2000.0);
	CHECK(r.lr.clk().playing());
	CHECK(r.host.notices.empty());
	CHECK_EQ(r.host.reloads, 0);
}

TEST(the_go_live_key_does_what_the_button_does_and_the_loop_key_says_what_it_did) {
	LiveViewer r(liveScript(23, 1, 500), 20000.0);
	REQUIRE(r.runToFollowing());
	CHECK(r.v.action(Action::PlayPause));
	r.run(60);
	CHECK(r.state() == LiveState::Detached);
	CHECK(r.v.action(Action::GoLive));
	CHECK(r.state() == LiveState::CatchingUp);
	CHECK(r.host.notices.empty());   // going live is its own answer
	CHECK(r.runToFollowing());
	// the loop
	CHECK(!r.s().loop());
	CHECK(r.v.action(Action::ToggleLoop));
	CHECK(r.s().loop());
	REQUIRE_EQ(r.host.notices.size(), 1u);
	CHECK_EQ(r.host.notices[0], "Loop: on");
	r.frame();
	CHECK(lineInside(r.chrome().statics(), r.layout().rect(Widget::Play), 1.5));   // and the play button wears it
	CHECK(r.v.action(Action::ToggleLoop));
	CHECK(!r.s().loop());
	REQUIRE_EQ(r.host.notices.size(), 2u);
	CHECK_EQ(r.host.notices[1], "Loop: off");
	r.frame();
	CHECK(!lineInside(r.chrome().statics(), r.layout().rect(Widget::Play), 1.5));
}

TEST(a_recording_that_is_not_being_written_has_no_live_button_and_go_live_says_so) {
	LiveViewer r(liveScript(24, 1, 200), 1.0e9);   // all of it is recorded before the viewer opens
	REQUIRE(r.lr.recorderDone());
	REQUIRE(!r.lr.openedLive);
	r.run(5, 16.0, false);
	CHECK(r.state() == LiveState::Off);
	CHECK(!r.layout().visible(Widget::Live));
	CHECK(r.layout().visible(Widget::Fit));
	CHECK(r.layout().visible(Widget::Reload));
	CHECK(!hasText(r.chrome().statics(), "LIVE"));
	const double pos = r.lr.clk().position();
	CHECK(r.v.action(Action::GoLive));
	REQUIRE_EQ(r.host.notices.size(), 1u);
	CHECK_EQ(r.host.notices[0], "Not live: this recording is not being made right now.");
	CHECK_EQ(r.lr.clk().position(), pos);   // nothing moved
	CHECK_EQ(r.host.reloads, 0);
	// a viewer that was never told about a recording being written behaves the same
	LiveViewer q(liveScript(25, 1, 200), 5000.0, {}, false);
	q.run(5, 16.0, false);
	CHECK(q.state() == LiveState::Off);
	CHECK(!q.layout().visible(Widget::Live));
	CHECK(q.v.action(Action::GoLive));
	CHECK_EQ(q.host.notices.size(), 1u);
}

TEST(a_stale_recording_asks_the_host_to_reload_once_and_a_new_attach_may_ask_again) {
	LiveViewer r(liveScript(16, 2, 150), 15000.0);
	REQUIRE(r.lr.openedLive);
	CHECK_EQ(r.host.reloads, 0);
	int guard = 0;
	while (r.host.reloads == 0 && !r.lr.recorderDone() && guard++ < 100000) {
		r.lr.tee->playUnit();   // the recorder gets on, and the second session begins
		r.frame(16.0, false);
	}
	CHECK_EQ(r.host.reloads, 1);
	CHECK(r.s().liveStale());
	r.run(50, 16.0, false);
	CHECK_EQ(r.host.reloads, 1);   // once, not once per frame
	// the recording the viewer shows is a finished one now: no badge, fit and reload are back
	CHECK(r.state() == LiveState::Off);
	CHECK(!r.layout().visible(Widget::Live));
	CHECK(r.layout().visible(Widget::Fit));
	CHECK(r.layout().visible(Widget::Reload));
	// the reload button asks by hand, whenever the user likes
	CHECK(r.click(Widget::Reload));
	CHECK_EQ(r.host.reloads, 2);
	// a new session on the viewer: the latch is new too
	r.v.detach();
	r.v.attach(*r.lr.view, r.lr.seekNow(), r.lr.liveStatus());
	r.run(3, 16.0, false);
	CHECK_EQ(r.host.reloads, 3);
	r.run(30, 16.0, false);
	CHECK_EQ(r.host.reloads, 3);
}

TEST(a_hub_that_ran_out_of_memory_also_asks_for_a_reload_once) {
	LiveViewer r(liveScript(17), 5000.0, {}, true, 1);   // a bound that the first event breaks
	REQUIRE(r.lr.openedLive);
	r.run(120);
	CHECK(r.s().liveStale());
	CHECK_EQ(r.host.reloads, 1);
	r.run(60);
	CHECK_EQ(r.host.reloads, 1);
	CHECK(!r.layout().visible(Widget::Live));
}

TEST(the_end_of_a_live_recording_takes_the_badge_away_without_asking_for_a_reload) {
	LiveViewer r(liveScript(14, 1, 400), 20000.0);
	REQUIRE(r.runToFollowing());
	CHECK(r.layout().visible(Widget::Live));
	CHECK(r.runUntil([&] { return r.lr.recorderDone(); }, 20000) >= 0);
	r.run(3);
	CHECK(r.state() == LiveState::Off);
	CHECK(!r.layout().visible(Widget::Live));
	CHECK(r.layout().visible(Widget::Fit));
	CHECK(r.layout().visible(Widget::Reload));
	CHECK(!hasText(r.chrome().statics(), "LIVE"));
	CHECK_EQ(r.host.reloads, 0);   // the recording is simply finished, what was shown is complete
	CHECK(r.host.notices.empty());
}

TEST(settings_that_change_while_the_viewer_is_open_apply_at_once) {
	LiveViewer r(liveScript(26, 1, 800), 20000.0);
	REQUIRE(r.runToFollowing());
	r.run(300);
	CHECK(r.following());
	CHECK(r.behind() > 200.0 && r.behind() < 1500.0);   // about the default lag (a second) behind
	// a longer lag: the viewer stays where it is until the recording has moved on, then follows from further away
	ViewerConfig c;
	c.session.live.lagMs = 4000.0;
	r.v.applyConfig(c);
	r.run(600);
	CHECK(r.following());
	CHECK(r.behind() > 3000.0 && r.behind() < 5000.0);
	// the loop is a setting too
	CHECK(!r.s().loop());
	c.session.loop = true;
	r.v.applyConfig(c);
	CHECK(r.s().loop());
	c.session.loop = false;
	r.v.applyConfig(c);
	CHECK(!r.s().loop());
	// and so is the window button
	r.frame();
	CHECK(r.layout().visible(Widget::Window));
	c.ui.windowButton = false;
	r.v.applyConfig(c);
	r.frame();
	CHECK(!r.layout().visible(Widget::Window));
	c.ui.windowButton = true;
	r.v.applyConfig(c);
	r.frame();
	CHECK(r.layout().visible(Widget::Window));
	// none of that ended the recording, moved the host or made a noise
	CHECK(r.following());
	CHECK_EQ(r.host.reloads, 0);
	CHECK(r.host.notices.empty());
	CHECK_EQ(r.lr.diffFromOracle(), "");
}

TEST(a_configuration_that_switches_following_off_is_taken_while_the_viewer_is_open) {
	// Paused, dropped at the live edge and resumed: with the setting on, the viewer follows again by itself ...
	auto pausedDroppedAtTheEndAndResumed = [](LiveViewer& r) {
		r.v.action(Action::PlayPause);   // paused: detached
		r.run(10);
		const Rect t = r.layout().track;
		const double y = t.center().y;
		r.v.pointerDown(Vec2{t.x0 + t.width() * 0.5, y}, r.lr.now);
		r.frame();
		r.v.pointerMove(Vec2{t.x1, y}, r.lr.now);
		r.frame();
		r.v.pointerUp(Vec2{t.x1, y}, r.lr.now);
		r.run(5);
		CHECK(r.state() == LiveState::Detached);   // it was paused, so the drop does not resume
		r.v.action(Action::PlayPause);
		r.run(5);
	};
	LiveViewer on(liveScript(13), 30000.0);
	REQUIRE(on.runToFollowing());
	pausedDroppedAtTheEndAndResumed(on);
	CHECK(on.state() == LiveState::Following);
	// ... and with it switched off while the viewer is open, it does not (the button still goes live)
	LiveViewer off(liveScript(13), 30000.0);
	REQUIRE(off.runToFollowing());
	ViewerConfig c;
	c.session.live.follow = false;
	off.v.applyConfig(c);
	CHECK(off.state() == LiveState::Following);   // a viewer that is following is not thrown off by it
	pausedDroppedAtTheEndAndResumed(off);
	CHECK(off.state() == LiveState::Detached);
	CHECK(off.layout().visible(Widget::Live));
	CHECK(off.click(Widget::Live));
	CHECK(off.state() == LiveState::CatchingUp);
	CHECK(off.runToFollowing(600));
	CHECK_EQ(off.lr.diffFromOracle(), "");
}

TEST(the_time_line_of_a_growing_recording_is_rebuilt_at_most_every_400_ms_and_whole_when_it_ends) {
	struct Build {
		double at;
		std::size_t bookmarks;
	};
	int folded = 0, bookmarkFrames = 0;
	for (int run = 0; run < vt::runs(6); ++run) {
		LiveViewer r(liveScript(static_cast<std::uint64_t>(100 + run), 1, 150), 5000.0);
		if (!r.lr.openedLive) continue;
		std::vector<Build> builds;
		std::uint64_t rev = 0, lastTotal = 0;
		double lastBuildAt = r.lr.now;
		std::size_t lastBookmarks = r.lr.engine->timeline().bookmarks.size();
		int totalChanges = 0;
		bool ended = false;
		for (int i = 0; i < 40000 && !ended; ++i) {
			r.frame();
			const bool wasLive = r.state() != LiveState::Off;
			r.chrome();
			const std::uint64_t total = r.lr.engine->timeline().total();
			if (total != lastTotal) {
				++totalChanges;
				lastTotal = total;
			}
			const std::size_t bookmarks = r.lr.engine->timeline().bookmarks.size();
			const bool rebuilt = r.v.chromeInput().scrubberRevision != rev;
			if (rebuilt) {
				rev = r.v.chromeInput().scrubberRevision;
				lastBuildAt = r.lr.now;
				if (wasLive) builds.push_back(Build{r.lr.now, bookmarks});
			}
			// what is put off waits for its turn, not for ever: the line is never more than 400 ms behind the recording
			if (wasLive && r.v.scrubber().totalRecording != total) CHECK(r.lr.now - lastBuildAt < 400.0);
			if (wasLive && bookmarks != lastBookmarks) {
				++bookmarkFrames;
				CHECK(rebuilt);   // a new bookmark is not put off: it is a mark on the line, not a change of scale
			}
			lastBookmarks = bookmarks;
			ended = !wasLive;
		}
		REQUIRE(ended);
		REQUIRE(builds.size() >= 5);
		// growth alone is rebuilt at most every 400 ms
		for (std::size_t i = 1; i < builds.size(); ++i) {
			if (builds[i].bookmarks == builds[i - 1].bookmarks) CHECK(builds[i].at - builds[i - 1].at >= 400.0);
		}
		folded += totalChanges > static_cast<int>(builds.size()) ? 1 : 0;
		// the frame in which the recording ended: the line is the whole recording at once, not what it was up to 400 ms ago
		CHECK_EQ(r.v.scrubber().totalRecording, r.lr.engine->timeline().total());
		CHECK_EQ(r.lr.diffFromOracle(), "");
	}
	CHECK(folded > 0);          // so there were changes that were put off
	CHECK(bookmarkFrames > 0);  // and bookmarks that were not
}

TEST(a_panel_that_changes_size_gets_a_time_line_of_its_new_width_at_once_while_the_recording_grows) {
	LiveViewer r(liveScript(130, 1, 300), 15000.0);
	REQUIRE(r.lr.openedLive);
	REQUIRE(r.runToFollowing());
	r.run(20);
	r.chrome();
	// a moment in which growth is waiting for its turn: the line is a little behind the recording
	REQUIRE(r.runUntil([&] { r.chrome(); return r.v.scrubber().totalRecording != r.lr.engine->timeline().total(); }, 600) >= 0);
	const double before = r.v.scrubber().width;
	r.v.setMode(Mode::Fullscreen);
	r.chrome();
	CHECK(r.layout().track.width() > before + 50.0);
	CHECK_EQ(r.v.scrubber().width, r.layout().track.width());
}

TEST(a_clock_that_went_backwards_does_not_hold_the_time_line_back) {
	LiveViewer r(liveScript(131, 1, 300), 15000.0);
	REQUIRE(r.lr.openedLive);
	REQUIRE(r.runToFollowing());
	r.run(20);
	r.chrome();
	REQUIRE(r.runUntil([&] { r.chrome(); return r.v.scrubber().totalRecording != r.lr.engine->timeline().total(); }, 600) >= 0);
	r.v.chrome(r.lr.now - 10'000.0);  // the host's clock was set back: the age of the line cannot be told
	CHECK_EQ(r.v.scrubber().totalRecording, r.lr.engine->timeline().total());
}

TEST(random_use_of_the_live_viewer_keeps_the_panel_and_the_replay_honest) {
	for (int run = 0; run < vt::runs(8); ++run) {
		Rng rng(static_cast<std::uint64_t>(900 + run));
		ViewerConfig cfg;
		cfg.session.live.follow = rng.chance(0.8);
		cfg.session.live.lagMs = static_cast<double>(rng.below(3000));
		cfg.session.live.catchUpSpeed = 4.0 + static_cast<double>(rng.below(60));
		LiveViewer r(liveScript(static_cast<std::uint64_t>(400 + run), 1, 400, run % 3 == 0), static_cast<double>(rng.below(30000)), cfg);
		if (!r.lr.openedLive) continue;
		r.lr.seekCostMs = rng.chance(0.5) ? 0.0 : 25.0;
		int manualReloads = 0;
		const double dts[] = {8.0, 16.0, 16.0, 33.0, 50.0};
		for (int step = 0; step < 120; ++step) {
			switch (rng.below(20)) {
				case 0: r.click(Widget::Play); break;
				case 1: if (r.layout().visible(Widget::Live)) r.click(Widget::Live); break;
				case 2: r.click(Widget::Faster); break;
				case 3: r.click(Widget::Slower); break;
				case 4: r.v.action(Action::GoLive); break;
				case 5: r.v.action(Action::ToggleLoop); break;
				case 6: r.v.action(Action::PlayPause); break;
				case 7: r.v.action(Action::GoToEnd); break;
				case 8: r.v.action(Action::JumpBack); break;
				case 9: r.v.action(Action::CameraNext); break;
				case 10: r.v.action(Action::ToggleFullscreen); break;
				case 11: r.v.action(Action::ToggleCollapse); break;
				case 12: {
					const Rect& t = r.layout().track;
					if (t.isEmpty()) break;
					const double y = t.center().y;
					r.v.pointerDown(Vec2{t.x0 + t.width() * 0.5, y}, r.lr.now);
					r.frame();
					r.v.pointerMove(Vec2{t.x0 + t.width() * static_cast<double>(rng.below(1001)) / 1000.0, y}, r.lr.now);
					r.frame();
					r.v.pointerUp(Vec2{t.x0 + t.width() * static_cast<double>(rng.below(1001)) / 1000.0, y}, r.lr.now);
					break;
				}
				case 13: {
					ViewerConfig c = cfg;
					c.session.live.follow = rng.chance(0.7);
					c.session.live.lagMs = static_cast<double>(rng.below(4000));
					c.session.loop = rng.chance(0.3);
					c.ui.windowButton = rng.chance(0.5);
					r.v.applyConfig(c);
					break;
				}
				case 14:
					if (r.layout().visible(Widget::Reload)) {
						r.click(Widget::Reload);
						++manualReloads;
					}
					break;
				default: break;
			}
			const int n = 1 + static_cast<int>(rng.below(30));
			const bool record = rng.chance(0.85);
			for (int i = 0; i < n; ++i) {
				r.frame(dts[rng.below(5)], record);
				const LiveState st = r.state();
				replay::PlaybackClock& clk = r.lr.clk();
				CHECK(clk.position() >= 0.0);
				CHECK(clk.position() <= clk.end() + 1e-9);
				CHECK_EQ(clk.speedOverridden(), st == LiveState::CatchingUp);
				CHECK_EQ(clk.endBehavior() == replay::EndBehavior::Hold, st != LiveState::Off);
				CHECK(!r.s().failed());
				// the panel says what the session says: the badge is there while the recording is being written (and the controls are shown)
				if (!r.v.collapsed()) CHECK_EQ(r.layout().visible(Widget::Live), st != LiveState::Off);
				else CHECK(!r.layout().visible(Widget::Live));
				const Chrome& ch = r.chrome();
				CHECK_EQ(hasText(ch.statics(), "LIVE"), r.layout().visible(Widget::Live));
				CHECK(r.layout().visible(Widget::Fit) != r.layout().visible(Widget::Live) || r.v.collapsed());
				CHECK(r.host.reloads <= manualReloads + 1);   // the one a stale recording asks for, and the user's own
			}
			if (step % 6 == 0) CHECK_EQ(r.lr.diffFromOracle(), "");
		}
		CHECK_EQ(r.lr.diffFromOracle(), "");
	}
}
