// Phase 6c tests: the arithmetic of the separate window (src/core/ui/window_math.hpp): making the picture smaller, where it sits
// in the window, and when it is drawn again.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <vector>
#include "core/ui/window_math.hpp"
#include "harness.hpp"
#include "rng.hpp"

using namespace ltl::ui;

namespace {

std::size_t sz(int v) { return static_cast<std::size_t>(v); }

// The plain definition of the reduction: the integer average of each block, ties up.
std::vector<std::uint8_t> referenceReduce(const std::vector<std::uint8_t>& src, PixelSize size, int factor) {
	const PixelSize out = reducedSize(size, factor);
	std::vector<std::uint8_t> dst(sz(out.w) * sz(out.h) * 4, 0);
	const unsigned n = static_cast<unsigned>(factor * factor);
	for (int y = 0; y < out.h; ++y) {
		for (int x = 0; x < out.w; ++x) {
			for (int c = 0; c < 4; ++c) {
				unsigned sum = 0;
				for (int fy = 0; fy < factor; ++fy)
					for (int fx = 0; fx < factor; ++fx) sum += src[(sz(y * factor + fy) * sz(size.w) + sz(x * factor + fx)) * 4 + sz(c)];
				dst[(sz(y) * sz(out.w) + sz(x)) * 4 + sz(c)] = static_cast<std::uint8_t>((sum + n / 2) / n);
			}
		}
	}
	return dst;
}

std::vector<std::uint8_t> randomPicture(Rng& rng, PixelSize size) {
	std::vector<std::uint8_t> v(sz(size.w) * sz(size.h) * 4);
	for (auto& b : v) b = static_cast<std::uint8_t>(rng.below(256));
	return v;
}

} // namespace

// ---- making the picture smaller ----

TEST(reduce_factor_is_the_smallest_whole_number_that_makes_it_fit) {
	CHECK_EQ(reduceFactor(1000, 1600), 1);
	CHECK_EQ(reduceFactor(1600, 1600), 1);
	CHECK_EQ(reduceFactor(1601, 1600), 2);
	CHECK_EQ(reduceFactor(2277, 1600), 2);   // the game's default texture quality: a 2277 x 1280 picture is halved
	CHECK_EQ(reduceFactor(3200, 1600), 2);
	CHECK_EQ(reduceFactor(3201, 1600), 2);   // 3201 / 2 rounds down to 1600: it fits
	CHECK_EQ(reduceFactor(3202, 1600), 3);
	CHECK_EQ(reduceFactor(3840, 1600), 3);
	// not positive: nothing to reduce
	CHECK_EQ(reduceFactor(0, 1600), 1);
	CHECK_EQ(reduceFactor(-5, 1600), 1);
	CHECK_EQ(reduceFactor(2000, 0), 1);
	CHECK_EQ(reduceFactor(2000, -1), 1);
	CHECK_EQ(reduceFactor(std::numeric_limits<int>::max(), std::numeric_limits<int>::max()), 1);
	// the definition itself: it fits, and one less would not
	for (const int maxW : {1, 7, 100, 640, 1600}) {
		for (int w = 1; w <= 6000; ++w) {
			const int f = reduceFactor(w, maxW);
			REQUIRE(f >= 1);
			REQUIRE(w / f <= maxW);
			if (f > 1) REQUIRE(w / (f - 1) > maxW);
		}
	}
}

TEST(reduced_size_rounds_down_and_refuses_what_cannot_be_reduced) {
	CHECK((reducedSize({2277, 1280}, 1) == PixelSize{2277, 1280}));
	CHECK((reducedSize({2277, 1280}, 2) == PixelSize{1138, 640}));
	CHECK((reducedSize({10, 10}, 3) == PixelSize{3, 3}));
	CHECK((reducedSize({100, 100}, 16) == PixelSize{6, 6}));
	CHECK(reducedSize({100, 100}, 17).empty());  // beyond what the averaging is exact for
	CHECK(reducedSize({10, 10}, 0).empty());
	CHECK(reducedSize({10, 10}, -2).empty());
	CHECK(reducedSize({5000, 2}, 5).empty());    // lower than one block
	CHECK(reducedSize({2, 5000}, 5).empty());
	CHECK(reducedSize({0, 5}, 1).empty());
	CHECK(reducedSize({5, 0}, 1).empty());
	CHECK(reducedSize({-5, 5}, 1).empty());
}

