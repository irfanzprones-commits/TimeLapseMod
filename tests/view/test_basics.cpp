// Phase 5 tests: the small parts of the replay view: geometry, colours, the frame budget and the level-of-detail rule.
#include <cmath>
#include <limits>
#include "view_rig.hpp"

using namespace ltl;
using namespace ltl::view;

// ---- geometry ----

TEST(rectangles_that_touch_intersect_and_nothing_intersects_nothing) {
	const Rect a{0, 0, 10, 10};
	CHECK(a.intersects(Rect{10, 10, 20, 20}));
	CHECK(a.intersects(Rect{-5, 2, 0, 3}));
	CHECK(!a.intersects(Rect{10.001, 0, 20, 10}));
	CHECK(!a.intersects(Rect::nothing()));
	CHECK(!Rect::nothing().intersects(a));
	CHECK(Rect::nothing().isEmpty());
	CHECK(!a.isEmpty());
	CHECK(a.contains(Vec2{10, 0}));
	CHECK(!a.contains(Vec2{10.5, 0}));
	const double nan = std::numeric_limits<double>::quiet_NaN();
	CHECK(!a.intersects(Rect{nan, 0, 1, 1}));
}

TEST(including_rectangles_grows_the_union_and_nothing_is_the_identity) {
	Rect r = Rect::nothing();
	r.include(Rect{1, 2, 3, 4});
	CHECK(r == (Rect{1, 2, 3, 4}));
	r.include(Rect{-5, 0, 0, 10});
	CHECK(r == (Rect{-5, 0, 3, 10}));
	r.include(Rect::nothing());
	CHECK(r == (Rect{-5, 0, 3, 10}));
	CHECK_EQ(r.width(), 8.0);
	CHECK_EQ(r.height(), 10.0);
	CHECK_EQ(r.center().x, -1.0);
	CHECK_EQ(r.center().y, 5.0);
}

TEST(the_visible_part_of_the_level_is_the_viewport_over_the_zoom) {
	const Rect v = visibleRect(Camera{Vec2{100, 50}, 2.0}, Size{400, 200});
	CHECK(v == (Rect{0, 0, 200, 100}));
	const Rect w = visibleRect(Camera{Vec2{0, 0}, 0.5}, Size{400, 200});
	CHECK(w == (Rect{-400, -200, 400, 200}));
	// a broken zoom is treated as 1
	CHECK(visibleRect(Camera{Vec2{0, 0}, 0.0}, Size{10, 10}) == (Rect{-5, -5, 5, 5}));
	CHECK(visibleRect(Camera{Vec2{0, 0}, -3.0}, Size{10, 10}) == (Rect{-5, -5, 5, 5}));
}

TEST(fitting_a_box_frames_it_with_a_margin_inside_the_zoom_limits) {
	const Size vp{800, 400};
	// 1000 x 100 box, no margin: the width decides (800 / 1000)
	Camera c = fitCamera(Rect{0, 0, 1000, 100}, vp, 0.0, 0.01, 10.0);
	CHECK_EQ(c.zoom, 0.8);
	CHECK_EQ(c.center.x, 500.0);
	CHECK_EQ(c.center.y, 50.0);
	// a margin of 10 % on each side makes the box 1.2 times bigger
	c = fitCamera(Rect{0, 0, 1000, 100}, vp, 0.1, 0.01, 10.0);
	CHECK(std::fabs(c.zoom - 800.0 / 1200.0) < 1e-12);
	// a tall box: the height decides
	c = fitCamera(Rect{0, 0, 10, 2000}, vp, 0.0, 0.01, 10.0);
	CHECK_EQ(c.zoom, 0.2);
	// a point: the minimum extent (30) keeps the zoom finite, and the limits apply
	c = fitCamera(Rect{5, 5, 5, 5}, vp, 0.0, 0.01, 4.0);
	CHECK_EQ(c.zoom, 4.0);
	c = fitCamera(Rect{0, 0, 1e9, 1e9}, vp, 0.0, 0.02, 4.0);
	CHECK_EQ(c.zoom, 0.02);
}

