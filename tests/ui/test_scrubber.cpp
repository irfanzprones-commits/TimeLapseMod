// Phase 6 tests: the time line (marks, activity profile, positions), the seek governor and bookmark navigation.
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <vector>
#include "core/replay/timeline.hpp"
#include "core/replay/warp.hpp"
#include "core/ui/scrubber.hpp"
#include "core/ui/seek_governor.hpp"
#include "harness.hpp"
#include "rng.hpp"
#include "ui_rig.hpp"

using namespace ltl;
using namespace ltl::ui;

namespace {

// A timeline built by hand: `sessions` of the given lengths laid end to end, bookmarks at the given recording times, a density
// profile (events per 500 ms bin), no gaps.
replay::Timeline handTimeline(std::vector<std::uint64_t> sessionLengths, std::vector<std::uint64_t> bookmarkTimes, std::vector<std::uint16_t> density = {}) {
	replay::Timeline tl;
	std::uint64_t at = 0;
	std::uint32_t ordinal = 0;
	for (const std::uint64_t len : sessionLengths) {
		replay::SessionSpan s;
		s.ordinal = ordinal++;
		s.rtStart = at;
		s.duration = len;
		s.complete = true;
		tl.sessions.push_back(s);
		at += len;
	}
	for (std::size_t i = 0; i < bookmarkTimes.size(); ++i) {
		replay::Mark m;
		m.rt = bookmarkTimes[i];
		m.label = "m" + std::to_string(i);
		tl.bookmarks.push_back(m);
	}
	tl.density = std::move(density);
	return tl;
}

replay::TimeWarp plainWarp(const replay::Timeline& tl) {
	replay::WarpConfig w;
	w.idleCompression = false;
	return replay::TimeWarp::build(tl, w);
}

} // namespace

// ---- positions on the line ----

TEST(a_point_on_the_line_maps_to_a_fraction_and_back) {
	CHECK_EQ(fractionAtX(0, 200), 0.0);
	CHECK_EQ(fractionAtX(100, 200), 0.5);
	CHECK_EQ(fractionAtX(200, 200), 1.0);
	CHECK_EQ(fractionAtX(-50, 200), 0.0);   // beyond the ends it stops at them
	CHECK_EQ(fractionAtX(500, 200), 1.0);
	CHECK_EQ(fractionAtX(10, 0), 0.0);      // no line
	CHECK_EQ(fractionAtX(10, -5), 0.0);
	CHECK_EQ(fractionAtX(std::numeric_limits<double>::quiet_NaN(), 200), 0.0);
	CHECK_EQ(xAtFraction(0.25, 200), 50.0);
	CHECK_EQ(xAtFraction(-1, 200), 0.0);
	CHECK_EQ(xAtFraction(7, 200), 200.0);
	CHECK_EQ(xAtFraction(std::numeric_limits<double>::quiet_NaN(), 200), 0.0);
	for (double x = 0; x <= 333; x += 11.1) CHECK(std::fabs(xAtFraction(fractionAtX(x, 333), 333) - x) < 1e-9);
}

// ---- the model ----

