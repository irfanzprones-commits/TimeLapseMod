// Phase 7 tests: the live follower (a pure state machine) and what the viewer makes of the hub's status.
#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include "core/ui/live_follow.hpp"
#include "harness.hpp"
#include "rng.hpp"
#include "view_rig.hpp"

using namespace ltl;
using namespace ltl::ui;

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

LiveFollower::Frame frameAt(double edge, double position, bool playing = true, double speed = 1.0, bool seeking = false, double quiet = 0.0) {
	LiveFollower::Frame f;
	f.edgeMs = edge;
	f.positionMs = position;
	f.playing = playing;
	f.userSpeed = speed;
	f.seeking = seeking;
	f.quietMs = quiet;
	return f;
}

// A follower that is following (the default lag is 1000 ms): the playhead is at the follow point of an end at 60 s.
LiveFollower following() {
	LiveFollower f;
	f.begin();
	f.update(frameAt(60000, 59000));
	REQUIRE(f.state() == LiveState::Following);
	return f;
}

} // namespace

TEST(a_follower_starts_by_catching_up_or_detached_as_configured) {
	LiveFollower f;
	CHECK(f.state() == LiveState::Off);
	CHECK(!f.active());
	CHECK(!f.engaged());
	f.begin();
	CHECK(f.state() == LiveState::CatchingUp);
	CHECK(f.active());
	CHECK(f.engaged());
	f.end();
	CHECK(f.state() == LiveState::Off);

	LiveConfig c;
	c.follow = false;
	LiveFollower g(c);
	g.begin();
	CHECK(g.state() == LiveState::Detached);
	CHECK(g.active());
	CHECK(!g.engaged());
}

TEST(a_recording_that_is_not_live_ignores_the_users_acts_and_asks_for_nothing) {
	LiveFollower f;
	f.detach();
	f.engage();
	CHECK(f.state() == LiveState::Off);
	const LiveFollower::Plan p = f.update(frameAt(60000, 0));
	CHECK(f.state() == LiveState::Off);
	CHECK(!p.overrideSpeed);
	CHECK(!p.ceiling);
}

TEST(catching_up_plays_at_the_catch_up_speed_below_a_ceiling_at_the_follow_point) {
	LiveFollower f;
	f.begin();
	const LiveFollower::Plan p = f.update(frameAt(60000, 0));
	CHECK(f.state() == LiveState::CatchingUp);
	CHECK(p.overrideSpeed);
	CHECK_EQ(p.speed, 32.0);
	CHECK(p.ceiling);
	CHECK_EQ(p.ceilingMs, 59000.0);

	LiveConfig c;
	c.catchUpSpeed = 8.0;
	c.lagMs = 2500.0;
	LiveFollower g(c);
	g.begin();
	const LiveFollower::Plan q = g.update(frameAt(60000, 0));
	CHECK_EQ(q.speed, 8.0);
	CHECK_EQ(q.ceilingMs, 57500.0);
}

TEST(catching_up_is_done_within_a_tenth_of_a_second_of_the_lag) {
	LiveFollower f;
	f.begin();
	f.update(frameAt(60000, 59000 - 150));  // 150 ms short of the follow point
	CHECK(f.state() == LiveState::CatchingUp);
	const LiveFollower::Plan p = f.update(frameAt(60000, 59000 - 100));
	CHECK(f.state() == LiveState::Following);
	CHECK(!p.overrideSpeed);  // following plays at the viewer's own speed
	CHECK(p.ceiling);
	CHECK_EQ(p.ceilingMs, 59000.0);
}

TEST(following_falls_back_to_catching_up_only_beyond_400_ms_past_the_lag) {
	LiveFollower f = following();
	f.update(frameAt(60000, 59000 - 300));  // 300 ms: in between, nothing changes
	CHECK(f.state() == LiveState::Following);
	f.update(frameAt(60000, 59000 - 400));
	CHECK(f.state() == LiveState::Following);
	const LiveFollower::Plan p = f.update(frameAt(60000, 59000 - 401));
	CHECK(f.state() == LiveState::CatchingUp);
	CHECK(p.overrideSpeed);
	// and the way back needs the arrival, not just anything below the slip
	f.update(frameAt(60000, 59000 - 300));
	CHECK(f.state() == LiveState::CatchingUp);
	f.update(frameAt(60000, 59000 - 100));
	CHECK(f.state() == LiveState::Following);
}

