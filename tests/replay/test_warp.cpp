// Phase 4 tests: idle compression and adaptive speed (src/core/replay/warp.*): the map between recording time and playing time.
#include <algorithm>
#include <cmath>
#include "scaffold.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace ltl::replay;

namespace {

// A timeline with one session whose activity happens at the given times (ms) and which lasts `duration`.
Timeline oneSession(const std::vector<TimeMs>& activity, TimeMs duration) {
	TimelineBuilder b;
	b.beginSession(0, 0, 0);
	b.event(0, SessionStart{});
	for (const TimeMs t : activity) {
		ObjectsDeleted d;
		d.ids = {1};
		b.event(t, d);
	}
	b.keyframeTime(duration);
	b.endSession(true, 0);
	return b.view();
}

Timeline fromScript(const sim::Script& sc) {
	TimelineBuilder b;
	std::uint32_t ordinal = 0;
	bool open = false;
	for (const sim::Step& s : sc.steps) {
		if (s.isKeyframe) {
			b.keyframeTime(s.t);
			continue;
		}
		if (std::holds_alternative<SessionStart>(s.event.payload)) {
			if (open) b.endSession(true, 0);
			b.beginSession(ordinal++, 0, 0);
			open = true;
		}
		b.event(s.event.t, s.event.payload);
	}
	b.endSession(true, 0);
	return b.view();
}

constexpr double kEps = 1e-6;

} // namespace

TEST(settings_are_sanitized_into_ranges_that_work) {
	WarpConfig c;
	c.idleThresholdMs = 10;
	c.idleCompressedMs = 99999;
	c.adaptiveMin = 0.0;
	c.adaptiveMax = 1000.0;
	c.adaptiveStrength = 5.0;
	const WarpConfig s = sanitized(c);
	CHECK_EQ(s.idleThresholdMs, kMinGapMs);                 // shorter gaps are not recorded in the profile
	CHECK_EQ(s.idleCompressedMs, kMinGapMs);                // never longer than the threshold
	CHECK(s.adaptiveMin >= 0.05 && s.adaptiveMin <= 1.0);
	CHECK(s.adaptiveMax >= 1.0 && s.adaptiveMax <= 20.0);
	CHECK(s.adaptiveStrength >= 0.0 && s.adaptiveStrength <= 1.0);
	WarpConfig nan;
	nan.adaptiveMin = std::nan("");
	nan.adaptiveMax = std::nan("");
	nan.adaptiveStrength = std::nan("");
	const WarpConfig n = sanitized(nan);
	CHECK(n.adaptiveMin >= 0.05 && n.adaptiveMin <= 1.0);
	CHECK(n.adaptiveMax >= 1.0 && n.adaptiveMax <= 20.0);
	CHECK(n.adaptiveStrength >= 0.0 && n.adaptiveStrength <= 1.0);
	WarpConfig huge;
	huge.idleThresholdMs = 1ull << 60;
	CHECK(sanitized(huge).idleThresholdMs <= 24ull * 3'600'000);
	// the defaults are left alone
	const WarpConfig d = sanitized(WarpConfig{});
	CHECK_EQ(d.idleThresholdMs, 3000);
	CHECK_EQ(d.idleCompressedMs, 500);
	CHECK(!d.adaptive);
	CHECK(d.idleCompression);
}

TEST(without_gaps_warped_time_is_recording_time) {
	const Timeline tl = oneSession({500, 1000, 1500, 2000, 2500, 3000}, 3000);
	const TimeWarp w = TimeWarp::build(tl, {});
	CHECK_EQ(w.totalRecording(), 3000);
	CHECK_EQ(w.totalWarped(), 3000.0);
	CHECK_EQ(w.skippedMs(), 0);
	CHECK_EQ(w.segmentCount(), 1);
	for (std::uint64_t rt : {0u, 1u, 999u, 3000u}) CHECK_EQ(w.toWarped(rt), static_cast<double>(rt));
}

TEST(a_long_quiet_stretch_is_played_in_half_a_second) {
	// edits at 1 s and 11 s: the ten seconds between them are idle
	const Timeline tl = oneSession({1000, 11000}, 11000);
	const TimeWarp w = TimeWarp::build(tl, {});
	CHECK_EQ(w.totalRecording(), 11000);
	CHECK_EQ(w.totalWarped(), 1000.0 + 500.0);
	CHECK_EQ(w.skippedMs(), 9500);
	CHECK_EQ(w.toWarped(1000), 1000.0);
	CHECK(std::abs(w.toWarped(6000) - 1250.0) < kEps);   // half way through the gap: half of the 500 ms
	CHECK(std::abs(w.toWarped(11000) - 1500.0) < kEps);
	CHECK_EQ(w.toRecording(1000.0), 1000);
	CHECK(std::abs(static_cast<double>(w.toRecording(1250.0)) - 6000.0) <= 1.0);
	CHECK_EQ(w.toRecording(1500.0), 11000);
}

