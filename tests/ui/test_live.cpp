// Phase 7 tests: the viewer's transport on a recording that is still being written (a real writer, hub and engine, the recorder playing
// a script in real time), and the loop of a finished one.
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "core/ui/session.hpp"
#include "harness.hpp"
#include "rng.hpp"
#include "ui_live_rig.hpp"

using namespace ltl;
using namespace ltl::ui;
using ut::LiveRig;
using ut::liveScript;

namespace {

double totalOf(const sim::Script& sc) { return static_cast<double>(rp::Oracle(sc).total()); }

// The first stretch of the script (session time) in which nothing happens for at least `minMs`.
struct Gap {
	double start = 0.0, end = 0.0;
	bool found = false;
};
Gap firstGap(const sim::Script& sc, double minMs) {
	Gap g;
	double prev = 0.0;
	for (const sim::Step& s : sc.steps) {
		if (s.isKeyframe) continue;
		const double t = static_cast<double>(s.event.t);
		if (t - prev >= minMs) {
			g.start = prev;
			g.end = t;
			g.found = true;
			return g;
		}
		prev = (std::max)(prev, t);
	}
	return g;
}

constexpr double kLag = 1000.0;

} // namespace

TEST(a_live_viewer_catches_up_at_32x_and_then_follows_about_a_second_behind) {
	for (std::uint64_t seed = 1; seed <= 4; ++seed) {
		LiveRig r(liveScript(seed), 30000.0);
		REQUIRE(r.openedLive);
		REQUIRE(totalOf(r.script) > 60000.0);
		ViewerSession& s = *r.session;
		CHECK(s.liveState() == LiveState::CatchingUp);
		CHECK(r.clk().playing());
		CHECK(r.clk().endBehavior() == replay::EndBehavior::Hold);
		CHECK(s.transport().live == LiveState::CatchingUp);
		r.frame();
		CHECK(r.clk().speedOverridden());
		CHECK_EQ(r.clk().effectiveSpeed(), 32.0);
		CHECK_EQ(s.transport().speed, 32.0);  // what is shown is what plays
		CHECK_EQ(r.clk().speed(), 1.0);       // the viewer's own speed is untouched
		CHECK(r.clk().hasCeiling());

		const int took = r.runUntil([&] { return r.following(); }, 1000);
		REQUIRE(took >= 0);
		CHECK(took > 20);   // a fast-forward, not a jump: 30 s at 32x is about a second
		CHECK(took < 200);
		CHECK(!r.clk().speedOverridden());
		CHECK_EQ(s.transport().speed, 1.0);
		CHECK(s.transport().live == LiveState::Following);

		// following: the distance holds, and it is a steady one (no flapping between following and catching up)
		int inFollowing = 0, n = 0;
		double sum = 0.0, worst = 0.0;
		for (int i = 0; i < 800; ++i) {
			r.frame();
			++n;
			if (r.following()) ++inFollowing;
			sum += r.behind();
			worst = (std::max)(worst, r.behind());
			if (i % 40 == 0) CHECK_EQ(r.diffFromOracle(), "");
		}
		CHECK(inFollowing * 100 >= n * 95);
		CHECK(worst <= kLag + LiveFollower::kSlipMs + 250.0);
		CHECK(sum / n >= 300.0);
		CHECK(sum / n <= kLag + 150.0);
		const TransportInfo t = s.transport();
		CHECK(t.live == LiveState::Following);
		CHECK(t.totalMs >= t.positionMs);
		CHECK(t.liveBehindMs == t.totalMs - t.positionMs);
		CHECK(r.session->seeks() <= 2);  // following is playing, not seeking
	}
}

TEST(the_catch_up_starts_with_the_session_being_recorded) {
	LiveRig r(liveScript(21, 2, 300), 0.0, {}, 256ull << 20, false);
	do { r.tee->playUnit(); } while (r.tee->sessionOpen());  // the first session is over
	for (int i = 0; i < 30; ++i) r.tee->playUnit();           // the second is being recorded
	r.base = r.now - static_cast<double>(r.tee->lastT());
	r.openViewer({});
	REQUIRE(r.openedLive);
	const replay::Timeline& tl = r.engine->timeline();
	REQUIRE(tl.sessions.size() == 2);
	REQUIRE(tl.sessions[1].rtStart > 0);
	r.frame();
	CHECK(r.engine->position().recording >= tl.sessions[1].rtStart);  // not from the start of the recording
	CHECK(r.runToFollowing());
	CHECK_EQ(r.diffFromOracle(), "");
}

TEST(a_quiet_recording_is_followed_to_its_last_edit) {
	const sim::Script sc = liveScript(3, 1, 500, true);  // with idle gaps and pauses
	const Gap gap = firstGap(sc, 6000.0);
	REQUIRE(gap.found);
	LiveRig r(sc, (std::max)(0.0, gap.start - 8000.0));
	REQUIRE(r.openedLive);
	REQUIRE(r.runToFollowing());
	// nothing happens in the level: the playhead goes up to the last edit instead of staying a second short of it
	r.runUntil([&] { return r.now - r.base >= gap.start + 4000.0; }, 20000);
	CHECK(r.following());
	CHECK(r.behind() < 120.0);
	CHECK_EQ(r.diffFromOracle(), "");
	// and when the recording goes on, so does the viewer
	r.runUntil([&] { return r.now - r.base >= gap.end + 3000.0; }, 20000);
	CHECK(r.following());
	CHECK(r.behind() <= kLag + LiveFollower::kSlipMs + 250.0);
	CHECK_EQ(r.diffFromOracle(), "");
}