TEST(a_pause_or_a_speed_below_1x_detaches) {
	{
		LiveFollower f = following();
		f.update(frameAt(60000, 59000, false));
		CHECK(f.state() == LiveState::Detached);
	}
	{
		LiveFollower f = following();
		f.update(frameAt(60000, 59000, true, 0.99));
		CHECK(f.state() == LiveState::Detached);
	}
	{
		LiveFollower f = following();
		f.update(frameAt(60000, 59000, true, 1.0));  // exactly 1x keeps up
		CHECK(f.state() == LiveState::Following);
		f.update(frameAt(60000, 59000, true, 64.0));
		CHECK(f.state() == LiveState::Following);
	}
	{
		LiveFollower f;
		f.begin();
		f.update(frameAt(60000, 0, false));  // catching up and the clock is not playing
		CHECK(f.state() == LiveState::Detached);
	}
	{
		LiveFollower f;
		f.begin();
		f.update(frameAt(60000, 0, true, 0.25));
		CHECK(f.state() == LiveState::Detached);
	}
	{
		LiveFollower f = following();
		f.update(frameAt(60000, 59000, true, kNaN));  // a speed that is not a number is not 1x or more
		CHECK(f.state() == LiveState::Detached);
	}
}

TEST(a_detached_viewer_follows_again_only_when_it_plays_at_speed_close_to_the_end) {
	auto detached = [](bool follow = true) {
		LiveConfig c;
		c.follow = follow;
		LiveFollower f(c);
		f.begin();
		if (follow) f.detach();
		REQUIRE(f.state() == LiveState::Detached);
		return f;
	};
	{
		LiveFollower f = detached();
		f.update(frameAt(60000, 59000 - 100));
		CHECK(f.state() == LiveState::Following);
	}
	{
		LiveFollower f = detached();
		f.update(frameAt(60000, 59000 - 101));
		CHECK(f.state() == LiveState::Detached);
	}
	{
		LiveFollower f = detached();
		f.update(frameAt(60000, 59000, false));  // not playing
		CHECK(f.state() == LiveState::Detached);
	}
	{
		LiveFollower f = detached();
		f.update(frameAt(60000, 59000, true, 0.5));
		CHECK(f.state() == LiveState::Detached);
	}
	{
		LiveFollower f = detached();
		f.update(frameAt(60000, 59000, true, 1.0, true));  // a seek is on its way
		CHECK(f.state() == LiveState::Detached);
	}
	{
		LiveFollower f = detached(false);  // follow is off: only the LIVE button goes live
		f.update(frameAt(60000, 59000));
		CHECK(f.state() == LiveState::Detached);
		f.engage();
		CHECK(f.state() == LiveState::CatchingUp);
		f.update(frameAt(60000, 59000));
		CHECK(f.state() == LiveState::Following);
	}
	{
		LiveFollower f = detached();
		f.update(frameAt(60000, 60000));  // at the very end (beyond the follow point) counts as close
		CHECK(f.state() == LiveState::Following);
	}
}

TEST(detach_and_engage_move_between_the_live_states) {
	LiveFollower f;
	f.begin();
	f.detach();
	CHECK(f.state() == LiveState::Detached);
	f.detach();
	CHECK(f.state() == LiveState::Detached);
	f.engage();
	CHECK(f.state() == LiveState::CatchingUp);
	f.update(frameAt(60000, 59000));
	CHECK(f.state() == LiveState::Following);
	f.engage();  // engaging when following catches up again (a no-op in effect: the arrival is at hand)
	CHECK(f.state() == LiveState::CatchingUp);
	f.end();
	f.engage();
	CHECK(f.state() == LiveState::Off);
}