TEST(only_gaps_longer_than_the_threshold_are_compressed) {
	// a 3000 ms gap is left alone (the threshold is "longer than"), a 3001 ms gap is compressed
	const Timeline a = oneSession({0, 3000}, 3000);
	CHECK_EQ(TimeWarp::build(a, {}).totalWarped(), 3000.0);
	const Timeline b = oneSession({0, 3001}, 3001);
	CHECK_EQ(TimeWarp::build(b, {}).totalWarped(), 500.0);
	// the threshold and the target are settings
	WarpConfig c;
	c.idleThresholdMs = 1000;
	c.idleCompressedMs = 100;
	const Timeline d = oneSession({0, 2000, 2500}, 2500);
	CHECK_EQ(TimeWarp::build(d, c).totalWarped(), 100.0 + 500.0);
	c.idleThresholdMs = 100;  // below what the profile records: raised to 500
	CHECK_EQ(TimeWarp::build(oneSession({0, 400, 800}, 800), c).totalWarped(), 800.0);
}

TEST(idle_compression_can_be_switched_off) {
	WarpConfig c;
	c.idleCompression = false;
	const Timeline tl = oneSession({1000, 60000}, 60000);
	const TimeWarp w = TimeWarp::build(tl, c);
	CHECK_EQ(w.totalWarped(), 60000.0);
	CHECK_EQ(w.skippedMs(), 0);
}

TEST(a_gap_can_be_squeezed_to_nothing_and_playing_jumps_over_it) {
	WarpConfig c;
	c.idleCompressedMs = 0;
	const Timeline tl = oneSession({1000, 9000}, 9000);
	const TimeWarp w = TimeWarp::build(tl, c);
	CHECK_EQ(w.totalWarped(), 1000.0);
	CHECK_EQ(w.toWarped(1000), 1000.0);
	CHECK_EQ(w.toWarped(5000), 1000.0);
	CHECK_EQ(w.toWarped(9000), 1000.0);
	CHECK_EQ(w.toRecording(1000.0), 9000);   // the largest recording time at that warped time: the far side of the gap
	CHECK_EQ(w.toRecording(999.0), 999);
}

TEST(the_gaps_of_several_sessions_all_count) {
	TimelineBuilder b;
	for (std::uint32_t s = 0; s < 3; ++s) {
		b.beginSession(s, 0, 0);
		b.event(0, SessionStart{});
		ObjectsDeleted d;
		d.ids = {1};
		b.event(1000, d);
		b.event(21000, d);  // 20 s idle in every session
		b.endSession(true, 0);
	}
	const Timeline tl = b.view();
	const TimeWarp w = TimeWarp::build(tl, {});
	CHECK_EQ(w.totalRecording(), 63000);
	CHECK_EQ(w.totalWarped(), 3.0 * (1000.0 + 500.0));
	CHECK_EQ(w.skippedMs(), 3 * 19500);
	// the session starts keep their place: session 2 starts at recording time 21000 = warped 1500
	CHECK(std::abs(w.toWarped(21000) - 1500.0) < kEps);
}

TEST(the_map_is_monotone_and_its_inverse_is_the_largest_time_that_fits) {
	for (std::uint64_t seed = 1; seed <= 30; ++seed) {
		const Timeline tl = fromScript(rp::scriptOf(seed, static_cast<std::uint32_t>(1 + seed % 3), 40, 15, false, seed % 4 == 0));
		for (int mode = 0; mode < 4; ++mode) {
			WarpConfig c;
			c.idleCompression = mode != 0;
			c.adaptive = mode >= 2;
			c.adaptiveStrength = mode == 3 ? 1.0 : 0.5;
			c.adaptiveMinEvents = 1;
			const TimeWarp w = TimeWarp::build(tl, c);
			const std::uint64_t total = w.totalRecording();
			CHECK_EQ(total, tl.total());
			if (total > 2'000'000) continue;  // brute force below walks every millisecond
			// warped time of every millisecond, monotone, ending at the total
			std::vector<double> W(total + 1);
			for (std::uint64_t rt = 0; rt <= total; ++rt) W[rt] = w.toWarped(rt);
			for (std::uint64_t rt = 1; rt <= total; ++rt) CHECK(W[rt] >= W[rt - 1]);
			CHECK(std::abs(W[total] - w.totalWarped()) < kEps);
			CHECK_EQ(W[0], 0.0);
			// the inverse: for arbitrary warped times, the largest recording time whose warped time does not exceed it
			Rng r(seed * 100 + static_cast<std::uint64_t>(mode));
			for (int i = 0; i < 300; ++i) {
				const double x = static_cast<double>(r.below(1'000'000)) / 1'000'000.0 * w.totalWarped();
				const std::uint64_t got = w.toRecording(x);
				// W is monotone, so the largest rt with W[rt] <= x is found by bisection (an independent computation)
				const auto firstAbove = std::upper_bound(W.begin(), W.end(), x + 1e-9);
				const std::uint64_t want = static_cast<std::uint64_t>(firstAbove - W.begin()) - 1;
				CHECK_EQ(got, want);
			}
			// and the way back is exact whenever time actually passes there
			if (c.idleCompression && !c.adaptive) continue;  // (a compressed gap is checked in the tests above)
			for (std::uint64_t rt = 0; rt < total; rt += 1 + r.below(50)) CHECK_EQ(w.toRecording(W[rt]), rt);
		}
	}
}