TEST(a_broken_zoom_is_clamped_to_the_lower_limit) {
	CHECK_EQ(clampZoom(std::numeric_limits<double>::quiet_NaN(), 0.1, 2.0), 0.1);
	CHECK_EQ(clampZoom(-1.0, 0.1, 2.0), 0.1);
	CHECK_EQ(clampZoom(0.0, 0.1, 2.0), 0.1);
	CHECK_EQ(clampZoom(5.0, 0.1, 2.0), 2.0);
	CHECK_EQ(clampZoom(0.5, 0.1, 2.0), 0.5);
	CHECK_EQ(clampZoom(std::numeric_limits<double>::infinity(), 0.1, 2.0), 2.0);
}

// ---- colours ----

TEST(an_empty_level_header_gives_gds_default_colours) {
	ColorTable t;
	CHECK(t.background() == (Rgb{40, 125, 255}));
	CHECK(t.resolve(1001) == (Rgb{0, 102, 255}));
	CHECK(t.resolve(1004) == (Rgb{255, 255, 255}));
	CHECK(t.resolve(1005) == (Rgb{125, 255, 0}));
	CHECK(t.resolve(1006) == (Rgb{0, 255, 255}));
	CHECK(t.resolve(1010) == (Rgb{0, 0, 0}));
	CHECK(t.resolve(0) == (Rgb{255, 255, 255}));   // "the object's own default": untinted
	CHECK(t.resolve(77) == (Rgb{255, 255, 255}));  // a channel the level does not define
	CHECK(t.resolve(5000) == (Rgb{255, 255, 255}));
	ColorTable loaded;
	loaded.load({});
	CHECK_EQ(loaded.fingerprint(), t.fingerprint());
}

TEST(channels_are_read_from_ks38) {
	ColorTable t;
	t.load({{"kS38", "1_255_2_0_3_0_11_255_12_255_13_255_4_-1_6_5_7_1_15_1_18_0_8_1|1_10_2_20_3_30_6_6|"}});
	CHECK(t.resolve(5) == (Rgb{255, 0, 0}));
	CHECK(t.resolve(6) == (Rgb{10, 20, 30}));
	CHECK(t.resolve(7) == (Rgb{255, 255, 255}));
	CHECK(t.background() == (Rgb{40, 125, 255}));  // not mentioned: the default stays
}

TEST(a_channel_that_copies_another_shows_the_colour_it_copies) {
	ColorTable t;
	t.load({{"kS38", "1_255_2_0_3_0_6_5|1_0_2_255_3_0_6_6_9_5|1_1_2_1_3_1_6_7_9_6"}});
	CHECK(t.resolve(5) == (Rgb{255, 0, 0}));
	CHECK(t.resolve(6) == (Rgb{255, 0, 0}));  // copies 5, ignoring its own green
	CHECK(t.resolve(7) == (Rgb{255, 0, 0}));  // copies 6, which copies 5
}

TEST(copy_cycles_end_and_a_channel_that_copies_itself_shows_its_own_colour) {
	ColorTable t;
	t.load({{"kS38", "1_1_2_2_3_3_6_8_9_9|1_4_2_5_3_6_6_9_9_8|1_7_2_8_3_9_6_10_9_10"}});
	CHECK(t.resolve(8) == (Rgb{1, 2, 3}));
	CHECK(t.resolve(9) == (Rgb{4, 5, 6}));
	CHECK(t.resolve(10) == (Rgb{7, 8, 9}));
}

TEST(player_colour_channels_use_the_player_defaults) {
	ColorTable t;
	t.load({{"kS38", "1_9_2_9_3_9_4_1_6_20|1_9_2_9_3_9_4_2_6_21|1_9_2_9_3_9_4_-1_6_22"}});
	CHECK(t.resolve(20) == (Rgb{125, 255, 0}));
	CHECK(t.resolve(21) == (Rgb{0, 255, 255}));
	CHECK(t.resolve(22) == (Rgb{9, 9, 9}));
}

