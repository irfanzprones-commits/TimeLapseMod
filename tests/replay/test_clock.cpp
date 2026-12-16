// Phase 4 tests: the playback clock (src/core/replay/clock.*): speed, fit-to-duration, frame limit, the end of the timeline.
#include <cmath>
#include <limits>
#include "scaffold.hpp"

using namespace ltl;
using namespace ltl::replay;

TEST(the_clock_starts_paused_at_zero_at_normal_speed) {
	PlaybackClock c;
	CHECK(!c.playing());
	CHECK_EQ(c.position(), 0.0);
	CHECK_EQ(c.speed(), 1.0);
	CHECK_EQ(c.end(), 0.0);
	CHECK(c.atEnd());  // an empty timeline is "at its end"
	CHECK(!c.fitting());
	CHECK(c.endBehavior() == EndBehavior::Stop);
}

TEST(a_paused_clock_does_not_move) {
	PlaybackClock c;
	c.setEnd(10000);
	CHECK_EQ(c.advance(16), 0.0);
	CHECK_EQ(c.position(), 0.0);
	c.play();
	CHECK_EQ(c.advance(16), 16.0);
	c.pause();
	CHECK_EQ(c.advance(16), 0.0);
	CHECK_EQ(c.position(), 16.0);
	c.toggle();
	CHECK(c.playing());
	c.toggle();
	CHECK(!c.playing());
}

TEST(position_moves_by_speed_times_real_time) {
	PlaybackClock c;
	c.setEnd(1e9);
	c.play();
	c.setSpeed(4.0);
	CHECK_EQ(c.advance(10), 40.0);
	c.setSpeed(0.25);
	CHECK_EQ(c.advance(100), 25.0);
	CHECK_EQ(c.position(), 65.0);
}

TEST(a_long_frame_does_not_make_the_replay_jump) {
	PlaybackClock c;  // maxFrameDtMs 100
	c.setEnd(1e9);
	c.play();
	CHECK_EQ(c.advance(5000), 100.0);  // a 5 s hitch counts as 100 ms
	ClockConfig cfg;
	cfg.maxFrameDtMs = 250;
	PlaybackClock d(cfg);
	d.setEnd(1e9);
	d.play();
	CHECK_EQ(d.advance(5000), 250.0);
	cfg.maxFrameDtMs = 0;  // nonsense: at least 1 ms
	PlaybackClock e(cfg);
	e.setEnd(1e9);
	e.play();
	CHECK_EQ(e.advance(5000), 1.0);
}

TEST(speeds_are_clamped_to_the_allowed_range) {
	PlaybackClock c;
	c.setSpeed(1000.0);
	CHECK_EQ(c.speed(), 64.0);
	c.setSpeed(0.0);
	CHECK_EQ(c.speed(), 0.25);
	c.setSpeed(-5.0);
	CHECK_EQ(c.speed(), 0.25);
	c.setSpeed(std::numeric_limits<double>::infinity());
	CHECK_EQ(c.speed(), 64.0);
	c.setSpeed(std::numeric_limits<double>::quiet_NaN());
	CHECK_EQ(c.speed(), 1.0);  // the default
	c.setSpeed(3.0);           // any value is fine for the setting; only the ladder is discrete
	CHECK_EQ(c.speed(), 3.0);
	ClockConfig cfg;
	cfg.defaultSpeed = 500.0;  // a bad default is clamped too, at the start and after a NaN
	PlaybackClock d(cfg);
	CHECK_EQ(d.speed(), 64.0);
	d.setSpeed(2.0);
	d.setSpeed(std::numeric_limits<double>::quiet_NaN());
	CHECK_EQ(d.speed(), 64.0);
}

TEST(the_speed_ladder_goes_from_a_quarter_to_64x) {
	CHECK_EQ(kSpeedLadder[0], 0.25);
	CHECK_EQ(kSpeedLadder[kSpeedLadderSize - 1], 64.0);
	for (int i = 1; i < kSpeedLadderSize; ++i) CHECK(kSpeedLadder[i] > kSpeedLadder[i - 1]);
	PlaybackClock c;
	std::vector<double> up;
	for (int i = 0; i < 12; ++i) up.push_back(c.speedUp());
	const std::vector<double> expectUp = {2, 4, 8, 16, 32, 64, 64, 64, 64, 64, 64, 64};
	CHECK(up == expectUp);
	std::vector<double> down;
	for (int i = 0; i < 12; ++i) down.push_back(c.slowDown());
	const std::vector<double> expectDown = {32, 16, 8, 4, 2, 1, 0.5, 0.25, 0.25, 0.25, 0.25, 0.25};
	CHECK(down == expectDown);
}

