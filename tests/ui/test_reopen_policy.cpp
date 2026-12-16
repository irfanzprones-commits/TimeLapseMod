// Phase 7 tests: ReopenPolicy, the guard against the viewer reopening a recording that keeps going out of date.
#include "core/ui/reopen_policy.hpp"
#include "harness.hpp"

using namespace ltl::ui;

TEST(the_first_open_may_begin_at_once_and_the_next_waits_for_the_gap) {
	ReopenPolicy p;
	CHECK(p.ready(0.0));
	CHECK(p.ready(5.0));
	auto b = p.begin(1000.0, false);
	CHECK(b.live);
	CHECK(!b.justGaveUp);
	CHECK(!p.ready(1000.0));
	CHECK(!p.ready(2499.0));
	CHECK(p.ready(2500.0));  // 1500 ms after the first began
	CHECK(p.ready(9999.0));
	// the gap is counted from the one that BEGAN last
	p.begin(3000.0, false);
	CHECK(!p.ready(4499.0));
	CHECK(p.ready(4500.0));
}

TEST(a_clock_that_went_back_does_not_hold_an_open_up) {
	ReopenPolicy p;
	p.begin(10000.0, false);
	CHECK(!p.ready(10100.0));
	CHECK(p.ready(9000.0));
	CHECK(p.ready(0.0));
}

TEST(the_gap_can_be_set) {
	ReopenPolicy::Config c;
	c.minGapMs = 200.0;
	ReopenPolicy p(c);
	p.begin(0.0, false);
	CHECK(!p.ready(199.0));
	CHECK(p.ready(200.0));
}

TEST(reopenings_the_player_asked_for_never_make_the_live_view_give_up) {
	ReopenPolicy p;
	for (int i = 0; i < 40; ++i) {
		auto b = p.begin(i * 2000.0, false);
		CHECK(b.live);
		CHECK(!b.justGaveUp);
	}
	CHECK(!p.gaveUp());
}

TEST(the_viewers_own_reopenings_that_come_again_and_again_make_the_live_view_give_up) {
	ReopenPolicy p;  // 3 within 90 s
	CHECK(p.begin(0.0, true).live);
	CHECK(p.begin(5000.0, true).live);
	auto third = p.begin(10000.0, true);
	CHECK(!third.live);
	CHECK(third.justGaveUp);
	CHECK(p.gaveUp());
	// it is said once, and it stays given up whatever comes next (the player's own reload included)
	auto fourth = p.begin(20000.0, true);
	CHECK(!fourth.live);
	CHECK(!fourth.justGaveUp);
	auto manual = p.begin(400000.0, false);
	CHECK(!manual.live);
	CHECK(!manual.justGaveUp);
	CHECK(p.gaveUp());
}

TEST(own_reopenings_that_are_far_apart_do_not_add_up) {
	ReopenPolicy p;
	// one every 100 s: never more than one in 90 s
	for (int i = 0; i < 12; ++i) {
		auto b = p.begin(i * 100000.0, true);
		CHECK(b.live);
	}
	CHECK(!p.gaveUp());
	// two close together, then a long quiet stretch, then two more: the first pair has left the window
	ReopenPolicy q;
	q.begin(0.0, true);
	q.begin(10000.0, true);
	q.begin(200000.0, true);
	CHECK(q.begin(210000.0, true).live);
	CHECK(!q.gaveUp());
	CHECK(!q.begin(220000.0, true).live);  // three within 90 s of each other now
	CHECK(q.gaveUp());
}

TEST(the_count_is_over_a_window_that_ends_exactly_at_its_length) {
	ReopenPolicy::Config c;
	c.windowMs = 1000.0;
	c.maxAutomatic = 2;
	ReopenPolicy p(c);
	p.begin(0.0, true);
	CHECK(p.begin(1000.0, true).justGaveUp == true);  // 1000 ms apart is still inside a window of 1000
	ReopenPolicy q(c);
	q.begin(0.0, true);
	CHECK(q.begin(1001.0, true).live);  // 1001 ms is outside it
	CHECK(!q.gaveUp());
}

TEST(a_player_reload_between_the_viewers_own_does_not_reset_the_count) {
	ReopenPolicy p;
	p.begin(0.0, true);
	p.begin(3000.0, false);
	p.begin(6000.0, true);
	p.begin(9000.0, false);
	auto b = p.begin(12000.0, true);
	CHECK(b.justGaveUp);
	CHECK(!b.live);
}