TEST(malformed_colour_entries_are_skipped_and_values_are_clamped) {
	ColorTable t;
	t.load({{"kS38", "garbage|1_2_3|1_300_2_-5_3_x_6_10||6_11|1_5_2_5_3_5_6_5000|1_5_2_5_3_5_6_-4"}});
	CHECK(t.resolve(10) == (Rgb{255, 0, 255}));    // red clamped, green clamped, blue unreadable: the default stays
	CHECK(t.resolve(11) == (Rgb{255, 255, 255}));  // no colour at all
	CHECK(t.resolve(1000) == (Rgb{40, 125, 255}));
	CHECK(t.resolve(5000) == (Rgb{255, 255, 255}));
	ColorTable u;
	u.load({{"kS38", ""}, {"kS29", "|||"}});
	CHECK_EQ(u.fingerprint(), ColorTable().fingerprint());
}

TEST(the_special_channel_strings_are_read_and_ks38_wins_over_them) {
	ColorTable t;
	t.load({{"kS29", "1_1_2_2_3_3_6_1000"}, {"kS30", "1_4_2_5_3_6_6_1001"}, {"kS37", "1_7_2_8_3_9_6_1009"}});
	CHECK(t.background() == (Rgb{1, 2, 3}));
	CHECK(t.resolve(1001) == (Rgb{4, 5, 6}));
	CHECK(t.resolve(1009) == (Rgb{7, 8, 9}));
	t.load({{"kS29", "1_1_2_2_3_3_6_1000"}, {"kS38", "1_9_2_9_3_9_6_1000"}});
	CHECK(t.background() == (Rgb{9, 9, 9}));
}

TEST(the_light_background_follows_the_background_unless_the_level_sets_it) {
	ColorTable t;
	t.load({{"kS38", "1_0_2_0_3_0_6_1000"}});
	CHECK(t.resolve(1007) == (Rgb{125, 255, 0}));  // on a black background the game shows player 1's colour
	t.load({{"kS38", "1_0_2_0_3_0_6_1000|1_1_2_2_3_3_6_1007"}});
	CHECK(t.resolve(1007) == (Rgb{1, 2, 3}));
}

TEST(the_fingerprint_changes_exactly_when_a_colour_does) {
	ColorTable a, b, c;
	a.load({{"kS38", "1_1_2_2_3_3_6_5"}});
	b.load({{"kS38", "6_5_1_1_2_2_3_3"}});  // the same colour, written in another order
	c.load({{"kS38", "1_1_2_2_3_4_6_5"}});
	CHECK_EQ(a.fingerprint(), b.fingerprint());
	CHECK(a.fingerprint() != c.fingerprint());
	CHECK(a.fingerprint() != ColorTable().fingerprint());
}

// ---- the frame budget ----

TEST(a_budget_allows_exactly_the_minimum_when_its_time_is_already_up) {
	double t = 0.0;
	FrameBudget b([&] { return t; });
	b.begin(0.0, 5, 4);
	t = 100.0;
	int allowed = 0;
	for (int i = 0; i < 100; ++i)
		if (b.allow()) ++allowed;
	CHECK_EQ(allowed, 5);
	CHECK(b.exhausted());
	CHECK_EQ(b.ops(), 5u);
}

TEST(a_budget_runs_over_by_less_than_one_stride) {
	double t = 0.0;
	FrameBudget b([&] { return t; });
	b.begin(10.0, 0, 4);  // 1 ms per operation: the clock is read at ops 0, 4, 8, 12 ...
	int allowed = 0;
	while (allowed < 1000 && b.allow()) {  // bounded, so a budget that never says no fails instead of hanging
		t += 1.0;
		++allowed;
	}
	CHECK_EQ(allowed, 12);  // the limit passed at op 10; it was noticed at op 12
	CHECK(b.spentMs() >= 10.0 && b.spentMs() < 10.0 + 4.0);
}

TEST(an_exhausted_budget_stays_exhausted_until_the_next_frame) {
	double t = 0.0;
	FrameBudget b([&] { return t; });
	b.begin(1.0, 0, 1);
	t = 5.0;
	CHECK(!b.allow());
	t = 0.0;  // even a clock that goes back does not undo it
	CHECK(!b.allow());
	b.begin(1.0, 0, 1);
	CHECK(b.allow());
}