TEST(the_inverse_is_exact_inside_compressed_gaps_too) {
	const Timeline tl = oneSession({0, 1000, 21000, 21400}, 21400);
	const TimeWarp w = TimeWarp::build(tl, {});
	for (std::uint64_t rt = 0; rt <= 21400; ++rt) CHECK_EQ(w.toRecording(w.toWarped(rt)), rt);
}

TEST(the_inverse_never_reaches_the_next_piece_from_below) {
	// a warped time a hair below the start of a piece belongs to the last millisecond before it, whatever the rounding says
	const Timeline tl = oneSession({0, 1000, 21000, 21400}, 21400);
	const TimeWarp w = TimeWarp::build(tl, {});
	for (const std::uint64_t boundary : {1000u, 21000u}) {
		const double at = w.toWarped(boundary);
		for (const double below : {std::nextafter(at, 0.0), at - 1e-9, at - 1e-7, at - 4e-7}) CHECK_EQ(w.toRecording(below), boundary - 1);
		CHECK_EQ(w.toRecording(at), boundary);
	}
}

TEST(out_of_range_times_are_clamped) {
	const Timeline tl = oneSession({1000, 20000}, 20000);
	const TimeWarp w = TimeWarp::build(tl, {});
	CHECK_EQ(w.toWarped(99'999'999), w.totalWarped());
	CHECK_EQ(w.toRecording(-5.0), 0);
	CHECK_EQ(w.toRecording(std::nan("")), 0);
	CHECK_EQ(w.toRecording(1e18), w.totalRecording());
	CHECK_EQ(w.toRecording(std::numeric_limits<double>::infinity()), w.totalRecording());
	const TimeWarp empty = TimeWarp::build(Timeline{}, {});
	CHECK_EQ(empty.totalWarped(), 0.0);
	CHECK_EQ(empty.toWarped(10), 0.0);
	CHECK_EQ(empty.toRecording(10.0), 0);
}

// ---------------------------------------------------------------------------------------------
// adaptive speed
// ---------------------------------------------------------------------------------------------

namespace {

// 24 s in three zones of 8 s: a trickle (1 edit a second), a steady pace (10 a second), a burst (40 a second)
Timeline burstTimeline() {
	std::vector<TimeMs> t;
	for (TimeMs s = 500; s < 8000; s += 1000) t.push_back(s);
	for (TimeMs s = 8000; s < 16000; s += 100) t.push_back(s);
	for (TimeMs s = 16000; s <= 24000; s += 25) t.push_back(s);
	return oneSession(t, 24000);
}

double rateAround(const TimeWarp& w, std::uint64_t rt) { return w.toWarped(rt + 100) - w.toWarped(rt); }  // warped ms per 100 recording ms

} // namespace

TEST(adaptive_speed_is_off_by_default_and_without_enough_events) {
	const Timeline tl = burstTimeline();
	const TimeWarp plain = TimeWarp::build(tl, {});
	CHECK_EQ(plain.totalWarped(), static_cast<double>(tl.total()));
	WarpConfig c;
	c.adaptive = true;
	c.adaptiveMinEvents = 100000;  // not enough activity to say what the pace is
	CHECK_EQ(TimeWarp::build(tl, c).totalWarped(), plain.totalWarped());
	c.adaptiveMinEvents = 1;
	c.adaptiveStrength = 0.0;
	CHECK_EQ(TimeWarp::build(tl, c).totalWarped(), plain.totalWarped());
}