TEST(pausing_detaches_and_go_live_catches_up_again) {
	LiveRig r(liveScript(5), 20000.0);
	REQUIRE(r.runToFollowing());
	r.run(60);
	ViewerSession& s = *r.session;
	s.togglePlay();
	CHECK(s.liveState() == LiveState::Detached);
	CHECK(s.transport().live == LiveState::Detached);
	r.run(3);
	CHECK(!r.clk().playing());
	CHECK(!r.clk().speedOverridden());
	CHECK(!r.clk().hasCeiling());
	const double pausedAt = r.clk().position();
	r.run(150);  // 2.4 s: the recording grows, the playhead does not
	CHECK_EQ(r.clk().position(), pausedAt);
	CHECK(r.behind() > 2000.0);
	CHECK(s.transport().liveBehindMs > 2000);

	s.togglePlay();
	r.run(60);
	CHECK(r.clk().playing());
	CHECK(s.liveState() == LiveState::Detached);  // at 1x it never makes up two seconds
	CHECK(r.behind() > 2000.0);

	s.goLive();
	CHECK(s.liveState() == LiveState::CatchingUp);
	CHECK(r.runToFollowing(400));
	CHECK(r.behind() <= kLag + LiveFollower::kSlipMs + 250.0);
	CHECK(r.clk().playing());
	CHECK_EQ(r.diffFromOracle(), "");
}

TEST(a_drag_on_the_time_line_detaches_and_a_drop_at_the_end_follows_again) {
	LiveRig r(liveScript(6), 40000.0);
	REQUIRE(r.runToFollowing());
	r.run(30);
	ViewerSession& s = *r.session;
	s.scrubBegin();
	CHECK(s.liveState() == LiveState::Detached);
	s.scrubTo(0.3);
	r.frame();
	r.frame();
	s.scrubEnd(0.3);
	r.run(10);
	CHECK(s.liveState() == LiveState::Detached);
	CHECK(r.clk().playing());  // it resumed where the drag ended
	CHECK(r.behind() > 5000.0);
	CHECK(!r.clk().hasCeiling());

	s.scrubBegin();
	s.scrubTo(0.999);
	r.frame();
	s.scrubEnd(1.0);
	r.run(10);
	CHECK(s.liveState() == LiveState::Following);  // dropped at the end: it follows again
	CHECK(r.behind() <= kLag + 250.0);
	CHECK_EQ(r.diffFromOracle(), "");
}

TEST(a_jump_back_is_not_undone_by_the_follower) {
	LiveRig r(liveScript(7), 40000.0);
	r.seekCostMs = 30.0;  // a seek takes a couple of frames: the follower sees the playhead before the jump landed
	REQUIRE(r.runToFollowing());
	r.run(30);
	ViewerSession& s = *r.session;
	const double before = r.clk().position();
	s.jump(-5000.0);
	CHECK(s.liveState() == LiveState::Detached);
	int engaged = 0;
	for (int i = 0; i < 200; ++i) {
		r.frame();
		if (s.liveState() != LiveState::Detached) ++engaged;
	}
	CHECK_EQ(engaged, 0);
	CHECK(r.behind() > 5000.0);
	CHECK(r.clk().position() < before);
	CHECK(r.clk().playing());
	CHECK(!r.clk().speedOverridden());

	// a jump forward past the end lands at the end: following again
	s.jump(1e9);
	r.run(40);
	CHECK(s.liveState() == LiveState::Following);
	CHECK_EQ(r.diffFromOracle(), "");
}

TEST(a_speed_below_1x_detaches_because_it_can_never_keep_up) {
	LiveRig r(liveScript(8), 30000.0);
	REQUIRE(r.runToFollowing());
	r.run(30);
	ViewerSession& s = *r.session;
	s.slowDown();  // 0.5x
	r.frame();
	CHECK(s.liveState() == LiveState::Detached);
	CHECK_EQ(s.transport().speed, 0.5);
	r.run(120);
	s.speedUp();   // back to 1x: it is too far behind to follow again by itself
	r.run(30);
	CHECK(s.liveState() == LiveState::Detached);
	CHECK(r.behind() > kLag + 400.0);
	s.goLive();
	CHECK(r.runToFollowing(400));
	CHECK_EQ(r.clk().speed(), 1.0);
}

TEST(go_live_raises_a_speed_below_1x_to_1x_and_plays) {
	LiveRig r(liveScript(9), 30000.0);
	REQUIRE(r.runToFollowing());
	ViewerSession& s = *r.session;
	s.slowDown();
	s.slowDown();  // 0.25x
	r.run(5);
	s.togglePlay();
	r.run(5);
	CHECK(!r.clk().playing());
	s.goLive();
	CHECK_EQ(r.clk().speed(), 1.0);
	CHECK(r.clk().playing());
	CHECK(r.runToFollowing(400));
}

TEST(the_end_key_of_a_live_recording_goes_live) {
	LiveRig r(liveScript(10), 40000.0);
	REQUIRE(r.runToFollowing());
	ViewerSession& s = *r.session;
	s.jump(-10000.0);
	r.run(30);
	CHECK(s.liveState() == LiveState::Detached);
	s.goToEnd();
	CHECK(s.liveState() == LiveState::CatchingUp);
	CHECK(r.runToFollowing(400));
	CHECK(r.behind() <= kLag + LiveFollower::kSlipMs + 250.0);
	CHECK_EQ(r.diffFromOracle(), "");
}

TEST(go_live_when_already_there_does_not_seek) {
	LiveRig r(liveScript(11), 30000.0);
	REQUIRE(r.runToFollowing());
	r.run(60);
	const std::uint64_t seeks = r.session->seeks();
	r.session->goLive();
	r.run(10);
	CHECK(r.following());
	CHECK_EQ(r.session->seeks(), seeks);
}