TEST(reduce_by_one_copies) {
	Rng rng(11);
	const PixelSize size{7, 5};
	const auto src = randomPicture(rng, size);
	std::vector<std::uint8_t> dst(src.size(), 0);
	reduceBgra(src.data(), size, 1, dst.data());
	CHECK(dst == src);
}

TEST(reduce_averages_each_channel_on_its_own_and_rounds_to_the_nearest) {
	// one 2 x 2 block: pixels (B, G, R, A)
	const std::uint8_t src[16] = {0, 10, 20, 30,   100, 110, 120, 130,
	                              200, 210, 220, 230,   255, 255, 255, 255};
	std::uint8_t dst[4] = {0, 0, 0, 0};
	reduceBgra(src, {2, 2}, 2, dst);
	CHECK_EQ(int(dst[0]), 139);  // 555 / 4 = 138.75
	CHECK_EQ(int(dst[1]), 146);  // 585 / 4 = 146.25
	CHECK_EQ(int(dst[2]), 154);  // 615 / 4 = 153.75
	CHECK_EQ(int(dst[3]), 161);  // 645 / 4 = 161.25

	// ties go up, below a tie goes down: channel sums 2 (0.5), 1 (0.25), 3 (0.75), 6 (1.5)
	const std::uint8_t tie[16] = {1, 1, 1, 1,   1, 0, 1, 2,   0, 0, 1, 3,   0, 0, 0, 0};
	reduceBgra(tie, {2, 2}, 2, dst);
	CHECK_EQ(int(dst[0]), 1);
	CHECK_EQ(int(dst[1]), 0);
	CHECK_EQ(int(dst[2]), 1);
	CHECK_EQ(int(dst[3]), 2);

	// a flat picture stays flat at every factor (the extremes included)
	for (const std::uint8_t v : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{127}, std::uint8_t{254}, std::uint8_t{255}}) {
		for (int f = 2; f <= 16; ++f) {
			const PixelSize size{f * 3, f * 2};
			std::vector<std::uint8_t> flat(sz(size.w) * sz(size.h) * 4, v);
			std::vector<std::uint8_t> out(3 * 2 * 4, 0x55);
			reduceBgra(flat.data(), size, f, out.data());
			for (const std::uint8_t b : out) REQUIRE_EQ(int(b), int(v));
		}
	}
}

TEST(reduce_is_exact_for_every_possible_block_sum) {
	// every channel sum from 0 to 255 * n, four channels at once, for every factor the averaging allows
	for (int f = 2; f <= 16; ++f) {
		const int n = f * f;
		const int maxSum = 255 * n;
		for (int s = 0; s <= maxSum; ++s) {
			const int sums[4] = {s, maxSum - s, s / 2, (s * 7) % (maxSum + 1)};
			std::vector<std::uint8_t> block(sz(n) * 4);
			for (int c = 0; c < 4; ++c) {
				// spread the sum over the n pixels: each gets the quotient, the first `rest` one more
				const int base = sums[c] / n, rest = sums[c] % n;
				for (int p = 0; p < n; ++p) block[sz(p) * 4 + sz(c)] = static_cast<std::uint8_t>(base + (p < rest ? 1 : 0));
			}
			std::uint8_t out[4] = {0, 0, 0, 0};
			reduceBgra(block.data(), {f, f}, f, out);
			for (int c = 0; c < 4; ++c) {
				const int expect = (sums[c] + n / 2) / n;
				if (int(out[c]) != expect) {
					CHECK_EQ(int(out[c]), expect);  // report once, with the numbers
					return;
				}
			}
		}
	}
	CHECK(true);
}