TEST(an_empty_timeline_or_a_zero_width_gives_an_empty_model) {
	replay::Timeline tl;
	replay::TimeWarp w = plainWarp(tl);
	CHECK(buildScrubber(tl, w, 200).empty());
	const replay::Timeline one = handTimeline({10'000}, {5000}, {1, 2, 3});
	CHECK(!buildScrubber(one, plainWarp(one), 100).empty());
	// no width: the totals are known but there is nothing to draw
	for (const double width : {0.0, -3.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
		const ScrubberModel m = buildScrubber(one, plainWarp(one), width);
		CHECK_EQ(m.width, 0.0);
		CHECK(m.bookmarks.empty() && m.activity.empty() && m.sessionStarts.empty());
		CHECK_EQ(m.totalRecording, 10'000u);
	}
}

TEST(every_bookmark_is_a_mark_at_its_place_on_the_warped_line) {
	const replay::Timeline tl = handTimeline({10'000, 10'000}, {2000, 8000, 15'000});
	const replay::TimeWarp w = plainWarp(tl);
	const ScrubberModel m = buildScrubber(tl, w, 400);
	REQUIRE_EQ(m.bookmarks.size(), 3u);
	CHECK_EQ(m.bookmarks[0].x, 40.0);
	CHECK_EQ(m.bookmarks[1].x, 160.0);
	CHECK_EQ(m.bookmarks[2].x, 300.0);
	CHECK_EQ(m.bookmarks[0].rt, 2000u);
	CHECK_EQ(m.bookmarks[0].label, "m0");
	CHECK_EQ(m.bookmarks[2].count, 1u);
	// the second session starts halfway
	REQUIRE_EQ(m.sessionStarts.size(), 1u);
	CHECK_EQ(m.sessionStarts[0], 200.0);
	CHECK_EQ(m.totalRecording, 20'000u);
	CHECK_EQ(m.totalWarped, 20'000.0);
}

TEST(bookmarks_given_out_of_order_are_sorted_and_close_ones_form_one_mark_with_a_count) {
	// 4 bookmarks within 1 ms of each other and one far away, given in the wrong order
	const replay::Timeline tl = handTimeline({100'000}, {50'000, 10'000, 10'001, 10'000, 10'001});
	const ScrubberModel m = buildScrubber(tl, plainWarp(tl), 200);
	REQUIRE_EQ(m.bookmarks.size(), 2u);
	CHECK(m.bookmarks[0].x < m.bookmarks[1].x);
	CHECK_EQ(m.bookmarks[0].count, 4u);
	CHECK_EQ(m.bookmarks[0].label, "4 bookmarks");
	CHECK_EQ(m.bookmarks[0].rt, 10'000u);
	CHECK_EQ(m.bookmarks[1].count, 1u);
	CHECK_EQ(m.bookmarks[1].label, "m0");
}

TEST(marks_are_never_closer_than_the_minimum_gap) {
	Rng rng(7);
	for (int run = 0; run < 50; ++run) {
		std::vector<std::uint64_t> at;
		for (int i = 0; i < 60; ++i) at.push_back(rng.below(200'000));
		const replay::Timeline tl = handTimeline({200'000}, at);
		const ScrubberConfig cfg;
		const ScrubberModel m = buildScrubber(tl, plainWarp(tl), 300, cfg);
		std::uint32_t total = 0;
		for (std::size_t i = 0; i < m.bookmarks.size(); ++i) {
			total += m.bookmarks[i].count;
			if (i > 0) {
				CHECK(m.bookmarks[i].x - m.bookmarks[i - 1].x >= cfg.minTickGapPt);
			}
			CHECK(m.bookmarks[i].x >= 0.0 && m.bookmarks[i].x <= m.width);
		}
		CHECK_EQ(total, 60u);  // nothing is lost: every bookmark is in some mark
	}
}

TEST(the_activity_profile_peaks_where_the_edits_are) {
	// 10 bins of 500 ms: only bin 5 (2500..3000 ms) has events
	const replay::Timeline tl = handTimeline({5000}, {}, {0, 0, 0, 0, 0, 100, 0, 0, 0, 0});
	const ScrubberModel m = buildScrubber(tl, plainWarp(tl), 100, ScrubberConfig{5.0, 10.0, 400});
	REQUIRE_EQ(m.activity.size(), 10u);  // 100 points in columns of 10
	CHECK_EQ(m.columnWidth, 10.0);
	for (std::size_t c = 0; c < m.activity.size(); ++c) {
		if (c == 5) CHECK_EQ(m.activity[c], 255);
		else CHECK_EQ(m.activity[c], 0);
	}
}

TEST(a_quiet_stretch_stays_visible_next_to_a_burst) {
	// 100 events in one bin and 4 in the next: the square root keeps the quiet one above a pixel's worth of nothing
	const replay::Timeline tl = handTimeline({1000}, {}, {100, 4});
	const ScrubberModel m = buildScrubber(tl, plainWarp(tl), 100, ScrubberConfig{5.0, 50.0, 400});
	REQUIRE_EQ(m.activity.size(), 2u);
	CHECK_EQ(m.activity[0], 255);
	CHECK(m.activity[1] > 40);   // sqrt(4/100) * 255 = 51
	CHECK(m.activity[1] < 60);
}

TEST(the_activity_profile_has_at_most_the_configured_number_of_columns) {
	const replay::Timeline tl = handTimeline({600'000}, {}, std::vector<std::uint16_t>(1200, 3));
	ScrubberConfig cfg;
	cfg.maxColumns = 50;
	const ScrubberModel m = buildScrubber(tl, plainWarp(tl), 3000, cfg);
	CHECK_EQ(m.activity.size(), 50u);
	CHECK(std::fabs(m.columnWidth * 50 - 3000) < 1e-9);
	for (const std::uint8_t a : m.activity) CHECK_EQ(a, 255);  // an even pace: every column is "the busiest"
}

TEST(a_bookmark_beyond_the_end_of_the_recording_is_drawn_at_the_end_of_the_line) {
	// a recording cut short (or a mark from a longer one): the mark must not leave the bar
	const replay::Timeline tl = handTimeline({10'000}, {25'000});
	const ScrubberModel m = buildScrubber(tl, plainWarp(tl), 100);
	REQUIRE_EQ(m.bookmarks.size(), 1u);
	CHECK_EQ(m.bookmarks[0].x, 100.0);
	CHECK_EQ(m.bookmarks[0].rt, 25'000u);
}

TEST(the_activity_steps_are_rounded_to_the_nearest_not_cut) {
	// two columns, one bin each: 25 against 160 events; sqrt(25 / 160) * 255 = 100.8, which is 101 (a cut would give 100)
	const replay::Timeline tl = handTimeline({1000}, {}, {160, 25});
	const ScrubberModel m = buildScrubber(tl, plainWarp(tl), 100, ScrubberConfig{5.0, 50.0, 400});
	REQUIRE_EQ(m.activity.size(), 2u);
	CHECK_EQ(m.activity[0], 255);
	CHECK_EQ(m.activity[1], 101);
}

TEST(columns_narrower_than_a_density_bin_still_show_the_activity_of_their_bin) {
	// 20 columns of 50 ms over two 500 ms bins: each column lies inside one bin and gets that bin's pace
	const replay::Timeline tl = handTimeline({1000}, {}, {100, 25});
	const ScrubberModel m = buildScrubber(tl, plainWarp(tl), 100, ScrubberConfig{5.0, 5.0, 400});
	REQUIRE_EQ(m.activity.size(), 20u);
	for (std::size_t c = 0; c < 10; ++c) CHECK_EQ(m.activity[c], 255);
	for (std::size_t c = 10; c < 20; ++c) CHECK_EQ(m.activity[c], 128);  // sqrt(1/4) * 255 = 127.5
}

TEST(idle_time_that_is_skipped_takes_no_room_on_the_line) {
	// a 100 s recording with one 90 s gap: with idle compression the gap is 0.5 s of line, so a bookmark after it is near the start
	replay::Timeline tl = handTimeline({100'000}, {95'000});
	tl.gaps.push_back(replay::Gap{5000, 95'000});
	replay::WarpConfig wc;  // defaults: compress gaps over 3 s into 0.5 s
	const replay::TimeWarp w = replay::TimeWarp::build(tl, wc);
	REQUIRE(w.totalWarped() < 20'000.0);
	const ScrubberModel m = buildScrubber(tl, w, 100);
	REQUIRE_EQ(m.bookmarks.size(), 1u);
	CHECK(m.bookmarks[0].x > 25.0 && m.bookmarks[0].x < 60.0);
	CHECK_EQ(m.totalRecording, 100'000u);
}

TEST(the_stamp_changes_when_anything_the_model_depends_on_changes) {
	replay::Timeline a = handTimeline({10'000}, {1000}, {1, 2, 3});
	replay::TimeWarp w = plainWarp(a);
	const ScrubberStamp s0 = stampOf(a, w, 200);
	CHECK(s0 == stampOf(a, w, 200));
	CHECK(!(s0 == stampOf(a, w, 201)));  // another width
	replay::Timeline b = a;
	b.bookmarks.push_back(replay::Mark{2000, 0, "x"});
	CHECK(!(s0 == stampOf(b, w, 200)));
	replay::Timeline c = a;
	c.sessions[0].duration = 12'000;
	CHECK(!(s0 == stampOf(c, plainWarp(c), 200)));
	replay::Timeline d = a;
	d.density.push_back(4);
	CHECK(!(s0 == stampOf(d, w, 200)));
	replay::Timeline e = handTimeline({5000, 5000}, {1000}, {1, 2, 3});
	CHECK(!(s0 == stampOf(e, plainWarp(e), 200)));
}

// ---- reading the line ----

TEST(the_nearest_mark_within_the_tolerance_is_found) {
	const replay::Timeline tl = handTimeline({10'000}, {2000, 2300, 9000});
	const ScrubberModel m = buildScrubber(tl, plainWarp(tl), 1000);  // marks at x = 200, 230, 900
	REQUIRE_EQ(m.bookmarks.size(), 3u);
	CHECK(markAt(m, 200, 4) != nullptr);
	CHECK(markAt(m, 204, 4) != nullptr);   // the tolerance itself still counts
	CHECK(markAt(m, 196, 4) != nullptr);
	CHECK(markAt(m, 204.5, 4) == nullptr);
	CHECK_EQ(markAt(m, 203, 4)->label, "m0");
	CHECK_EQ(markAt(m, 229, 4)->label, "m1");
	CHECK_EQ(markAt(m, 214.9, 20)->label, "m0");  // between two: the nearer one
	CHECK_EQ(markAt(m, 215.1, 20)->label, "m1");
	CHECK(markAt(m, 500, 4) == nullptr);
	CHECK(markAt(ScrubberModel{}, 5, 100) == nullptr);
}

TEST(hovering_says_the_time_and_the_bookmark_under_the_pointer) {
	const replay::Timeline tl = handTimeline({125'000}, {60'000});
	const replay::TimeWarp w = plainWarp(tl);
	const ScrubberModel m = buildScrubber(tl, w, 500);  // 500 points for 125 s: 0.25 s per point; the mark is at x = 240
	CHECK_EQ(hoverText(m, w, 0), "0:00 / 2:05");
	CHECK_EQ(hoverText(m, w, 500), "2:05 / 2:05");
	CHECK_EQ(hoverText(m, w, 120), "0:30 / 2:05");
	CHECK_EQ(hoverText(m, w, 240), "1:00 / 2:05 - m0");
	CHECK_EQ(hoverText(m, w, 242), "1:00 / 2:05 - m0");
	CHECK_EQ(hoverText(m, w, 250), "1:02 / 2:05");   // the time follows the pointer, the label only within the tolerance
	CHECK_EQ(hoverText(ScrubberModel{}, w, 10), "");
	// a bookmark without a label still says what it is
	replay::Timeline u = tl;
	u.bookmarks[0].label.clear();
	const ScrubberModel mu = buildScrubber(u, w, 500);
	CHECK_EQ(hoverText(mu, w, 240), "1:00 / 2:05 - bookmark");
	// a very long label is cut, not allowed to stretch the tip across the screen
	replay::Timeline v = tl;
	v.bookmarks[0].label = std::string(100, 'x');
	const ScrubberModel mv = buildScrubber(v, w, 500);
	CHECK_EQ(hoverText(mv, w, 240), "1:00 / 2:05 - " + std::string(37, 'x') + "...");
}

TEST(the_next_and_previous_bookmark_never_stick_on_the_one_you_are_at) {
	const replay::Timeline tl = handTimeline({20'000}, {1000, 5000, 9000});
	std::uint64_t rt = 0;
	CHECK(nextBookmark(tl, 0, rt));
	CHECK_EQ(rt, 1000u);
	CHECK(nextBookmark(tl, 1000, rt));   // strictly after
	CHECK_EQ(rt, 5000u);
	CHECK(nextBookmark(tl, 8999, rt));
	CHECK_EQ(rt, 9000u);
	CHECK(!nextBookmark(tl, 9000, rt));
	CHECK(!nextBookmark(tl, 19'999, rt));
	CHECK(previousBookmark(tl, 20'000, rt));
	CHECK_EQ(rt, 9000u);
	CHECK(previousBookmark(tl, 9000, rt));   // at a bookmark: the one before (it is not "1 s behind" itself)
	CHECK_EQ(rt, 5000u);
	CHECK(previousBookmark(tl, 5500, rt));   // just after arriving at one: skips it, goes to the one before
	CHECK_EQ(rt, 1000u);
	CHECK(previousBookmark(tl, 6000, rt));   // a full second behind: that one counts
	CHECK_EQ(rt, 5000u);
	CHECK(!previousBookmark(tl, 1500, rt));
	CHECK(!previousBookmark(tl, 0, rt));
	CHECK(previousBookmark(tl, 5000, rt, 0));  // without the grace period, the one you stand on is "previous"
	CHECK_EQ(rt, 5000u);
	const replay::Timeline none = handTimeline({1000}, {});
	CHECK(!nextBookmark(none, 0, rt));
	CHECK(!previousBookmark(none, 1000, rt));
}

TEST(stepping_through_unsorted_bookmarks_visits_each_once_in_time_order) {
	const replay::Timeline tl = handTimeline({50'000}, {40'000, 10'000, 30'000, 20'000});
	std::uint64_t rt = 0, at = 0;
	std::vector<std::uint64_t> seen;
	while (nextBookmark(tl, at, rt)) {
		seen.push_back(rt);
		at = rt;
	}
	CHECK((seen == std::vector<std::uint64_t>{10'000, 20'000, 30'000, 40'000}));
	seen.clear();
	at = 50'000;
	while (previousBookmark(tl, at, rt)) {
		seen.push_back(rt);
		at = rt;
	}
	CHECK((seen == std::vector<std::uint64_t>{40'000, 30'000, 20'000, 10'000}));
}

// ---- the seek governor ----

TEST(the_first_position_is_sought_at_once) {
	SeekGovernor g;
	g.begin();
	CHECK(!g.pending());
	CHECK(!g.next(0.0).has_value());
	g.request(0.3);
	CHECK(g.pending());
	const auto s = g.next(0.0);
	REQUIRE(s.has_value());
	CHECK_EQ(*s, 0.3);
	CHECK(!g.pending());
	CHECK(!g.next(0.0).has_value());  // nothing new
}

TEST(only_the_newest_wish_is_sought) {
	SeekGovernor g;
	g.begin();
	g.request(0.1);
	g.request(0.2);
	g.request(0.9);
	const auto s = g.next(0.0);
	REQUIRE(s.has_value());
	CHECK_EQ(*s, 0.9);
	CHECK(!g.next(0.0).has_value());
}

TEST(after_a_costly_seek_the_next_one_waits_a_multiple_of_the_cost) {
	SeekGovernor g(SeekGovernorConfig{2.0, 250.0, 1e-9});
	g.begin();
	g.request(0.1);
	REQUIRE(g.next(1000.0).has_value());
	g.done(1000.0, 20.0);          // took 20 ms: the next one may come at 1000 + 40
	CHECK_EQ(g.lastCostMs(), 20.0);
	g.request(0.2);
	CHECK(!g.next(1039.9).has_value());
	CHECK(g.pending());            // the wish is kept, not lost
	const auto s = g.next(1040.0);
	REQUIRE(s.has_value());
	CHECK_EQ(*s, 0.2);
}

TEST(the_wait_is_never_longer_than_the_maximum_and_a_broken_cost_counts_as_nothing) {
	SeekGovernor g(SeekGovernorConfig{2.0, 250.0, 1e-9});
	g.begin();
	g.request(0.1);
	g.next(0.0);
	g.done(0.0, 5000.0);
	g.request(0.2);
	CHECK(!g.next(249.0).has_value());
	CHECK(g.next(250.0).has_value());
	g.done(250.0, std::numeric_limits<double>::quiet_NaN());
	CHECK_EQ(g.lastCostMs(), 0.0);
	g.request(0.3);
	CHECK(g.next(250.0).has_value());  // no cost, no wait
	g.done(250.0, -4.0);
	CHECK_EQ(g.lastCostMs(), 0.0);
}

TEST(the_end_of_a_drag_is_sought_at_once_whatever_the_last_seek_cost) {
	SeekGovernor g;
	g.begin();
	g.request(0.1);
	g.next(0.0);
	g.done(0.0, 100.0);
	g.request(0.5);
	CHECK(!g.next(10.0).has_value());   // still waiting
	g.end(0.6);
	CHECK(!g.dragging());
	const auto s = g.next(10.0);
	REQUIRE(s.has_value());
	CHECK_EQ(*s, 0.6);
}

TEST(ending_a_drag_with_nothing_asked_for_and_no_position_does_nothing) {
	SeekGovernor g;
	g.begin();
	g.end(std::numeric_limits<double>::quiet_NaN());
	CHECK(!g.pending());
	CHECK(!g.next(0.0).has_value());
	g.begin();
	g.request(0.4);
	g.end(std::numeric_limits<double>::quiet_NaN());  // the pending wish becomes the final one
	const auto s = g.next(0.0);
	REQUIRE(s.has_value());
	CHECK_EQ(*s, 0.4);
}

TEST(a_position_equal_to_the_one_just_sought_is_not_sought_again_during_a_drag) {
	SeekGovernor g;
	g.begin();
	g.request(0.5);
	g.next(0.0);
	g.done(0.0, 0.0);
	g.request(0.5);
	CHECK(!g.next(1000.0).has_value());
	CHECK(!g.pending());
	g.request(0.5 + 1e-12);   // closer than epsilon: the same position
	CHECK(!g.next(1000.0).has_value());
	g.request(0.6);
	CHECK(g.next(1000.0).has_value());
}

TEST(a_jump_is_sought_even_when_it_is_the_same_position_as_last_time) {
	SeekGovernor g;
	g.jump(0.0);
	REQUIRE(g.next(0.0).has_value());
	g.done(0.0, 1.0);
	// playing moved the position away; "go to the start" again must seek again
	g.jump(0.0);
	const auto s = g.next(10.0);
	REQUIRE(s.has_value());
	CHECK_EQ(*s, 0.0);
	g.jump(std::numeric_limits<double>::quiet_NaN());
	CHECK(!g.pending());
}

TEST(positions_are_clamped_and_nan_is_ignored) {
	SeekGovernor g;
	g.begin();
	g.request(-3.0);
	CHECK_EQ(*g.next(0.0), 0.0);
	g.done(0.0, 0.0);
	g.request(7.0);
	CHECK_EQ(*g.next(0.0), 1.0);
	g.done(0.0, 0.0);
	g.request(std::numeric_limits<double>::quiet_NaN());
	CHECK(!g.pending());
	g.request(std::numeric_limits<double>::infinity());   // clamps to 1.0: the position that was just sought
	CHECK(!g.next(0.0).has_value());
	g.request(-std::numeric_limits<double>::infinity());
	const auto s = g.next(0.0);
	REQUIRE(s.has_value());
	CHECK_EQ(*s, 0.0);
}

TEST(reset_forgets_everything) {
	SeekGovernor g;
	g.begin();
	g.request(0.5);
	g.next(0.0);
	g.done(0.0, 100.0);
	g.request(0.7);
	g.reset();
	CHECK(!g.pending());
	CHECK(!g.dragging());
	CHECK_EQ(g.lastCostMs(), 0.0);
	g.request(0.5);  // the same as the position sought before the reset: it is sought, the reset forgot it
	CHECK(g.next(0.0).has_value());
}

TEST(a_dragged_pointer_costs_one_seek_per_frame_at_most_and_the_last_position_is_always_reached) {
	for (std::uint64_t seed = 1; seed <= 200; ++seed) {
		Rng rng(seed);
		SeekGovernor g;
		const double cost = static_cast<double>(rng.range(0, 80));
		double now = 0.0;
		double lastSeekAt = -1e9;
		double lastTarget = -1;
		double lastSought = -1;
		g.begin();
		int seeks = 0;
		const int frames = rng.range(5, 80);
		for (int f = 0; f < frames; ++f) {
			now += 16.0;
			const int moves = rng.range(0, 12);  // pointer moves between frames
			for (int i = 0; i < moves; ++i) {
				lastTarget = static_cast<double>(rng.range(0, 1000)) / 1000.0;
				g.request(lastTarget);
			}
			if (const auto s = g.next(now)) {
				++seeks;
				// the waiting rule: not before costFactor * last cost has passed
				if (lastSeekAt > -1e8 && now - lastSeekAt < std::min(2.0 * cost, 250.0) - 1e-9) {
					th::report(__FILE__, __LINE__, "a seek came too early, seed " + std::to_string(seed));
					return;
				}
				lastSeekAt = now;
				lastSought = *s;
				g.done(now, cost);
			}
		}
		// the pointer is released
		now += 16.0;
		g.end(lastTarget);
		const auto fin = g.next(now);
		if (lastTarget >= 0 && lastSought != lastTarget) {
			if (!fin.has_value() || *fin != lastTarget) {
				th::report(__FILE__, __LINE__, "the final position was not reached, seed " + std::to_string(seed));
				return;
			}
		}
		// never more than one seek per frame, and with a costly seek far fewer
		if (seeks > frames) {
			th::report(__FILE__, __LINE__, "more seeks than frames");
			return;
		}
	}
	++th::checks();
}