TEST(without_follow_the_viewer_opens_like_a_finished_recording_and_only_the_live_button_goes_live) {
	SessionConfig sc;
	sc.live.follow = false;
	LiveRig r(liveScript(12), 30000.0, sc);
	REQUIRE(r.openedLive);
	ViewerSession& s = *r.session;
	CHECK(s.liveState() == LiveState::Detached);
	CHECK(!r.clk().playing());
	CHECK_EQ(r.clk().position(), 0.0);
	CHECK(r.clk().endBehavior() == replay::EndBehavior::Hold);
	r.run(30);
	CHECK_EQ(r.clk().position(), 0.0);  // the recording grows, the viewer does not move
	CHECK(s.liveState() == LiveState::Detached);

	// played to the live edge by hand, it still does not follow
	s.scrubBegin();
	s.scrubTo(1.0);
	r.frame();
	s.scrubEnd(1.0);
	r.run(5);
	s.togglePlay();
	r.run(60);
	CHECK(r.clk().playing());
	CHECK(s.liveState() == LiveState::Detached);

	s.goLive();
	CHECK(s.liveState() == LiveState::CatchingUp);
	CHECK(r.runToFollowing(400));
}

TEST(with_follow_a_viewer_played_up_to_the_live_edge_follows_by_itself) {
	LiveRig r(liveScript(13), 30000.0);
	REQUIRE(r.runToFollowing());
	ViewerSession& s = *r.session;
	s.togglePlay();  // paused: detached
	r.run(10);
	s.scrubBegin();
	s.scrubTo(1.0);
	r.frame();
	s.scrubEnd(1.0);
	r.run(5);
	CHECK(s.liveState() == LiveState::Detached);  // it was paused, so the drop does not resume
	s.togglePlay();
	r.run(5);
	CHECK(s.liveState() == LiveState::Following);
}

TEST(the_end_of_a_live_recording_makes_it_a_finished_one) {
	LiveRig r(liveScript(14, 1, 400), 20000.0);
	REQUIRE(totalOf(r.script) > 45000.0);
	REQUIRE(r.runToFollowing());
	ViewerSession& s = *r.session;
	CHECK(r.runUntil([&] { return r.recorderDone(); }, 20000) >= 0);  // the session is closed
	r.frame();
	CHECK(s.liveState() == LiveState::Off);
	CHECK(s.transport().live == LiveState::Off);
	CHECK(s.transport().liveBehindMs == 0);
	CHECK(r.clk().endBehavior() == replay::EndBehavior::Stop);
	CHECK(!r.clk().speedOverridden());
	CHECK(!r.clk().hasCeiling());
	CHECK(r.engine->timeline().sessions.back().complete);
	CHECK_EQ(static_cast<double>(r.engine->timeline().total()), totalOf(r.script));
	CHECK(!s.liveStale());
	CHECK(!s.failed());
	// what was left to play is played, and the clock stops at the end like a finished recording's
	CHECK(r.runUntil([&] { return !r.clk().playing(); }, 3000, 16.0, false) >= 0);
	CHECK(r.clk().atEnd());
	CHECK_EQ(r.diffFromOracle(), "");
	r.run(5, 16.0, false);
	CHECK(!r.clk().playing());
}

TEST(a_detached_viewer_that_is_at_the_end_when_the_recording_ends_just_stops) {
	LiveRig r(liveScript(15, 1, 400), 20000.0);
	REQUIRE(r.runToFollowing());
	r.session->togglePlay();
	r.run(3);
	CHECK(r.runUntil([&] { return r.recorderDone(); }, 20000) >= 0);
	r.run(5);
	CHECK(r.session->liveState() == LiveState::Off);
	CHECK(!r.clk().playing());  // it was paused and stays paused
	CHECK(r.clk().endBehavior() == replay::EndBehavior::Stop);
}

TEST(another_session_makes_the_viewer_ask_for_a_reload) {
	LiveRig r(liveScript(16, 2, 150), 15000.0);
	REQUIRE(r.openedLive);
	ViewerSession& s = *r.session;
	CHECK(!s.liveStale());
	int guard = 0;
	while (!s.liveStale() && !r.recorderDone() && guard++ < 100000) {
		r.tee->playUnit();
		r.frame(16.0, false);
	}
	CHECK(s.liveStale());
	CHECK(s.liveState() == LiveState::Off);
	CHECK(r.clk().endBehavior() == replay::EndBehavior::Stop);
	CHECK(!s.failed());
}

TEST(a_hub_that_ran_out_of_memory_makes_the_viewer_ask_for_a_reload) {
	LiveRig r(liveScript(17), 5000.0, {}, 1);  // a bound that the first event breaks
	REQUIRE(r.openedLive);
	ViewerSession& s = *r.session;
	CHECK(!s.liveStale());
	r.run(120);
	CHECK(s.liveStale());
	CHECK(s.liveState() == LiveState::Off);
	CHECK(!s.failed());
}

TEST(a_recording_opened_between_sessions_is_not_live_and_asks_for_a_reload_when_one_begins) {
	LiveRig r(liveScript(18, 2, 120), 0.0, {}, 256ull << 20, false);
	do { r.tee->playUnit(); } while (r.tee->sessionOpen());
	r.openViewer({});
	REQUIRE(!r.openedLive);
	ViewerSession& s = *r.session;
	CHECK(s.liveState() == LiveState::Off);
	CHECK(r.clk().endBehavior() == replay::EndBehavior::Stop);
	r.run(5, 16.0, false);
	CHECK(!s.liveStale());
	r.tee->playUnit();  // the second session begins
	r.frame(16.0, false);
	CHECK(s.liveStale());
	CHECK(s.liveState() == LiveState::Off);
}