TEST(reduce_keeps_the_order_of_rows_and_columns) {
	// 4 x 4, k = 2: row y holds 10 * y, then column x holds 10 * x
	std::vector<std::uint8_t> rows(4 * 4 * 4), cols(4 * 4 * 4);
	for (int y = 0; y < 4; ++y)
		for (int x = 0; x < 4; ++x)
			for (int c = 0; c < 4; ++c) {
				rows[(sz(y) * 4 + sz(x)) * 4 + sz(c)] = static_cast<std::uint8_t>(10 * y);
				cols[(sz(y) * 4 + sz(x)) * 4 + sz(c)] = static_cast<std::uint8_t>(10 * x);
			}
	std::uint8_t out[2 * 2 * 4];
	reduceBgra(rows.data(), {4, 4}, 2, out);
	CHECK_EQ(int(out[0]), 5);            // the first output row is rows 0 and 1 of the source
	CHECK_EQ(int(out[4]), 5);
	CHECK_EQ(int(out[2 * 4]), 25);       // the second one rows 2 and 3
	CHECK_EQ(int(out[2 * 4 + 4]), 25);
	reduceBgra(cols.data(), {4, 4}, 2, out);
	CHECK_EQ(int(out[0]), 5);            // the first output column is columns 0 and 1
	CHECK_EQ(int(out[2 * 4]), 5);
	CHECK_EQ(int(out[4]), 25);           // the second columns 2 and 3
	CHECK_EQ(int(out[2 * 4 + 4]), 25);
}

TEST(reduce_ignores_the_ragged_edge) {
	// 5 x 3 reduced by 2 gives 2 x 1: the last column and the last row are not part of any block
	const PixelSize size{5, 3};
	std::vector<std::uint8_t> src(sz(size.w) * sz(size.h) * 4, 0);
	for (int y = 0; y < size.h; ++y)
		for (int x = 0; x < size.w; ++x)
			if (x == 4 || y == 2)
				for (int c = 0; c < 4; ++c) src[(sz(y) * sz(size.w) + sz(x)) * 4 + sz(c)] = 255;
	std::uint8_t out[2 * 1 * 4];
	std::fill(std::begin(out), std::end(out), std::uint8_t{0x77});
	reduceBgra(src.data(), size, 2, out);
	for (const std::uint8_t b : out) CHECK_EQ(int(b), 0);
}

TEST(reduce_writes_nothing_outside_the_destination_and_nothing_when_there_is_nothing_to_do) {
	Rng rng(5);
	const PixelSize size{9, 7};
	const auto src = randomPicture(rng, size);
	const PixelSize out = reducedSize(size, 3);  // 3 x 2
	constexpr std::size_t guard = 32;
	std::vector<std::uint8_t> buf(guard + sz(out.w) * sz(out.h) * 4 + guard, 0xAB);
	reduceBgra(src.data(), size, 3, buf.data() + guard);
	for (std::size_t i = 0; i < guard; ++i) {
		REQUIRE_EQ(int(buf[i]), 0xAB);
		REQUIRE_EQ(int(buf[buf.size() - 1 - i]), 0xAB);
	}
	// nothing to do: the destination is not touched (and a missing buffer is not dereferenced)
	std::vector<std::uint8_t> untouched(64, 0xCD);
	reduceBgra(src.data(), {9, 1}, 3, untouched.data());   // lower than a block
	reduceBgra(src.data(), size, 0, untouched.data());
	reduceBgra(src.data(), size, 17, untouched.data());
	reduceBgra(nullptr, size, 3, untouched.data());
	reduceBgra(src.data(), size, 3, nullptr);
	for (const std::uint8_t b : untouched) REQUIRE_EQ(int(b), 0xCD);
}

TEST(reduce_matches_the_plain_definition_on_random_pictures) {
	Rng rng(2024);
	for (int round = 0; round < 400; ++round) {
		const int f = rng.range(1, 8);
		const PixelSize size{rng.range(f, 40), rng.range(f, 40)};
		const auto src = randomPicture(rng, size);
		const PixelSize out = reducedSize(size, f);
		REQUIRE(!out.empty());
		std::vector<std::uint8_t> got(sz(out.w) * sz(out.h) * 4, 0);
		reduceBgra(src.data(), size, f, got.data());
		REQUIRE(got == referenceReduce(src, size, f));
	}
}

// ---- where the picture is in the window ----