TEST(a_budget_without_a_clock_never_stops) {
	FrameBudget b;
	b.begin(0.0, 0, 1);
	int allowed = 0;
	for (int i = 0; i < 1000; ++i)
		if (b.allow()) ++allowed;
	CHECK_EQ(allowed, 1000);
	CHECK_EQ(b.spentMs(), 0.0);
}

TEST(the_budget_reads_the_clock_only_every_stride_operations) {
	int reads = 0;
	FrameBudget b([&] {
		++reads;
		return 0.0;
	});
	b.begin(1000.0, 0, 8);
	reads = 0;
	for (int i = 0; i < 80; ++i) b.allow();
	CHECK_EQ(reads, 10);  // at ops 0, 8, ..., 72
}

// ---- level of detail ----

TEST(the_level_of_detail_follows_the_size_of_an_object_on_screen) {
	const double box = 7.0, cell = 2.5, h = 0.15;
	CHECK(chooseLod(Lod::Full, 30.0, box, cell, h) == Lod::Full);
	CHECK(chooseLod(Lod::Full, 6.9, box, cell, h) == Lod::Box);
	CHECK(chooseLod(Lod::Full, 2.4, box, cell, h) == Lod::Cell);  // two steps down at once
	CHECK(chooseLod(Lod::Box, 2.4, box, cell, h) == Lod::Cell);
	CHECK(chooseLod(Lod::Cell, 8.2, box, cell, h) == Lod::Full);  // two steps up at once
	CHECK(chooseLod(Lod::Cell, 3.0, box, cell, h) == Lod::Box);
}

TEST(a_level_of_detail_is_left_only_when_the_size_is_past_the_threshold_by_the_hysteresis) {
	const double box = 7.0, cell = 2.5, h = 0.15;
	CHECK(chooseLod(Lod::Box, 8.0, box, cell, h) == Lod::Box);   // 7 * 1.15 = 8.05
	CHECK(chooseLod(Lod::Box, 8.1, box, cell, h) == Lod::Full);
	CHECK(chooseLod(Lod::Cell, 2.8, box, cell, h) == Lod::Cell);  // 2.5 * 1.15 = 2.875
	CHECK(chooseLod(Lod::Cell, 2.9, box, cell, h) == Lod::Box);
	CHECK(chooseLod(Lod::Full, 7.0, box, cell, h) == Lod::Full);  // going down needs to be below the threshold itself
	CHECK(chooseLod(Lod::Box, 2.5, box, cell, h) == Lod::Box);
}

TEST(the_level_of_detail_does_not_flap_when_the_zoom_wobbles_around_a_threshold) {
	const double box = 7.0, cell = 2.5, h = 0.15;
	Lod lod = Lod::Full;
	int changes = 0;
	for (int i = 0; i < 200; ++i) {
		const double px = (i % 2 == 0) ? 6.5 : 7.9;  // across the Box threshold, inside the hysteresis band
		const Lod next = chooseLod(lod, px, box, cell, h);
		if (next != lod) ++changes;
		lod = next;
	}
	CHECK_EQ(changes, 1);
	CHECK(lod == Lod::Box);
	lod = Lod::Box;
	changes = 0;
	for (int i = 0; i < 200; ++i) {
		const double px = (i % 2 == 0) ? 2.2 : 2.7;
		const Lod next = chooseLod(lod, px, box, cell, h);
		if (next != lod) ++changes;
		lod = next;
	}
	CHECK_EQ(changes, 1);
	CHECK(lod == Lod::Cell);
}

TEST(sweeping_the_zoom_moves_the_level_of_detail_in_one_direction) {
	const double box = 7.0, cell = 2.5, h = 0.15;
	Lod lod = Lod::Cell;
	int prev = 0;
	for (double px = 0.1; px < 100.0; px *= 1.01) {  // zooming in
		lod = chooseLod(lod, px, box, cell, h);
		CHECK(static_cast<int>(lod) >= prev);
		prev = static_cast<int>(lod);
	}
	CHECK(lod == Lod::Full);
	for (double px = 100.0; px > 0.1; px /= 1.01) {  // zooming out
		lod = chooseLod(lod, px, box, cell, h);
		CHECK(static_cast<int>(lod) <= prev);
		prev = static_cast<int>(lod);
	}
	CHECK(lod == Lod::Cell);
}