TEST(a_recording_that_cannot_be_read_stops_the_replay_and_says_so) {
	LiveRig r(liveScript(19), 20000.0, {}, 256ull << 20, true, true);
	REQUIRE(r.runToFollowing());
	ViewerSession& s = *r.session;
	for (auto& f : r.flaky) f->failEvents = true;
	r.run(60);
	CHECK(s.failed());
	CHECK(!s.failure().empty());
	CHECK(s.liveState() == LiveState::Off);
	CHECK(!r.clk().playing());
	CHECK(!r.clk().speedOverridden());
	CHECK(!r.clk().hasCeiling());
	for (auto& f : r.flaky) f->failEvents = false;
	r.run(30);
	CHECK(s.failed());  // for good, until it is opened again
	CHECK(!r.clk().playing());
}

TEST(a_new_lag_takes_effect_while_following) {
	LiveRig r(liveScript(20), 30000.0);
	REQUIRE(r.runToFollowing());
	r.run(200);
	SessionConfig c = r.session->config();
	c.live.lagMs = 4000.0;
	r.session->setConfig(c);
	r.run(500);
	CHECK(r.following());
	CHECK(r.behind() >= 2500.0);
	CHECK(r.behind() <= 4000.0 + LiveFollower::kSlipMs + 250.0);
	CHECK_EQ(r.diffFromOracle(), "");
}

TEST(a_finished_recording_is_not_live) {
	ut::Playback p(ut::smallScript(31));
	SessionConfig sc;
	ViewerSession& s = p.makeSession(sc);
	CHECK(s.liveState() == LiveState::Off);
	CHECK(p.engine->clock().endBehavior() == replay::EndBehavior::Stop);
	s.togglePlay();
	p.frames_(10);
	const TransportInfo t = s.transport();
	CHECK(t.live == LiveState::Off);
	CHECK_EQ(t.liveBehindMs, std::uint64_t{0});
	CHECK(!p.engine->clock().speedOverridden());
	CHECK(!p.engine->clock().hasCeiling());
	s.goLive();  // nothing to go to
	s.goToEnd();
	p.frames_(3);
	CHECK(s.liveState() == LiveState::Off);
	CHECK_EQ(p.fraction(), 1.0);  // and the end key is still the end of the recording
}

// ---- loop

TEST(loop_starts_a_finished_recording_again_when_it_has_played_to_its_end) {
	ut::Playback p(ut::smallScript(32));
	SessionConfig sc;
	sc.loop = true;
	ViewerSession& s = p.makeSession(sc);
	CHECK(s.loop());
	CHECK(s.transport().loop);
	p.engine->clock().setSpeed(64.0);
	s.togglePlay();
	int wraps = 0;
	double prev = 0.0;
	for (int i = 0; i < 6000 && wraps < 3; ++i) {
		p.frame();
		const double f = p.fraction();
		if (f + 0.5 < prev) ++wraps;
		prev = f;
	}
	CHECK(wraps >= 3);
	CHECK(p.engine->clock().playing());
	CHECK_EQ(p.check(), "");
}

TEST(without_loop_a_finished_recording_stops_at_its_end) {
	ut::Playback p(ut::smallScript(33));
	ViewerSession& s = p.makeSession();
	CHECK(!s.loop());
	p.engine->clock().setSpeed(64.0);
	s.togglePlay();
	p.frames_(3000);
	CHECK(!p.engine->clock().playing());
	CHECK_EQ(p.fraction(), 1.0);
}

TEST(a_recording_the_user_left_at_its_end_does_not_start_again) {
	ut::Playback p(ut::smallScript(34));
	SessionConfig sc;
	sc.loop = true;
	ViewerSession& s = p.makeSession(sc);
	s.goToEnd();  // paused, and the user goes to the end
	p.frames_(100);
	CHECK(!p.engine->clock().playing());
	CHECK_EQ(p.fraction(), 1.0);
	// a drag to the end of a recording that was paused stays there as well
	s.goToStart();
	p.frames_(3);
	s.scrubBegin();
	s.scrubTo(1.0);
	p.frame();
	s.scrubEnd(1.0);
	p.frames_(100);
	CHECK(!p.engine->clock().playing());
	CHECK_EQ(p.fraction(), 1.0);
}

TEST(the_loop_can_be_switched_by_key_and_the_setting_wins_when_it_changes) {
	ut::Playback p(ut::smallScript(35));
	ViewerSession& s = p.makeSession();
	CHECK(!s.loop());
	s.toggleLoop();
	CHECK(s.loop());
	CHECK(s.transport().loop);
	SessionConfig c = s.config();
	s.setConfig(c);  // the setting did not change: the key's choice stays
	CHECK(s.loop());
	c.loop = true;
	s.setConfig(c);  // it did: it wins
	CHECK(s.loop());
	s.toggleLoop();
	CHECK(!s.loop());
	s.setConfig(c);  // unchanged again
	CHECK(!s.loop());
	c.loop = false;
	s.setConfig(c);
	CHECK(!s.loop());
	s.setLoop(true);
	CHECK(s.loop());
	s.toggleLoop();
	CHECK(!s.loop());
}

TEST(a_live_recording_does_not_loop) {
	SessionConfig sc;
	sc.loop = true;
	LiveRig r(liveScript(36), 30000.0, sc);
	REQUIRE(r.runToFollowing());
	double lowest = 1e18;
	for (int i = 0; i < 600; ++i) {
		r.frame();
		lowest = (std::min)(lowest, r.clk().position());
	}
	CHECK(lowest > 10000.0);  // never back at the start
	CHECK(r.following());
}