TEST(a_seek_on_its_way_holds_every_verdict_but_not_the_plan) {
	// a jump back from the follow point: until it has landed, the playhead's old position must not be read as "behind"
	LiveFollower f = following();
	const LiveFollower::Plan p = f.update(frameAt(60000, 10000, true, 1.0, true));
	CHECK(f.state() == LiveState::Following);
	CHECK(p.ceiling);
	CHECK(!p.overrideSpeed);
	// a detached viewer stays detached and asks for nothing
	f.detach();
	const LiveFollower::Plan q = f.update(frameAt(60000, 59000, true, 1.0, true));
	CHECK(f.state() == LiveState::Detached);
	CHECK(!q.ceiling);
	CHECK(!q.overrideSpeed);
}

TEST(the_follow_point_is_the_end_less_the_lag_and_the_lag_runs_out_while_it_is_quiet) {
	LiveFollower f;
	CHECK_EQ(f.followPoint(60000, 0), 59000.0);
	CHECK_EQ(f.followPoint(60000, 400), 59400.0);
	CHECK_EQ(f.followPoint(60000, 999), 59999.0);
	CHECK_EQ(f.followPoint(60000, 1000), 60000.0);
	CHECK_EQ(f.followPoint(60000, 30000), 60000.0);
	CHECK_EQ(f.followPoint(60000, -5), 59000.0);  // time does not run backwards
	CHECK_EQ(f.followPoint(500, 0), 0.0);         // a recording shorter than the lag: the start
	CHECK_EQ(f.followPoint(0, 0), 0.0);
	LiveConfig c;
	c.lagMs = 0.0;
	f.setConfig(c);
	CHECK_EQ(f.followPoint(60000, 0), 60000.0);
	c.lagMs = 30000.0;
	f.setConfig(c);
	CHECK_EQ(f.followPoint(60000, 0), 30000.0);
}

TEST(the_plans_ceiling_follows_the_quiet_time) {
	LiveFollower f = following();
	CHECK_EQ(f.update(frameAt(60000, 59000, true, 1.0, false, 0.0)).ceilingMs, 59000.0);
	CHECK_EQ(f.update(frameAt(60000, 59000, true, 1.0, false, 600.0)).ceilingMs, 59600.0);
	CHECK_EQ(f.update(frameAt(60000, 59000, true, 1.0, false, 5000.0)).ceilingMs, 60000.0);
}

TEST(a_quiet_recording_does_not_look_like_a_hitch) {
	// the follow point moves up to the end while nothing is recorded; the verdicts are about the nominal lag
	LiveFollower f = following();
	for (double pos = 59000; pos <= 60000; pos += 50) {
		f.update(frameAt(60000, pos, true, 1.0, false, 5000.0));
		CHECK(f.state() == LiveState::Following);
	}
}

TEST(settings_that_make_no_sense_are_replaced) {
	LiveConfig c;
	c.catchUpSpeed = kNaN;
	c.lagMs = -1.0;
	LiveFollower f(c);
	CHECK_EQ(f.config().catchUpSpeed, 32.0);
	CHECK_EQ(f.config().lagMs, 1000.0);
	c.catchUpSpeed = 0.0;
	c.lagMs = kInf;
	f.setConfig(c);
	CHECK_EQ(f.config().catchUpSpeed, 32.0);
	CHECK_EQ(f.config().lagMs, 1000.0);
	c.catchUpSpeed = kInf;
	c.lagMs = kNaN;
	f.setConfig(c);
	CHECK_EQ(f.config().catchUpSpeed, 32.0);
	CHECK_EQ(f.config().lagMs, 1000.0);
	c.catchUpSpeed = 16.0;
	c.lagMs = 0.0;
	f.setConfig(c);
	CHECK_EQ(f.config().catchUpSpeed, 16.0);
	CHECK_EQ(f.config().lagMs, 0.0);
}