TEST(the_picture_fills_a_window_of_its_own_shape_and_is_centred_in_any_other) {
	auto r = fitInside({1138, 640}, {1138, 640});
	CHECK_EQ(r.x, 0.0);
	CHECK_EQ(r.y, 0.0);
	CHECK_EQ(r.w, 1138.0);
	CHECK_EQ(r.h, 640.0);
	r = fitInside({1138, 640}, {2276, 1280});  // twice as big
	CHECK_EQ(r.w, 2276.0);
	CHECK_EQ(r.h, 1280.0);
	CHECK_EQ(r.x, 0.0);
	r = fitInside({1600, 900}, {1920, 900});  // wider: bars left and right
	CHECK_EQ(r.x, 160.0);
	CHECK_EQ(r.y, 0.0);
	CHECK_EQ(r.w, 1600.0);
	CHECK_EQ(r.h, 900.0);
	r = fitInside({1600, 900}, {800, 900});   // narrower: bars above and below
	CHECK_EQ(r.x, 0.0);
	CHECK_EQ(r.y, 225.0);
	CHECK_EQ(r.w, 800.0);
	CHECK_EQ(r.h, 450.0);
	// a degenerate size gives nothing at all: every field zero, no stray offset and no NaN for the paint code to trip over
	const auto nothing = [](const ClientRect& q) { return q.x == 0.0 && q.y == 0.0 && q.w == 0.0 && q.h == 0.0; };
	CHECK(nothing(fitInside({0, 900}, {800, 900})));
	CHECK(nothing(fitInside({1600, 0}, {800, 900})));
	CHECK(nothing(fitInside({0, 0}, {800, 900})));
	CHECK(nothing(fitInside({-3, 900}, {800, 900})));
	CHECK(nothing(fitInside({1600, 900}, {0, 900})));
	CHECK(nothing(fitInside({1600, 900}, {800, 0})));
	CHECK(nothing(fitInside({1600, 900}, {800, -1})));
	CHECK(nothing(fitInside({1600, 900}, {0, 0})));
	CHECK(nothing(fitInside({1600, 900}, {-800, -900})));
	CHECK(fitInside({0, 900}, {800, 900}).empty());
}

TEST(the_fitted_picture_keeps_its_shape_touches_the_window_on_one_axis_and_is_centred) {
	Rng rng(77);
	for (int i = 0; i < 2000; ++i) {
		const PixelSize pic{rng.range(1, 4000), rng.range(1, 3000)};
		const PixelSize cli{rng.range(1, 4000), rng.range(1, 3000)};
		const ClientRect r = fitInside(pic, cli);
		REQUIRE(!r.empty());
		REQUIRE(std::fabs(r.w / r.h - static_cast<double>(pic.w) / pic.h) < 1e-9 * (static_cast<double>(pic.w) / pic.h));
		REQUIRE(r.x >= -1e-9 && r.y >= -1e-9);
		REQUIRE(r.x + r.w <= cli.w + 1e-6 && r.y + r.h <= cli.h + 1e-6);
		REQUIRE(std::fabs(r.w - cli.w) < 1e-6 || std::fabs(r.h - cli.h) < 1e-6);
		REQUIRE(std::fabs(r.x - (cli.w - r.w - r.x)) < 1e-6);   // as much on the left as on the right
		REQUIRE(std::fabs(r.y - (cli.h - r.h - r.y)) < 1e-6);
	}
}

TEST(window_points_map_to_picture_fractions_with_y_up) {
	auto f = clientToPicture({100, 50}, {200, 100}, 0, 0);       // the window's top left corner
	CHECK_EQ(f.x, 0.0);
	CHECK_EQ(f.y, 1.0);
	f = clientToPicture({100, 50}, {200, 100}, 200, 100);        // bottom right
	CHECK_EQ(f.x, 1.0);
	CHECK_EQ(f.y, 0.0);
	f = clientToPicture({100, 50}, {200, 100}, 100, 50);
	CHECK_EQ(f.x, 0.5);
	CHECK_EQ(f.y, 0.5);
	f = clientToPicture({100, 50}, {200, 100}, 50, 75);
	CHECK_EQ(f.x, 0.25);
	CHECK_EQ(f.y, 0.25);
	// bars: 100 x 50 in 300 x 100 is drawn 200 x 100 at x = 50
	f = clientToPicture({100, 50}, {300, 100}, 50, 0);
	CHECK_EQ(f.x, 0.0);
	CHECK_EQ(f.y, 1.0);
	f = clientToPicture({100, 50}, {300, 100}, 250, 100);
	CHECK_EQ(f.x, 1.0);
	CHECK_EQ(f.y, 0.0);
	f = clientToPicture({100, 50}, {300, 100}, 10, 50);          // in the left bar: outside the picture
	CHECK(f.x < 0.0);
	CHECK_EQ(f.y, 0.5);
	f = clientToPicture({100, 50}, {300, 100}, 290, 50);         // in the right bar
	CHECK(f.x > 1.0);
	// outside the window altogether (a drag that left it): still a fraction, further out
	f = clientToPicture({100, 50}, {200, 100}, -100, 300);
	CHECK_EQ(f.x, -0.5);
	CHECK_EQ(f.y, -2.0);
	// nothing to map to
	f = clientToPicture({0, 50}, {200, 100}, 10, 10);
	CHECK_EQ(f.x, 0.0);
	CHECK_EQ(f.y, 0.0);
	f = clientToPicture({100, 50}, {0, 0}, 10, 10);
	CHECK_EQ(f.x, 0.0);
	CHECK_EQ(f.y, 0.0);
}