// ---- what the mutation run found missing: the keys that leave "live", go-live's guards, and the edges of the loop

namespace {

// Plays a finished recording at 64x until the clock stops at its end (the frame in which it does is the last one run); false if it never does.
bool playToEnd(ut::Playback& p, int maxFrames = 4000) {
	p.engine->clock().setSpeed(64.0);
	for (int i = 0; i < maxFrames; ++i) {
		p.frame();
		if (p.engine->clock().atEnd()) return true;
	}
	return false;
}

} // namespace

TEST(a_session_opened_on_a_recording_that_is_already_stale_says_so_before_its_first_frame) {
	ut::Playback p(ut::smallScript(41));
	LiveStatus stale;
	stale.stale = true;
	ViewerSession a(*p.view, [] { return 0.0; }, SessionConfig{}, [&] { return stale; });
	CHECK(a.liveStale());
	CHECK(a.liveState() == LiveState::Off);
	LiveStatus fine;
	ViewerSession b(*p.view, [] { return 0.0; }, SessionConfig{}, [&] { return fine; });
	CHECK(!b.liveStale());
}

TEST(a_failed_viewer_does_not_go_on_asking_the_recording_for_news) {
	LiveRig r(liveScript(49, 2, 150), 15000.0, {}, 256ull << 20, true, true);
	REQUIRE(r.openedLive);
	ViewerSession& s = *r.session;
	for (auto& f : r.flaky) f->failEvents = true;
	r.run(60);
	REQUIRE(s.failed());
	REQUIRE(!s.liveStale());
	// the recording goes on, another session begins: a stopped viewer is not told, it shows what happened to it until it is opened again
	int guard = 0;
	while (!r.recorderDone() && guard++ < 100000) {
		r.tee->playUnit();
		r.frame(16.0, false);
	}
	REQUIRE(r.recorderDone());
	CHECK(s.failed());
	CHECK(!s.liveStale());
}

TEST(the_start_key_and_the_bookmark_keys_leave_live_following_and_stay_away) {
	LiveRig r(ut::withBookmarks(liveScript(42), 400), 40000.0);  // a bookmark after nearly every event
	REQUIRE(r.runToFollowing());
	r.run(60);
	ViewerSession& s = *r.session;
	REQUIRE(r.following());

	s.goToStart();
	CHECK(s.liveState() == LiveState::Detached);
	r.run(30);
	CHECK(s.liveState() == LiveState::Detached);
	CHECK(r.clk().position() < 2000.0);  // it is not hurrying back

	s.goLive();
	REQUIRE(r.runToFollowing(600));
	r.run(30);
	REQUIRE(r.following());
	std::uint64_t rt = 0;
	REQUIRE(ui::previousBookmark(r.engine->timeline(), r.engine->position().recording, rt));
	s.previousBookmark();
	CHECK(s.liveState() == LiveState::Detached);
	r.run(90);
	CHECK(s.liveState() == LiveState::Detached);
	CHECK(r.behind() > 1500.0);

	s.goLive();
	REQUIRE(r.runToFollowing(600));
	r.run(30);
	REQUIRE(r.following());
	bool ahead = false;  // a bookmark that is recorded but not played yet: just ahead of the playhead
	for (int i = 0; i < 200 && !ahead; ++i) {
		ahead = ui::nextBookmark(r.engine->timeline(), r.engine->position().recording, rt);
		if (!ahead) r.frame();
	}
	REQUIRE(ahead);
	s.nextBookmark();
	CHECK(s.liveState() == LiveState::Detached);  // (a bookmark this close to the edge is played up to in a moment: it follows again by itself then)
}

TEST(go_live_on_a_finished_recording_changes_nothing) {
	ut::Playback p(ut::smallScript(43));
	ViewerSession& s = p.makeSession();
	p.engine->clock().setSpeed(0.5);
	p.frames_(3);
	const double at = p.fraction();
	s.goLive();
	p.frames_(20);
	CHECK(s.liveState() == LiveState::Off);
	CHECK(!p.engine->clock().playing());
	CHECK_EQ(p.engine->clock().speed(), 0.5);
	CHECK_EQ(p.fraction(), at);
	CHECK_EQ(s.seeks(), std::uint64_t{0});
}

TEST(go_live_during_a_drag_waits_for_the_drag) {
	LiveRig r(liveScript(50), 40000.0);
	REQUIRE(r.runToFollowing());
	r.run(30);
	ViewerSession& s = *r.session;
	s.scrubBegin();
	CHECK(s.liveState() == LiveState::Detached);
	s.goLive();
	CHECK(s.liveState() == LiveState::Detached);
	CHECK(!r.clk().playing());  // the drag keeps the clock still
	s.scrubTo(0.3);
	r.frame();
	CHECK(!r.clk().playing());
	s.scrubEnd(0.3);
	r.run(10);
	CHECK(s.liveState() == LiveState::Detached);
	CHECK(r.behind() > 5000.0);
}

TEST(go_live_jumps_to_the_live_edge_at_once_and_does_not_play_through_what_is_left) {
	LiveRig r(liveScript(44), 40000.0);
	REQUIRE(r.runToFollowing());
	r.run(30);
	ViewerSession& s = *r.session;
	s.togglePlay();
	r.run(250);  // 4 s: the recording grows, the playhead does not
	REQUIRE(r.behind() > 4000.0);
	const std::uint64_t seeks = s.seeks();
	s.goLive();
	r.frame();   // one frame: the seek is made in it
	CHECK_EQ(s.seeks(), seeks + 1);
	CHECK(r.behind() <= kLag + LiveFollower::kSlipMs + 250.0);
	CHECK(r.clk().playing());
	CHECK(r.runToFollowing(200));
	CHECK_EQ(r.diffFromOracle(), "");
}