TEST(the_hubs_status_becomes_what_the_viewer_needs_to_know) {
	using S = replay::LiveHub::Status;
	auto st = [](bool attached, bool known, bool ended = false, bool failed = false, bool overflowed = false, bool restarted = false) {
		S s;
		s.attached = attached;
		s.sessionKnown = known;
		s.ended = ended;
		s.failed = failed;
		s.overflowed = overflowed;
		s.restarted = restarted;
		return s;
	};
	auto is = [](LiveStatus s, bool live, bool stale) { return s.live == live && s.stale == stale; };

	// opened with the hub's session in it
	CHECK(is(liveStatusOf(st(true, true), true), true, false));
	CHECK(is(liveStatusOf(st(false, false), true), false, false));
	CHECK(is(liveStatusOf(st(true, false), true), false, false));
	CHECK(is(liveStatusOf(st(true, true, true), true), false, false));                   // ended normally: finished, not stale
	CHECK(is(liveStatusOf(st(true, true, true, true), true), false, false));             // failed: what it held is all there will be
	CHECK(is(liveStatusOf(st(true, true, false, true), true), false, false));            // failed is enough by itself to say it will not grow
	CHECK(is(liveStatusOf(st(true, true, false, false, true), true), false, true));      // out of memory: open again
	CHECK(is(liveStatusOf(st(true, true, true, false, false, true), true), false, true));  // another session began: open again
	CHECK(is(liveStatusOf(st(true, true, false, false, false, true), true), false, true));
	CHECK(is(liveStatusOf(st(false, true, false, false, true, true), true), false, false));  // not attached: nothing to say

	// opened without a session of the hub's: it is stale as soon as there is one
	CHECK(is(liveStatusOf(st(true, false), false), false, false));
	CHECK(is(liveStatusOf(st(true, true), false), false, true));
	CHECK(is(liveStatusOf(st(true, true, true), false), false, true));
	CHECK(is(liveStatusOf(st(false, false), false), false, false));
	CHECK(is(liveStatusOf(st(false, true), false), false, false));
}

TEST(random_frames_keep_the_follower_consistent) {
	for (int run = 0; run < vt::runs(40); ++run) {
		Rng rng(static_cast<std::uint64_t>(5000 + run));
		LiveConfig c;
		c.follow = rng.chance(0.7);
		c.lagMs = static_cast<double>(rng.below(4001));
		c.catchUpSpeed = 2.0 + static_cast<double>(rng.below(63));
		LiveFollower f(c);
		double edge = 0.0, pos = 0.0;
		bool began = false;
		for (int i = 0; i < 400; ++i) {
			const LiveState before = f.state();
			switch (rng.below(12)) {
				case 0: f.begin(); began = true; break;
				case 1: f.end(); break;
				case 2: f.detach(); break;
				case 3: f.engage(); break;
				default: break;
			}
			if (!rng.chance(0.2)) edge += static_cast<double>(rng.below(900));
			pos = rng.chance(0.1) ? static_cast<double>(rng.below(static_cast<std::uint64_t>(edge) + 1)) : (std::min)(edge, pos + static_cast<double>(rng.below(60)));
			const LiveState mid = f.state();
			if (!began) CHECK(mid == LiveState::Off);
			LiveFollower::Frame fr = frameAt(edge, pos, rng.chance(0.9), rng.chance(0.85) ? 1.0 + static_cast<double>(rng.below(8)) : 0.5, rng.chance(0.15),
				static_cast<double>(rng.below(3000)));
			const LiveFollower::Plan p = f.update(fr);
			const LiveState after = f.state();

			// the plan asks for a ceiling exactly while engaged, for the override exactly while catching up
			CHECK_EQ(p.ceiling, after == LiveState::Following || after == LiveState::CatchingUp);
			CHECK_EQ(p.overrideSpeed, after == LiveState::CatchingUp);
			if (p.ceiling) {
				CHECK(p.ceilingMs >= 0.0);
				CHECK(p.ceilingMs <= edge);
				CHECK(p.ceilingMs >= edge - f.config().lagMs - 1e-9 || p.ceilingMs == 0.0);
			}
			if (p.overrideSpeed) CHECK_EQ(p.speed, f.config().catchUpSpeed);
			// update never starts or ends the live state, and while a seek is on its way it changes nothing
			CHECK_EQ(after == LiveState::Off, mid == LiveState::Off);
			if (fr.seeking) CHECK(after == mid);
			// Following and catching up are left only through the doors the rules name
			if (mid == LiveState::Detached) CHECK(after == LiveState::Detached || after == LiveState::Following);
			if (mid == LiveState::Following) CHECK(after != LiveState::Off);
			(void)before;
		}
	}
}