TEST(adaptive_speed_slows_busy_stretches_and_speeds_quiet_ones) {
	const Timeline tl = burstTimeline();
	WarpConfig c;
	c.adaptive = true;
	c.adaptiveMinEvents = 1;
	const TimeWarp w = TimeWarp::build(tl, c);
	// warped ms per 100 recording ms: > 100 = played slower than the recording's own pace, < 100 = faster
	const double quiet = rateAround(w, 4000);
	const double steady = rateAround(w, 12000);
	const double busy = rateAround(w, 20000);
	CHECK(quiet < 100.0 - 1e-6);
	CHECK(std::abs(steady - 100.0) < 1e-6);  // the steady pace is the reference: untouched
	CHECK(busy > 100.0 + 1e-6);
	CHECK(quiet < steady && steady < busy);
	// within the bounds: between 1/adaptiveMax and 1/adaptiveMin of the recording's pace
	const WarpConfig s = sanitized(c);
	for (std::uint64_t rt = 0; rt < 24000; rt += 100) {
		const double rate = rateAround(w, rt) / 100.0;
		CHECK(rate >= 1.0 / s.adaptiveMax - 1e-9);
		CHECK(rate <= 1.0 / s.adaptiveMin + 1e-9);
	}
	// stronger adaptation spreads the speeds further apart
	WarpConfig strong = c;
	strong.adaptiveStrength = 1.0;
	const TimeWarp ws = TimeWarp::build(tl, strong);
	CHECK(rateAround(ws, 20000) > busy);
	CHECK(rateAround(ws, 4000) < quiet);
	// the whole thing is a different length than the recording, in both directions of the speed-up
	CHECK(std::abs(w.totalWarped() - static_cast<double>(tl.total())) > 1.0);
}

TEST(adaptive_speed_bounds_are_settings) {
	const Timeline tl = burstTimeline();
	WarpConfig c;
	c.adaptive = true;
	c.adaptiveMinEvents = 1;
	c.adaptiveStrength = 1.0;
	c.adaptiveMin = 0.5;
	c.adaptiveMax = 2.0;
	const TimeWarp w = TimeWarp::build(tl, c);
	for (std::uint64_t rt = 0; rt < 24000; rt += 100) {
		const double rate = rateAround(w, rt) / 100.0;
		CHECK(rate >= 0.5 - 1e-9);
		CHECK(rate <= 2.0 + 1e-9);
	}
}

TEST(adaptive_speed_and_idle_compression_work_together) {
	// a quiet hour inside a busy recording still plays in half a second
	std::vector<TimeMs> t;
	for (TimeMs s = 0; s < 10000; s += 100) t.push_back(s);
	for (TimeMs s = 3'610'000; s < 3'620'000; s += 100) t.push_back(s);
	const Timeline tl = oneSession(t, 3'620'000);
	WarpConfig c;
	c.adaptive = true;
	c.adaptiveMinEvents = 1;
	const TimeWarp w = TimeWarp::build(tl, c);
	CHECK(w.totalWarped() < 40'000.0);
	CHECK(w.skippedMs() > 3'500'000);
	CHECK(w.totalWarped() > 500.0);
}

TEST(a_timeline_that_grows_gets_a_warp_that_agrees_where_they_overlap) {
	// the live case: the warp of the first part of a recording equals the warp of the whole one up to that part
	// (no adaptation: with it the pace reference moves as the recording grows)
	const sim::Script sc = rp::scriptOf(8, 1, 200, 40, false);
	const Timeline full = fromScript(sc);
	const std::uint64_t cutAt = full.total() / 2;
	TimelineBuilder b;
	b.beginSession(0, 0, 0);
	for (const sim::Step& s : sc.steps) {
		if (s.isKeyframe) {
			if (s.t <= cutAt) b.keyframeTime(s.t);
		} else if (s.event.t <= cutAt) {
			b.event(s.event.t, s.event.payload);
		}
	}
	const Timeline part = b.view();
	const TimeWarp wp = TimeWarp::build(part, {});
	const TimeWarp wf = TimeWarp::build(full, {});
	// the last edit before the cut: from there on the part only knows a quiet stretch that the whole may know as a longer one
	std::uint64_t lastEdit = 0;
	for (const sim::Step& s : sc.steps)
		if (!s.isKeyframe && isActivity(s.event.payload) && s.event.t <= cutAt) lastEdit = (std::max)(lastEdit, static_cast<std::uint64_t>(s.event.t));
	CHECK(lastEdit > 1000);
	for (std::uint64_t rt = 0; rt <= lastEdit; rt += 31) CHECK(std::abs(wp.toWarped(rt) - wf.toWarped(rt)) < kEps);
	CHECK(std::abs(wp.toWarped(lastEdit) - wf.toWarped(lastEdit)) < kEps);
}