TEST(a_window_point_maps_back_to_the_fraction_it_was_drawn_from) {
	Rng rng(404);
	for (int i = 0; i < 2000; ++i) {
		const PixelSize pic{rng.range(1, 3000), rng.range(1, 2000)};
		const PixelSize cli{rng.range(1, 3000), rng.range(1, 2000)};
		const ClientRect r = fitInside(pic, cli);
		const double fx = rng.range(-300, 1300) / 1000.0, fy = rng.range(-300, 1300) / 1000.0;
		const double cx = r.x + fx * r.w, cy = r.y + (1.0 - fy) * r.h;
		const Fraction f = clientToPicture(pic, cli, cx, cy);
		REQUIRE(std::fabs(f.x - fx) < 1e-9);
		REQUIRE(std::fabs(f.y - fy) < 1e-9);
	}
}

TEST(the_window_opens_at_the_pictures_size_or_bigger_in_the_same_shape) {
	CHECK((defaultClientSize({1138, 640}, 640) == PixelSize{1138, 640}));
	CHECK((defaultClientSize({640, 360}, 640) == PixelSize{640, 360}));
	CHECK((defaultClientSize({569, 320}, 640) == PixelSize{640, 360}));   // 320 * 640 / 569 = 359.9
	CHECK((defaultClientSize({600, 300}, 640) == PixelSize{640, 320}));
	CHECK((defaultClientSize({1, 1}, 640) == PixelSize{640, 640}));
	CHECK((defaultClientSize({1000, 1}, 2000) == PixelSize{2000, 2}));
	CHECK((defaultClientSize({1000, 1}, 1001) == PixelSize{1001, 1}));    // never below one row
	CHECK(defaultClientSize({0, 360}, 640).empty());
	CHECK(defaultClientSize({640, -1}, 640).empty());
}

// ---- when to draw ----

TEST(nothing_is_drawn_until_something_moves) {
	RefreshPolicy p;
	CHECK_EQ(p.intervalMs(), 33.0);   // before any draw: the lower limit
	CHECK_EQ(p.costMs(), 0.0);
	CHECK(!p.moving(0.0));
	CHECK(!p.due(0.0));
	CHECK(!p.due(1e9));
	p.activity(1000.0);
	CHECK(p.moving(1000.0));
	CHECK(p.due(1000.0));   // the very first draw does not wait
}

TEST(a_draw_waits_for_the_interval_and_the_tail_ends_after_the_settle_time) {
	RefreshPolicy p;  // 33 ms at the least, 500 ms settle
	p.activity(1000.0);
	p.drawn(1000.0, 2.0);
	CHECK_EQ(p.intervalMs(), 33.0);
	CHECK(!p.due(1010.0));
	CHECK(!p.due(1032.9));
	CHECK(p.due(1033.0));
	CHECK(p.due(1400.0));
	CHECK(p.moving(1499.9));
	CHECK(!p.moving(1500.0));   // 500 ms after the last activity
	CHECK(!p.due(1500.0));
	CHECK(!p.due(5000.0));
}

TEST(later_activity_extends_the_tail_and_an_earlier_one_never_shortens_it) {
	RefreshPolicy p;
	p.activity(1000.0);
	p.activity(1400.0);
	CHECK(p.moving(1899.0));
	CHECK(!p.moving(1900.0));
	p.activity(1200.0);          // out of order
	CHECK(p.moving(1899.0));
	CHECK(!p.moving(1900.0));
}