TEST(the_ladder_steps_from_a_speed_between_two_rungs) {
	PlaybackClock c;
	c.setSpeed(3.0);
	CHECK_EQ(c.speedUp(), 4.0);
	c.setSpeed(3.0);
	CHECK_EQ(c.slowDown(), 2.0);
	c.setSpeed(0.3);
	CHECK_EQ(c.slowDown(), 0.25);
	c.setSpeed(50.0);
	CHECK_EQ(c.speedUp(), 64.0);
}

TEST(the_ladder_respects_a_narrower_range) {
	ClockConfig cfg;
	cfg.minSpeed = 1.0;
	cfg.maxSpeed = 8.0;
	PlaybackClock c(cfg);
	CHECK_EQ(c.speedUp(), 2.0);
	CHECK_EQ(c.speedUp(), 4.0);
	CHECK_EQ(c.speedUp(), 8.0);
	CHECK_EQ(c.speedUp(), 8.0);
	CHECK_EQ(c.slowDown(), 4.0);
	CHECK_EQ(c.slowDown(), 2.0);
	CHECK_EQ(c.slowDown(), 1.0);
	CHECK_EQ(c.slowDown(), 1.0);
	ClockConfig bad;
	bad.minSpeed = -1.0;
	bad.maxSpeed = 0.1;  // below min
	PlaybackClock b(bad);
	CHECK(b.speed() > 0.0);
	b.setSpeed(30.0);
	CHECK(b.speed() >= 0.25 && b.speed() <= 0.25 + 1e-12);
}

TEST(fit_to_duration_picks_the_speed_that_plays_everything_in_that_time) {
	PlaybackClock c;
	c.setEnd(60000);
	c.fitToDuration(30000);
	CHECK(c.fitting());
	CHECK_EQ(c.speed(), 2.0);
	CHECK(!c.fitSaturated());
	// the timeline grows (a live recording): the speed follows
	c.setEnd(120000);
	CHECK_EQ(c.speed(), 4.0);
	c.setEnd(3000);
	CHECK_EQ(c.speed(), 0.25);  // wanted 0.1: clamped
	CHECK(c.fitSaturated());
	c.setEnd(60000);
	CHECK(!c.fitSaturated());
	// out of range
	c.setEnd(1e8);
	CHECK_EQ(c.speed(), 64.0);
	CHECK(c.fitSaturated());
	// playing that way takes the wanted time (when it is reachable)
	c.setEnd(60000);
	c.seek(0);
	c.play();
	double real = 0;
	while (c.playing() && real < 1e7) {
		c.advance(16);
		real += 16;
	}
	CHECK(std::abs(real - 30000.0) <= 16.0);
}

TEST(a_manual_speed_ends_fit_mode) {
	PlaybackClock c;
	c.setEnd(60000);
	c.fitToDuration(30000);
	c.setSpeed(8.0);
	CHECK(!c.fitting());
	CHECK(!c.fitSaturated());
	c.setEnd(120000);
	CHECK_EQ(c.speed(), 8.0);  // no longer follows the timeline
	c.fitToDuration(30000);
	c.speedUp();
	CHECK(!c.fitting());
	c.fitToDuration(30000);
	c.slowDown();
	CHECK(!c.fitting());
	c.fitToDuration(30000);
	c.clearFit();
	CHECK(!c.fitting());
	CHECK_EQ(c.speed(), 4.0);  // stays where the fit left it
}

TEST(a_fit_of_zero_time_is_one_millisecond) {
	PlaybackClock c;
	c.setEnd(1000);
	c.fitToDuration(0);
	CHECK_EQ(c.speed(), 64.0);  // 1000 / 1 clamped
	CHECK(c.fitSaturated());
}

TEST(a_finished_recording_stops_at_its_end_and_plays_again_from_the_start) {
	PlaybackClock c;
	c.setEnd(250);
	c.play();
	CHECK_EQ(c.advance(100), 100.0);
	CHECK_EQ(c.advance(100), 100.0);
	CHECK(c.playing());
	CHECK_EQ(c.advance(100), 50.0);  // clamped at the end
	CHECK(!c.playing());
	CHECK(c.atEnd());
	CHECK_EQ(c.position(), 250.0);
	CHECK_EQ(c.advance(100), 0.0);
	c.play();                         // starts over
	CHECK_EQ(c.position(), 0.0);
	CHECK(c.playing());
}