TEST(go_live_replaces_a_seek_that_is_on_its_way_elsewhere) {
	LiveRig r(liveScript(45), 40000.0);
	REQUIRE(r.runToFollowing());
	r.run(30);
	ViewerSession& s = *r.session;
	s.jump(-15000.0);  // asked for, not made yet: the playhead is still where it was
	CHECK(s.liveState() == LiveState::Detached);
	CHECK(s.seekPending());
	s.goLive();        // and "live" is asked for before the frame
	r.frame();
	CHECK(r.behind() <= kLag + LiveFollower::kSlipMs + 250.0);
	r.run(10);
	CHECK(r.following());
	CHECK_EQ(r.diffFromOracle(), "");
}

TEST(go_live_after_a_drag_cancels_the_resume_that_was_waiting_for_the_seek) {
	LiveRig r(liveScript(46), 40000.0);
	REQUIRE(r.runToFollowing());
	r.run(30);
	ViewerSession& s = *r.session;
	s.scrubBegin();
	s.scrubTo(0.4);
	r.frame();
	s.scrubEnd(0.4);  // the button says "playing", the resume waits for the seek
	CHECK(s.transport().playing);
	s.goLive();
	CHECK(r.clk().playing());
	s.togglePlay();   // a press on pause is a pause: it is not used up by a resume that no longer exists
	CHECK(!r.clk().playing());
	CHECK(!s.transport().playing);
	r.run(10);
	CHECK(!r.clk().playing());
	CHECK(s.liveState() == LiveState::Detached);
}

TEST(a_viewer_opened_on_a_live_recording_raises_a_speed_below_1x_and_keeps_a_higher_one) {
	for (const double speed : {0.25, 0.5, 1.0, 4.0}) {
		LiveRig r(liveScript(48), 20000.0, {}, 256ull << 20, false);
		r.openEngine();
		r.clk().setSpeed(speed);  // what the default-speed setting does
		r.session = std::make_unique<ViewerSession>(*r.view, r.seekNow(), SessionConfig{}, r.liveStatus());
		REQUIRE(r.session->liveState() != LiveState::Off);
		CHECK_EQ(r.clk().speed(), (std::max)(speed, 1.0));
		CHECK(r.clk().playing());
		CHECK(r.runToFollowing());
		CHECK_EQ(r.clk().speed(), (std::max)(speed, 1.0));
	}
}

TEST(pausing_a_live_viewer_at_the_live_edge_does_not_start_it_again_even_with_loop) {
	SessionConfig sc;
	sc.loop = true;
	LiveRig r(liveScript(55), 30000.0, sc);
	REQUIRE(r.runToFollowing());
	r.run(200, 16.0, false);  // the recording goes quiet: the playhead runs up to its edge
	REQUIRE(r.following());
	REQUIRE(r.clk().atEnd());
	const double edge = r.clk().end();
	r.session->togglePlay();
	r.run(30, 16.0, false);
	CHECK(!r.clk().playing());
	CHECK_EQ(r.clk().position(), edge);
	CHECK(r.session->liveState() == LiveState::Detached);
}

TEST(with_loop_a_pause_in_the_middle_of_a_recording_stays_paused) {
	ut::Playback p(ut::smallScript(40));
	SessionConfig sc;
	sc.loop = true;
	ViewerSession& s = p.makeSession(sc);
	s.togglePlay();
	p.frames_(20);
	REQUIRE(p.engine->clock().playing());
	const double at = p.fraction();
	REQUIRE(at > 0.0);
	REQUIRE(at < 0.9);
	s.togglePlay();
	p.frames_(30);
	CHECK(!p.engine->clock().playing());
	CHECK_EQ(p.fraction(), at);
	s.togglePlay();  // and it goes on from there
	p.frames_(5);
	CHECK(p.fraction() > at);
}

TEST(a_recording_without_length_is_not_started_over_and_over) {
	sim::Script sc = rp::scriptOf(41, 1, 0, 40);
	REQUIRE(sc.steps.size() == 4);
	sc.steps.resize(2);  // the session began and that is all there is (a crash right after the start)
	sc.eventCount = 1;
	sc.keyframes = 1;
	ut::Playback p(std::move(sc));
	REQUIRE_EQ(p.engine->clock().end(), 0.0);
	SessionConfig cfg;
	cfg.loop = true;
	ViewerSession& s = p.makeSession(cfg);
	const replay::EngineStats before = p.engine->stats();
	s.togglePlay();
	p.frames_(20);
	const replay::EngineStats after = p.engine->stats();
	CHECK_EQ(after.restores + after.forwardSeeks, before.restores + before.forwardSeeks);
}

TEST(a_drag_that_starts_when_the_playback_has_just_reached_the_end_is_not_restarted) {
	ut::Playback p(ut::smallScript(51));
	SessionConfig sc;
	sc.loop = true;
	ViewerSession& s = p.makeSession(sc);
	s.togglePlay();
	REQUIRE(playToEnd(p));
	s.scrubBegin();  // the clock stopped at the end in the frame that just went by; the user takes hold of the time line before the next one
	p.frames_(3);
	CHECK(!p.engine->clock().playing());
	CHECK_EQ(p.fraction(), 1.0);
	s.scrubTo(0.5);
	p.frame();
	s.scrubEnd(0.5);
	p.frames_(5);
	CHECK(!p.engine->clock().playing());
	CHECK(std::fabs(p.fraction() - 0.5) < 0.01);
}