TEST(playing_moves_without_any_activity) {
	RefreshPolicy p;
	p.setPlaying(true);
	CHECK(p.moving(0.0));
	CHECK(p.due(0.0));
	CHECK(p.moving(1e9));
	p.setPlaying(false);
	CHECK(!p.moving(1e9));
}

TEST(a_forced_draw_happens_once) {
	RefreshPolicy p;
	p.invalidate();
	CHECK(p.moving(5.0));
	CHECK(p.due(5.0));
	p.drawn(5.0, 1.0);
	CHECK(!p.moving(6.0));
	CHECK(!p.due(1e6));
	// forced but too soon after the last draw: it waits for the interval
	p.invalidate();
	CHECK(!p.due(20.0));
	CHECK(p.due(38.0));
}

TEST(the_interval_follows_the_cost_inside_its_limits) {
	RefreshPolicy p;
	p.setPlaying(true);
	p.drawn(0.0, 20.0);                 // a draw may take a quarter of the time between draws
	CHECK_EQ(p.intervalMs(), 80.0);
	CHECK(!p.due(79.9));
	CHECK(p.due(80.0));
	RefreshPolicy slow;
	slow.drawn(0.0, 1000.0);
	CHECK_EQ(slow.intervalMs(), 250.0);  // the upper limit
	RefreshPolicy fast;
	fast.drawn(0.0, 0.0);
	CHECK_EQ(fast.intervalMs(), 33.0);   // the lower limit
	RefreshPolicy cheap;
	cheap.drawn(0.0, 5.0);               // 20 ms would do: not below the lower limit
	CHECK_EQ(cheap.intervalMs(), 33.0);
	RefreshPolicy edge;
	edge.drawn(0.0, 62.5);               // exactly 250
	CHECK_EQ(edge.intervalMs(), 250.0);
}

TEST(the_cost_is_smoothed_and_a_bad_figure_counts_as_zero) {
	RefreshPolicy p;
	p.drawn(0.0, 100.0);
	CHECK_EQ(p.costMs(), 100.0);         // the first figure is taken as it is
	p.drawn(1.0, 0.0);
	CHECK(std::fabs(p.costMs() - 80.0) < 1e-9);   // 100 + (0 - 100) * 0.2
	p.drawn(2.0, 0.0);
	CHECK(std::fabs(p.costMs() - 64.0) < 1e-9);
	CHECK(std::fabs(p.intervalMs() - 250.0) < 1e-9);   // 64 / 0.25 = 256: the upper limit
	RefreshPolicy q;
	q.drawn(0.0, -5.0);
	CHECK_EQ(q.costMs(), 0.0);
	q.drawn(1.0, std::numeric_limits<double>::quiet_NaN());
	CHECK_EQ(q.costMs(), 0.0);
	CHECK_EQ(q.intervalMs(), 33.0);
}

TEST(the_limits_and_shares_are_the_configuration) {
	RefreshPolicy::Config c;
	c.minIntervalMs = 10.0;
	c.maxIntervalMs = 100.0;
	c.costShare = 0.5;
	c.settleMs = 200.0;
	c.smoothing = 1.0;                   // the newest figure only
	RefreshPolicy p(c);
	CHECK_EQ(p.intervalMs(), 10.0);
	p.drawn(0.0, 20.0);
	CHECK_EQ(p.intervalMs(), 40.0);      // 20 / 0.5
	p.drawn(1.0, 2.0);
	CHECK_EQ(p.intervalMs(), 10.0);      // 4, raised to the lower limit
	p.drawn(2.0, 90.0);
	CHECK_EQ(p.intervalMs(), 100.0);     // 180, cut to the upper limit
	p.activity(1000.0);
	CHECK(p.moving(1199.0));
	CHECK(!p.moving(1200.0));
	RefreshPolicy::Config none = c;
	none.costShare = 0.0;                // no share given: the slowest pace
	RefreshPolicy q(none);
	q.drawn(0.0, 1.0);
	CHECK_EQ(q.intervalMs(), 100.0);
	q.drawn(1.0, 0.0);                   // a free draw with no share given: still the slowest pace, not the fastest
	CHECK_EQ(q.intervalMs(), 100.0);
}