TEST(a_growing_recording_holds_at_its_end_and_moves_on_when_the_end_does) {
	PlaybackClock c;
	c.setEndBehavior(EndBehavior::Hold);
	c.setEnd(150);
	c.play();
	c.advance(100);
	CHECK_EQ(c.advance(100), 50.0);
	CHECK(c.playing());               // still playing: waiting for more
	CHECK_EQ(c.advance(100), 0.0);
	c.setEnd(400);                    // the recording grew
	CHECK_EQ(c.advance(100), 100.0);
	CHECK_EQ(c.position(), 250.0);
	c.pause();
	c.setEnd(260);
	c.seek(260);
	c.play();                         // play() at the end of a growing recording does not rewind it
	CHECK_EQ(c.position(), 260.0);
	CHECK(c.playing());
}

TEST(seeking_is_clamped_to_the_timeline) {
	PlaybackClock c;
	c.setEnd(1000);
	c.seek(5000);
	CHECK_EQ(c.position(), 1000.0);
	c.seek(-5);
	CHECK_EQ(c.position(), 0.0);
	c.seek(std::numeric_limits<double>::quiet_NaN());
	CHECK_EQ(c.position(), 0.0);
	c.seek(400);
	c.setEnd(300);  // a shorter timeline pulls the position in
	CHECK_EQ(c.position(), 300.0);
	c.setEnd(-1);
	CHECK_EQ(c.end(), 0.0);
	CHECK_EQ(c.position(), 0.0);
	c.setEnd(std::numeric_limits<double>::quiet_NaN());
	CHECK_EQ(c.end(), 0.0);
}

TEST(play_with_an_empty_timeline_does_not_loop_or_rewind) {
	PlaybackClock c;
	c.play();
	CHECK(c.playing());
	CHECK_EQ(c.advance(16), 0.0);
	CHECK(!c.playing());  // reached the end at once
}

TEST(random_frames_never_move_the_clock_backwards_or_past_the_end) {
	Rng r(11);
	PlaybackClock c;
	c.setEnd(5000);
	c.play();
	double last = 0.0;
	for (int i = 0; i < 100000; ++i) {
		if (r.chance(0.02)) c.setSpeed(kSpeedLadder[r.below(static_cast<std::uint64_t>(kSpeedLadderSize))]);
		if (r.chance(0.01)) c.setEnd(static_cast<double>(r.below(8000)));
		if (r.chance(0.01)) c.play();
		if (r.chance(0.01)) c.pause();
		if (r.chance(0.005)) c.seek(static_cast<double>(r.below(8000)));
		const double before = c.position();
		const double moved = c.advance(r.below(300));
		CHECK(moved >= 0.0);
		CHECK(c.position() >= 0.0 && c.position() <= c.end() + 1e-9);
		CHECK(c.position() >= before - 1e-9);
		last = c.position();
	}
	(void)last;
}

// ---- Phase 7: what the live view needs of the clock

TEST(a_speed_override_replaces_the_speed_until_it_is_cleared) {
	PlaybackClock c;
	c.setEnd(1e9);
	c.play();
	c.setSpeed(2.0);
	CHECK(!c.speedOverridden());
	CHECK_EQ(c.effectiveSpeed(), 2.0);
	c.setSpeedOverride(32.0);
	CHECK(c.speedOverridden());
	CHECK_EQ(c.effectiveSpeed(), 32.0);
	CHECK_EQ(c.speed(), 2.0);          // the viewer's own speed is untouched
	CHECK_EQ(c.advance(10), 320.0);
	c.clearSpeedOverride();
	CHECK(!c.speedOverridden());
	CHECK_EQ(c.effectiveSpeed(), 2.0);
	CHECK_EQ(c.advance(10), 20.0);
}

TEST(the_viewers_speed_keeps_working_underneath_an_override) {
	PlaybackClock c;
	c.setEnd(1e9);
	c.play();
	c.setSpeedOverride(16.0);
	c.setSpeed(4.0);
	CHECK(c.speedOverridden());        // setSpeed does not end the override
	CHECK_EQ(c.speed(), 4.0);
	CHECK_EQ(c.advance(10), 160.0);
	CHECK_EQ(c.speedUp(), 8.0);
	CHECK_EQ(c.slowDown(), 4.0);
	CHECK_EQ(c.advance(10), 160.0);
	c.fitToDuration(1000);             // fit mode computes the speed underneath too
	CHECK(c.fitting());
	CHECK(c.speedOverridden());
	CHECK_EQ(c.advance(10), 160.0);
	c.clearSpeedOverride();
	CHECK_EQ(c.advance(10), c.speed() * 10.0);
}