TEST(a_jump_that_is_waiting_for_its_turn_is_not_overtaken_by_the_loop) {
	ut::Playback p(ut::smallScript(52));
	p.seekCostMs = 100.0;  // every seek costs 100 ms: the next one waits about 200 ms
	SessionConfig sc;
	sc.loop = true;
	ViewerSession& s = p.makeSession(sc);
	REQUIRE(p.total() > 5000.0);
	s.goToEnd();
	p.frames_(30);  // the seek, and the wait after it
	REQUIRE_EQ(p.fraction(), 1.0);
	s.jump(-700.0);
	p.frames_(2);   // made at once; the next seek has to wait again from here
	REQUIRE(!s.seekPending());
	p.engine->clock().setSpeed(64.0);
	s.togglePlay();
	p.frame();      // 0.7 s are played in a frame: the clock stops at the end
	REQUIRE(p.engine->clock().atEnd());
	REQUIRE(!p.engine->clock().playing());
	s.jump(-300.0);  // a jump back that has to wait for its turn
	REQUIRE(s.seekPending());
	p.frame();
	CHECK(s.seekPending());  // still waiting
	CHECK(!p.engine->clock().playing());
	CHECK_EQ(p.fraction(), 1.0);  // the loop did not take the playhead away before the jump got its turn
	p.frames_(40);
	CHECK(!s.seekPending());
	CHECK(!p.engine->clock().playing());
	CHECK(p.fraction() < 1.0);
	CHECK(p.fraction() > 0.9);
}

TEST(a_viewer_that_failed_at_the_end_does_not_loop) {
	ut::Playback p(ut::smallScript(53));
	SessionConfig sc;
	sc.loop = true;
	ViewerSession& s = p.makeSession(sc);
	s.togglePlay();
	REQUIRE(playToEnd(p));
	view::FrameReport bad;
	bad.engineFailed = true;
	bad.error = "the disk said no";
	s.noteFrame(bad);
	REQUIRE(s.failed());
	p.frames_(5);
	CHECK(!p.engine->clock().playing());
	CHECK_EQ(p.fraction(), 1.0);
}

TEST(a_recording_played_then_paused_and_then_taken_to_its_end_stays_there) {
	ut::Playback p(ut::smallScript(54));
	SessionConfig sc;
	sc.loop = true;
	ViewerSession& s = p.makeSession(sc);
	s.togglePlay();
	p.frames_(5);
	s.togglePlay();
	p.frames_(5);
	s.goToEnd();
	p.frames_(60);
	CHECK(!p.engine->clock().playing());
	CHECK_EQ(p.fraction(), 1.0);
}

TEST(the_loop_restart_is_a_jump_for_the_view_so_nothing_lights_up_for_what_changed) {
	// the premise: playing a recording does light things up
	{
		ut::Playback q(ut::smallScript(56));
		q.makeSession().togglePlay();
		std::size_t most = 0;
		for (int i = 0; i < 400; ++i) {
			q.frame();
			most = (std::max)(most, q.last.highlights);
		}
		REQUIRE(most > 0);
	}
	ut::Playback p(ut::smallScript(56));
	SessionConfig sc;
	sc.loop = true;
	ViewerSession& s = p.makeSession(sc);
	s.togglePlay();
	REQUIRE(playToEnd(p));
	p.frame();  // the restart
	CHECK(p.fraction() < 0.5);
	CHECK(p.engine->clock().playing());
	CHECK_EQ(p.last.highlights, std::size_t{0});
	CHECK_EQ(p.check(), "");
}

TEST(a_live_viewer_on_a_recording_of_one_session_catches_up_by_playing_from_its_start) {
	LiveRig r(liveScript(60, 1, 300), 20000.0);
	REQUIRE(r.runToFollowing());
	CHECK_EQ(r.session->seeks(), std::uint64_t{0});  // no jump to the start of the session: there is nothing before it to skip
	CHECK_EQ(r.diffFromOracle(), "");
}

TEST(the_end_of_a_recording_during_the_catch_up_takes_the_catch_up_speed_with_it) {
	sim::Script sc = liveScript(61, 1, 120);
	const double total = totalOf(sc);
	LiveRig r(std::move(sc), total - 100.0);  // the recording ends about 100 ms after the viewer opens
	ViewerSession& s = *r.session;
	REQUIRE(s.liveState() == LiveState::CatchingUp);
	bool caughtUp = false;
	bool overridden = false;
	REQUIRE(r.runUntil(
		[&] {
			caughtUp = caughtUp || s.liveState() == LiveState::CatchingUp;
			overridden = overridden || r.clk().speedOverridden();
			return s.liveState() == LiveState::Off;
		},
		200) >= 0);
	CHECK(caughtUp);
	CHECK(overridden);  // it was catching up at 32x when the recording ended
	CHECK(!r.clk().speedOverridden());
	CHECK(!r.clk().hasCeiling());
	CHECK(r.clk().endBehavior() == replay::EndBehavior::Stop);
	CHECK_EQ(r.clk().speed(), 1.0);
}

TEST(a_recording_that_was_seen_stale_stays_stale) {
	ut::Playback p(ut::smallScript(62));
	LiveStatus st;
	ViewerSession s(*p.view, [] { return 0.0; }, SessionConfig{}, [&] { return st; });
	CHECK(!s.liveStale());
	st.stale = true;
	s.beforeFrame(100.0);
	CHECK(s.liveStale());
	st.stale = false;
	s.beforeFrame(200.0);
	CHECK(s.liveStale());  // the viewer is told to reload once, not on and off
}