TEST(an_override_is_clamped_like_a_speed) {
	PlaybackClock c;
	c.setSpeedOverride(500.0);
	CHECK_EQ(c.effectiveSpeed(), c.config().maxSpeed);
	c.setSpeedOverride(0.001);
	CHECK_EQ(c.effectiveSpeed(), c.config().minSpeed);
	c.setSpeedOverride(std::numeric_limits<double>::quiet_NaN());
	CHECK(c.speedOverridden());
	CHECK_EQ(c.effectiveSpeed(), c.config().defaultSpeed);
	c.setSpeedOverride(-3.0);
	CHECK_EQ(c.effectiveSpeed(), c.config().minSpeed);
}

TEST(a_ceiling_holds_the_position_without_being_the_end) {
	PlaybackClock c;
	c.setEnd(1000);
	c.play();
	c.setCeiling(300);
	CHECK(c.hasCeiling());
	CHECK_EQ(c.advance(100), 100.0);
	CHECK_EQ(c.advance(100), 100.0);
	CHECK_EQ(c.advance(100), 100.0);
	CHECK_EQ(c.position(), 300.0);
	CHECK_EQ(c.advance(100), 0.0);     // waits at the ceiling ...
	CHECK(c.playing());                // ... and keeps playing, even though the end behaviour is Stop
	CHECK(!c.atEnd());
	CHECK_EQ(c.end(), 1000.0);
	c.setCeiling(350);                 // the ceiling moves on: so does the position
	CHECK_EQ(c.advance(100), 50.0);
	CHECK_EQ(c.position(), 350.0);
	c.clearCeiling();
	CHECK(!c.hasCeiling());
	CHECK_EQ(c.advance(100), 100.0);
}

TEST(a_ceiling_never_moves_the_position_backwards_and_does_not_limit_seeks) {
	PlaybackClock c;
	c.setEnd(1000);
	c.seek(700);
	c.setCeiling(300);
	CHECK_EQ(c.position(), 700.0);     // setting it does not move anything
	c.play();
	CHECK_EQ(c.advance(100), 0.0);
	CHECK_EQ(c.position(), 700.0);
	c.seek(900);                       // seeks are the user's, not limited
	CHECK_EQ(c.position(), 900.0);
	c.seek(100);
	CHECK_EQ(c.advance(50), 50.0);
	CHECK_EQ(c.position(), 150.0);
}

TEST(a_ceiling_past_the_end_is_the_end) {
	PlaybackClock c;
	c.setEnd(250);
	c.setCeiling(5000);
	c.play();
	c.advance(100);
	c.advance(100);
	CHECK_EQ(c.advance(100), 50.0);
	CHECK_EQ(c.position(), 250.0);
	CHECK(!c.playing());               // the end behaviour (Stop) still applies at the end
}

TEST(a_ceiling_and_a_growing_end_together_hold_a_lag) {
	PlaybackClock c;
	c.setEndBehavior(EndBehavior::Hold);
	c.setEnd(5000);
	c.play();
	c.setSpeedOverride(32.0);          // catching up
	c.setCeiling(5000 - 1000);
	double pos = 0.0;
	for (int i = 0; i < 20; ++i) pos += c.advance(16);
	CHECK_EQ(c.position(), 4000.0);    // stopped exactly 1000 ms behind the end, not past it
	c.clearSpeedOverride();
	for (int i = 0; i < 10; ++i) {     // the recording grows by 16 ms a frame; the position follows at the same distance
		c.setEnd(c.end() + 16);
		c.setCeiling(c.end() - 1000);
		c.advance(16);
	}
	CHECK_EQ(c.end() - c.position(), 1000.0);
	(void)pos;
}

TEST(a_negative_or_nan_ceiling_is_zero) {
	PlaybackClock c;
	c.setEnd(1000);
	c.play();
	c.setCeiling(-50);
	CHECK_EQ(c.ceiling(), 0.0);
	CHECK_EQ(c.advance(100), 0.0);
	c.setCeiling(std::numeric_limits<double>::quiet_NaN());
	CHECK_EQ(c.ceiling(), 0.0);
	CHECK_EQ(c.advance(100), 0.0);
}