TEST(a_growing_recording_is_taken_into_the_clock_at_most_every_250_ms_not_every_frame) {
	LiveRig r(liveScript(63, 1, 600), 20000.0);
	REQUIRE(r.runToFollowing());
	const int interval = static_cast<int>(replay::EngineConfig{}.warpRebuildIntervalMs);
	int behindFrames = 0, longest = 0, runLen = 0;
	for (int i = 0; i < 1200; ++i) {
		r.frame();
		const bool behind = static_cast<double>(r.hub->status().duration) > r.clk().end();
		runLen = behind ? runLen + 1 : 0;
		behindFrames += behind ? 1 : 0;
		longest = (std::max)(longest, runLen);
	}
	CHECK(behindFrames >= 5);              // what arrives soon after the last rebuild waits for its turn
	CHECK(longest <= interval / 16 + 2);   // and not longer than the interval
}

TEST(a_jump_that_has_to_wait_for_its_turn_is_not_undone_by_the_follower_meanwhile) {
	LiveRig r(liveScript(64), 40000.0);
	r.seekCostMs = 30.0;  // a seek costs 30 ms: the next one waits about 90 ms
	REQUIRE(r.runToFollowing());
	r.run(200, 16.0, false);  // the recording goes quiet and the playhead runs up to its edge
	REQUIRE(r.clk().atEnd());
	ViewerSession& s = *r.session;
	s.jump(-30.0);
	r.frame(16.0, false);  // made at once
	s.jump(-5000.0);
	CHECK(s.seekPending());
	r.frame(16.0, false);
	CHECK(s.seekPending());  // it waits for its turn, and the playhead is still next to the edge
	CHECK(s.liveState() == LiveState::Detached);
	r.run(40, 16.0, false);
	CHECK(!s.seekPending());
	CHECK(s.liveState() == LiveState::Detached);
	CHECK(r.behind() > 3000.0);
}

TEST(a_speed_below_1x_chosen_during_the_catch_up_detaches_at_once) {
	LiveRig r(liveScript(65), 40000.0);
	ViewerSession& s = *r.session;
	REQUIRE(s.liveState() == LiveState::CatchingUp);
	r.frame();
	REQUIRE(r.clk().speedOverridden());
	s.slowDown();  // 0.5x: it never keeps up with a recording that is being written
	r.frame();
	CHECK(s.liveState() == LiveState::Detached);
	CHECK(!r.clk().speedOverridden());
}

// ---- random use

TEST(random_use_of_a_live_viewer_keeps_the_replay_honest) {
	for (int run = 0; run < vt::runs(10); ++run) {
		Rng rng(static_cast<std::uint64_t>(700 + run));
		SessionConfig sc;
		sc.live.follow = rng.chance(0.8);
		sc.live.lagMs = static_cast<double>(rng.below(3000));
		sc.live.catchUpSpeed = 4.0 + static_cast<double>(rng.below(60));
		LiveRig r(liveScript(static_cast<std::uint64_t>(300 + run), 1, 500, run % 3 == 0), static_cast<double>(rng.below(40000)), sc);
		if (!r.openedLive) continue;
		r.seekCostMs = rng.chance(0.5) ? 0.0 : 25.0;
		ViewerSession& s = *r.session;
		const double dts[] = {8.0, 16.0, 16.0, 33.0, 50.0, 100.0};
		for (int step = 0; step < 150; ++step) {
			switch (rng.below(18)) {
				case 0: s.togglePlay(); break;
				case 1: s.speedUp(); break;
				case 2: s.slowDown(); break;
				case 3: s.resetSpeed(); break;
				case 4: s.jump(rng.chance(0.5) ? -5000.0 : 5000.0); break;
				case 5: s.goToStart(); break;
				case 6: s.goToEnd(); break;
				case 7: s.goLive(); break;
				case 8: s.previousBookmark(); break;
				case 9: s.nextBookmark(); break;
				case 10:
					s.scrubBegin();
					s.scrubTo(static_cast<double>(rng.below(10001)) / 10000.0);
					r.frame();
					s.scrubEnd(static_cast<double>(rng.below(10001)) / 10000.0);
					break;
				case 11: s.toggleFit(); break;
				case 12: s.toggleLoop(); break;
				case 13: s.cameraNext(); break;
				default: break;
			}
			const int n = 1 + static_cast<int>(rng.below(30));
			const bool record = rng.chance(0.85);
			for (int i = 0; i < n; ++i) {
				r.frame(dts[rng.below(6)], record);

				replay::PlaybackClock& c = r.clk();
				CHECK(c.position() >= 0.0);
				CHECK(c.position() <= c.end() + 1e-9);
				const LiveState st = s.liveState();
				CHECK_EQ(c.speedOverridden(), st == LiveState::CatchingUp);
				CHECK_EQ(c.hasCeiling(), st == LiveState::Following || st == LiveState::CatchingUp);
				CHECK_EQ(c.endBehavior() == replay::EndBehavior::Hold, st != LiveState::Off);
				CHECK(s.transport().live == st);
				CHECK(!s.failed());
				if (st != LiveState::Off) CHECK(s.transport().totalMs >= s.transport().positionMs);
			}
			if (step % 5 == 0) CHECK_EQ(r.diffFromOracle(), "");
		}
		// whatever was done: going live ends up following
		if (s.liveState() != LiveState::Off) {
			s.goLive();
			CHECK(r.runUntil([&] { return r.following() || s.liveState() == LiveState::Off; }, 4000) >= 0);
		}
		CHECK_EQ(r.diffFromOracle(), "");
	}
}
