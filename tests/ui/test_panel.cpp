// Phase 6 tests: where the panel is (PanelModel), what its chrome looks like (computeLayout) and what is under a point (hitTest).
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>
#include "core/ui/layout.hpp"
#include "core/ui/panel.hpp"
#include "harness.hpp"
#include "rng.hpp"

using namespace ltl;
using namespace ltl::ui;

namespace {

constexpr double kEps = 1e-9;

bool inside(const Rect& r, const Rect& frame) {
	return r.x0 >= frame.x0 - kEps && r.y0 >= frame.y0 - kEps && r.x1 <= frame.x1 + kEps && r.y1 <= frame.y1 + kEps;
}

bool onScreen(const PanelModel& p) {
	const Rect f = p.frame();
	const Size s = p.screen();
	return !f.isEmpty() && f.x0 >= -kEps && f.y0 >= -kEps && f.x1 <= s.w + kEps && f.y1 <= s.h + kEps;
}

bool disjoint(const Rect& a, const Rect& b) { return a.x1 <= b.x0 + kEps || b.x1 <= a.x0 + kEps || a.y1 <= b.y0 + kEps || b.y1 <= a.y0 + kEps; }

const Widget kButtons[] = {Widget::Close, Widget::Window, Widget::Fullscreen, Widget::Collapse, Widget::Rec, Widget::Play, Widget::Slower,
	Widget::Speed, Widget::Faster, Widget::Fit, Widget::Camera, Widget::Bookmark, Widget::Reload};

// most important first: a narrow panel drops from the back
const Widget kImportance[] = {Widget::Speed, Widget::Bookmark, Widget::Slower, Widget::Faster, Widget::Camera, Widget::Fit, Widget::Reload};

// a recording that is being written has the LIVE button where fit and reload were
const Widget kLiveButtons[] = {Widget::Close, Widget::Window, Widget::Fullscreen, Widget::Collapse, Widget::Rec, Widget::Play, Widget::Slower,
	Widget::Speed, Widget::Faster, Widget::Live, Widget::Camera, Widget::Bookmark};
const Widget kLiveImportance[] = {Widget::Live, Widget::Speed, Widget::Bookmark, Widget::Slower, Widget::Faster, Widget::Camera};

// every button there can be, live or not
const Widget kEveryButton[] = {Widget::Close, Widget::Window, Widget::Fullscreen, Widget::Collapse, Widget::Rec, Widget::Play, Widget::Slower,
	Widget::Speed, Widget::Faster, Widget::Fit, Widget::Live, Widget::Camera, Widget::Bookmark, Widget::Reload};

} // namespace

// ---- the panel model ----

TEST(a_new_panel_sits_at_the_top_right_with_its_default_size) {
	PanelModel p;
	CHECK(p.mode() == Mode::Pip);
	CHECK(!p.collapsed());
	const Rect r = p.pipRect();
	CHECK_EQ(r.width(), p.config().defaultSize.w);
	CHECK_EQ(r.height(), p.config().defaultSize.h);
	CHECK_EQ(p.screen().w - r.x1, p.config().margin);
	CHECK_EQ(p.screen().h - r.y1, p.config().margin);
	CHECK(p.frame() == r);
	CHECK(onScreen(p));
}

TEST(hidden_has_no_frame_and_fullscreen_and_window_are_the_whole_screen) {
	PanelModel p;
	p.setScreen(Size{800, 450});
	p.setMode(Mode::Hidden);
	CHECK(!p.visible());
	CHECK(p.frame().isEmpty());
	p.setMode(Mode::Fullscreen);
	CHECK(p.visible());
	CHECK(p.frame() == (Rect{0, 0, 800, 450}));
	p.setMode(Mode::Window);
	CHECK(p.frame() == (Rect{0, 0, 800, 450}));
	p.setScreen(Size{640, 360});  // a window that is resized
	CHECK(p.frame() == (Rect{0, 0, 640, 360}));
	// the PiP place is remembered through all of it
	p.setMode(Mode::Pip);
	CHECK(onScreen(p));
	CHECK(!p.frame().isEmpty());
}

TEST(a_screen_that_makes_no_sense_is_ignored) {
	PanelModel p;
	const Rect before = p.frame();
	const Size s = p.screen();
	const double nan = std::numeric_limits<double>::quiet_NaN();
	p.setScreen(Size{0, 100});
	p.setScreen(Size{100, 0});
	p.setScreen(Size{-5, 300});
	p.setScreen(Size{nan, 300});
	p.setScreen(Size{300, std::numeric_limits<double>::infinity()});
	CHECK(p.frame() == before);
	CHECK(p.screen() == s);
}

TEST(a_panel_at_the_right_and_top_edge_keeps_its_distance_when_the_screen_changes) {
	PanelModel p;  // default: 6 points from the right and the top
	p.setScreen(Size{1000, 600});
	CHECK_EQ(p.screen().w - p.pipRect().x1, 6.0);
	CHECK_EQ(p.screen().h - p.pipRect().y1, 6.0);
	p.setScreen(Size{400, 250});
	CHECK_EQ(p.screen().w - p.pipRect().x1, 6.0);
	CHECK_EQ(p.screen().h - p.pipRect().y1, 6.0);
	CHECK(onScreen(p));
}

TEST(a_panel_near_the_bottom_left_keeps_its_bottom_left_when_the_screen_changes) {
	PanelModel p;
	p.setScreen(Size{800, 600});
	p.setPipRect(Rect{20, 20, 244, 170});
	p.beginGesture();
	p.endGesture();  // remember where it is
	p.setScreen(Size{1200, 900});
	CHECK_EQ(p.pipRect().x0, 20.0);
	CHECK_EQ(p.pipRect().y0, 20.0);
	CHECK(onScreen(p));
}

TEST(a_panel_dragged_to_the_bottom_left_keeps_its_bottom_left_when_the_screen_changes) {
	// the anchors are taken when the drag ends, not only when the rectangle is set from outside
	PanelModel p;  // starts at the top right
	const Size s = p.screen();
	const Rect start = p.pipRect();
	p.beginGesture();
	p.moveGesture(10.0 - start.x0, 10.0 - start.y0);
	p.endGesture();
	CHECK(std::fabs(p.pipRect().x0 - 10.0) < 1e-9);
	CHECK(std::fabs(p.pipRect().y0 - 10.0) < 1e-9);
	p.setScreen(Size{s.w + 400, s.h + 300});
	CHECK(std::fabs(p.pipRect().x0 - 10.0) < 1e-9);
	CHECK(std::fabs(p.pipRect().y0 - 10.0) < 1e-9);
	// the same for the end of a resize: a panel stretched to the left edge stays at the left edge
	PanelModel q;
	const Rect r0 = q.pipRect();
	q.beginGesture();
	q.resizeGesture(Grip::W, -(r0.x0 - 5.0), 0);
	q.endGesture();
	const Rect r1 = q.pipRect();
	CHECK(r1.x0 < r0.x0);
	q.setScreen(Size{s.w + 200, s.h});
	CHECK(std::fabs(q.pipRect().width() - r1.width()) < 1e-9);
	CHECK(q.pipRect().x1 > r1.x1);   // its centre was on the right half, so it follows the right edge
}

TEST(sizes_are_limited_by_the_minimum_and_a_fraction_of_the_screen) {
	PanelModel p;
	p.setScreen(Size{1000, 600});
	CHECK_EQ(p.minSize().w, p.config().minPanel.w);
	CHECK_EQ(p.maxSize().w, 900.0);
	CHECK_EQ(p.maxSize().h, 540.0);
	p.setPipRect(Rect{0, 0, 5000, 5000});
	CHECK_EQ(p.pipRect().width(), 900.0);
	CHECK_EQ(p.pipRect().height(), 540.0);
	CHECK(onScreen(p));
	p.setPipRect(Rect{100, 100, 101, 101});
	CHECK_EQ(p.pipRect().width(), p.config().minPanel.w);
	CHECK_EQ(p.pipRect().height(), p.config().minPanel.h);
	CHECK(onScreen(p));
	// on a tiny screen the minimum is the screen
	PanelModel t;
	t.setScreen(Size{100, 80});
	CHECK(t.minSize() == (Size{100, 80}));
	CHECK(onScreen(t));
}

TEST(a_rectangle_given_back_to_front_is_the_same_rectangle) {
	PanelModel a, b;
	a.setPipRect(Rect{40, 30, 240, 170});
	b.setPipRect(Rect{240, 170, 40, 30});   // both corners the other way round
	CHECK(a.pipRect() == b.pipRect());
	PanelModel c;
	c.setPipRect(Rect{240, 30, 40, 170});   // only x reversed
	CHECK(a.pipRect() == c.pipRect());
	PanelModel d;
	d.setPipRect(Rect{40, 170, 240, 30});   // only y reversed
	CHECK(a.pipRect() == d.pipRect());
}

TEST(a_rectangle_that_is_not_finite_is_refused) {
	PanelModel p;
	const Rect before = p.pipRect();
	const double nan = std::numeric_limits<double>::quiet_NaN();
	p.setPipRect(Rect{nan, 0, 10, 10});
	p.setPipRect(Rect{0, 0, std::numeric_limits<double>::infinity(), 10});
	CHECK(p.pipRect() == before);
}

TEST(collapsing_leaves_the_title_bar_hanging_from_the_same_top_edge) {
	PanelModel p;
	const Rect full = p.pipRect();
	p.setCollapsed(true);
	CHECK(p.collapsed());
	const Rect f = p.frame();
	CHECK_EQ(f.y1, full.y1);
	CHECK_EQ(f.x0, full.x0);
	CHECK_EQ(f.x1, full.x1);
	CHECK_EQ(f.height(), p.config().titleH);
	CHECK(p.pipRect() == full);  // the expanded place is not forgotten
	p.setCollapsed(false);
	CHECK(p.frame() == full);
	// toggling twice is the identity
	p.toggleCollapsed();
	p.toggleCollapsed();
	CHECK(p.frame() == full);
	// collapsed only means something in PiP
	p.setCollapsed(true);
	p.setMode(Mode::Fullscreen);
	CHECK(!p.collapsed());
	p.setMode(Mode::Pip);
	CHECK(p.collapsed());
}

TEST(a_collapsed_bar_can_sit_at_the_bottom_and_expanding_there_moves_the_panel_up) {
	PanelModel p;
	p.setScreen(Size{800, 600});
	p.setCollapsed(true);
	p.beginGesture();
	p.moveGesture(-300, -2000);  // far below the screen: the bar stops at the bottom edge
	p.endGesture();
	CHECK(onScreen(p));
	CHECK_EQ(p.frame().y0, 0.0);
	p.setCollapsed(false);  // there is no room below the bar: the whole panel moves up
	CHECK(onScreen(p));
	CHECK_EQ(p.frame().y0, 0.0);
	CHECK_EQ(p.frame().height(), p.pipRect().height());
}

TEST(moving_stops_at_the_screen_edges_and_the_pointer_can_come_back_to_where_it_was) {
	PanelModel p;
	p.setScreen(Size{800, 600});
	p.setPipRect(Rect{300, 200, 524, 350});
	const Rect start = p.pipRect();
	p.beginGesture();
	p.moveGesture(50, -30);
	CHECK_EQ(p.pipRect().x0, 350.0);
	CHECK_EQ(p.pipRect().y0, 170.0);
	p.moveGesture(10000, 10000);  // far beyond the top right
	CHECK_EQ(p.pipRect().x1, 800.0);
	CHECK_EQ(p.pipRect().y1, 600.0);
	CHECK(onScreen(p));
	p.moveGesture(-10000, -10000);
	CHECK_EQ(p.pipRect().x0, 0.0);
	CHECK_EQ(p.pipRect().y0, 0.0);
	// every call is relative to the start of the gesture: back to zero is back to the start
	p.moveGesture(0, 0);
	CHECK(p.pipRect() == start);
	p.moveGesture(std::numeric_limits<double>::quiet_NaN(), 5);  // ignored
	CHECK(p.pipRect() == start);
	p.endGesture();
}

TEST(resizing_from_each_grip_moves_only_its_own_edges) {
	struct Case { Grip g; bool x0, y0, x1, y1; };
	const Case cases[] = {
		{Grip::E, false, false, true, false}, {Grip::W, true, false, false, false}, {Grip::N, false, false, false, true},
		{Grip::S, false, true, false, false}, {Grip::NE, false, false, true, true}, {Grip::NW, true, false, false, true},
		{Grip::SE, false, true, true, false}, {Grip::SW, true, true, false, false},
	};
	for (const Case& c : cases) {
		PanelModel p;
		p.setScreen(Size{1000, 700});
		p.setPipRect(Rect{300, 200, 600, 400});
		const Rect s = p.pipRect();
		p.beginGesture();
		p.resizeGesture(c.g, c.x1 ? 20 : -20, c.y1 ? 15 : -15);
		const Rect r = p.pipRect();
		// edges the grip does not own did not move
		if (!c.x0) CHECK_EQ(r.x0, s.x0);
		if (!c.x1) CHECK_EQ(r.x1, s.x1);
		if (!c.y0) CHECK_EQ(r.y0, s.y0);
		if (!c.y1) CHECK_EQ(r.y1, s.y1);
		// the ones it owns moved the way the pointer did
		if (c.x1) CHECK_EQ(r.x1, s.x1 + 20);
		if (c.x0) CHECK_EQ(r.x0, s.x0 - 20);
		if (c.y1) CHECK_EQ(r.y1, s.y1 + 15);
		if (c.y0) CHECK_EQ(r.y0, s.y0 - 15);
		p.endGesture();
	}
}

TEST(resizing_stops_at_the_smallest_size_the_largest_size_and_the_screen) {
	PanelModel p;
	p.setScreen(Size{1000, 700});
	p.setPipRect(Rect{300, 200, 600, 400});
	p.beginGesture();
	p.resizeGesture(Grip::SE, -5000, 5000);  // far inside, from the bottom right corner
	CHECK_EQ(p.pipRect().width(), p.config().minPanel.w);
	CHECK_EQ(p.pipRect().height(), p.config().minPanel.h);
	CHECK_EQ(p.pipRect().x0, 300.0);  // the opposite corner stays
	CHECK_EQ(p.pipRect().y1, 400.0);
	p.resizeGesture(Grip::SE, 5000, -5000);  // far out
	CHECK(onScreen(p));
	CHECK(p.pipRect().width() <= p.maxSize().w + kEps);
	CHECK(p.pipRect().height() <= p.maxSize().h + kEps);
	p.resizeGesture(Grip::SE, 0, 0);  // back where it started
	CHECK(p.pipRect() == (Rect{300, 200, 600, 400}));
	p.endGesture();
	// a collapsed panel has nothing to resize
	p.setCollapsed(true);
	const Rect before = p.pipRect();
	p.beginGesture();
	p.resizeGesture(Grip::E, 50, 0);
	CHECK(p.pipRect() == before);
	p.endGesture();
}

TEST(gestures_do_nothing_outside_pip_mode_and_a_screen_change_in_the_middle_does_not_break_them) {
	PanelModel p;
	const Rect before = p.pipRect();
	for (const Mode m : {Mode::Fullscreen, Mode::Window, Mode::Hidden}) {
		p.setMode(m);
		p.beginGesture();
		p.moveGesture(-30, -20);
		p.resizeGesture(Grip::SW, 15, 15);
		p.endGesture();
		CHECK(p.pipRect() == before);   // the place of the PiP panel is not touched by a drag that cannot be one
	}
	p.setMode(Mode::Pip);
	CHECK(onScreen(p));

	// the window is resized while a move is in progress
	p.setScreen(Size{1000, 700});
	p.beginGesture();
	p.moveGesture(-100, -100);
	p.setScreen(Size{500, 300});
	CHECK(onScreen(p));
	p.moveGesture(-120, -120);
	CHECK(onScreen(p));
	p.endGesture();
	CHECK(onScreen(p));
}

TEST(the_place_can_be_saved_and_restored) {
	PanelModel a;
	a.setScreen(Size{1280, 720});
	a.setPipRect(Rect{100.4, 50.6, 400.4, 280.6});
	a.setCollapsed(true);
	const std::string text = a.serialize();
	PanelModel b;
	b.setScreen(Size{1280, 720});
	CHECK(b.restore(text));
	CHECK(b.collapsed());
	CHECK(std::fabs(b.pipRect().x0 - a.pipRect().x0) < 0.06);
	CHECK(std::fabs(b.pipRect().y1 - a.pipRect().y1) < 0.06);
	CHECK(std::fabs(b.pipRect().width() - a.pipRect().width()) < 0.12);
	// restoring onto a smaller screen puts it on that screen
	PanelModel c;
	c.setScreen(Size{300, 200});
	CHECK(c.restore(text));
	CHECK(onScreen(c));
}

TEST(a_place_that_does_not_parse_changes_nothing) {
	const char* bad[] = {
		"", "pip=1,2,3", "pip=0,0,100,100", "pip=0,0,100,100;c=2", "pip=0,0,100,100;c=-1", "pip=nan,0,100,100;c=0",
		"pip=0,0,inf,100;c=0", "pip=0,0,100,100;c=0x", "pip=0,0,100,100;c=0 trailing", "pip=100,100,50,50;c=0", "pip=0,0,1e9,100;c=0",
		"pip=0,0,100,100;c=", "pip 0,0,100,100;c=0", "c=0;pip=0,0,100,100", "pip=0,0,100,100;c=0;", "garbage", "pip=;c=0",
	};
	for (const char* t : bad) {
		PanelModel p;
		p.setScreen(Size{1000, 700});
		p.setPipRect(Rect{50, 60, 300, 260});
		p.setCollapsed(true);
		const Rect before = p.pipRect();
		const bool collapsed = p.collapsed();
		CHECK(!p.restore(t));
		CHECK(p.pipRect() == before);
		CHECK_EQ(p.collapsed(), collapsed);
	}
	PanelModel p;
	CHECK(!p.restore(std::string(500, '1')));
	// a text of the right shape that is absurdly long (padding the number parser would skip) is refused, the same text short is fine
	CHECK(!p.restore("pip=" + std::string(300, ' ') + "10,10,200,150;c=0"));
	CHECK(p.restore("pip=10,10,200,150;c=0"));
}

TEST(random_gestures_and_screens_keep_the_panel_on_the_screen_and_big_enough) {
	for (std::uint64_t seed = 1; seed <= 300; ++seed) {
		Rng rng(seed);
		PanelModel p;
		p.setScreen(Size{static_cast<double>(rng.range(1, 2000)), static_cast<double>(rng.range(1, 1200))});
		for (int step = 0; step < 60; ++step) {
			switch (rng.range(0, 6)) {
				case 0: p.setScreen(Size{static_cast<double>(rng.range(1, 2500)), static_cast<double>(rng.range(1, 1500))}); break;
				case 1: p.setCollapsed(rng.chance(0.5)); break;
				case 2: p.setMode(static_cast<Mode>(rng.range(0, 3))); break;
				case 3: {
					p.beginGesture();
					const int n = rng.range(1, 6);
					for (int i = 0; i < n; ++i) {
						p.moveGesture(rng.range(-3000, 3000), rng.range(-3000, 3000));
						if (rng.chance(0.2)) p.setScreen(Size{static_cast<double>(rng.range(1, 2500)), static_cast<double>(rng.range(1, 1500))});
					}
					p.endGesture();
					break;
				}
				case 4: {
					p.beginGesture();
					const int n = rng.range(1, 6);
					for (int i = 0; i < n; ++i) {
						p.resizeGesture(static_cast<Grip>(rng.range(1, 8)), rng.range(-3000, 3000), rng.range(-3000, 3000));
						if (rng.chance(0.2)) p.setScreen(Size{static_cast<double>(rng.range(1, 2500)), static_cast<double>(rng.range(1, 1500))});
					}
					p.endGesture();
					break;
				}
				case 5: p.setPipRect(Rect{static_cast<double>(rng.range(-500, 2500)), static_cast<double>(rng.range(-500, 1500)),
					static_cast<double>(rng.range(-500, 2500)), static_cast<double>(rng.range(-500, 1500))}); break;
				case 6: p.placeDefault(); break;
			}
			if (p.visible()) {
				if (!onScreen(p)) {
					const Rect f = p.frame();
					th::report(__FILE__, __LINE__, "off screen, seed " + std::to_string(seed) + " step " + std::to_string(step) + " mode " + std::to_string(static_cast<int>(p.mode())) +
						" collapsed " + std::to_string(p.collapsed()) + " screen " + std::to_string(p.screen().w) + "x" + std::to_string(p.screen().h) + " frame " + std::to_string(f.x0) + "," +
						std::to_string(f.y0) + "," + std::to_string(f.x1) + "," + std::to_string(f.y1));
					return;
				}
				if (p.mode() == Mode::Pip && !p.collapsed()) {
					const Size mn = p.minSize(), mx = p.maxSize();
					if (p.pipRect().width() < mn.w - kEps || p.pipRect().height() < mn.h - kEps || p.pipRect().width() > mx.w + kEps || p.pipRect().height() > mx.h + kEps) {
						th::report(__FILE__, __LINE__, "size out of range, seed " + std::to_string(seed) + " step " + std::to_string(step));
						return;
					}
				}
			}
		}
	}
	++th::checks();
}

// ---- the layout ----

TEST(everything_fits_in_the_smallest_panel) {
	PanelModel p;
	p.setScreen(Size{1000, 700});
	p.setPipRect(Rect{100, 100, 101, 101});  // the smallest the panel can be
	const PanelConfig& cfg = p.config();
	const Layout L = computeLayout(p.frame(), cfg, LayoutOptions{Mode::Pip, false, true});
	for (const Widget w : kButtons) CHECK(L.visible(w));
	CHECK(L.visible(Widget::Title));
	CHECK(L.visible(Widget::Scrubber));
	CHECK(L.visible(Widget::Content));
	CHECK(!L.track.isEmpty());
}

TEST(the_collapsed_panel_is_only_the_title_bar) {
	PanelModel p;
	p.setCollapsed(true);
	const Layout L = computeLayout(p.frame(), p.config(), LayoutOptions{Mode::Pip, true, true});
	CHECK(L.collapsed);
	CHECK(!L.resizable);
	CHECK(L.visible(Widget::Title));
	for (const Widget w : {Widget::Close, Widget::Window, Widget::Fullscreen, Widget::Collapse, Widget::Rec}) CHECK(L.visible(w));
	for (const Widget w : {Widget::Scrubber, Widget::Content, Widget::Play, Widget::Slower, Widget::Speed, Widget::Faster, Widget::Fit, Widget::Camera,
		Widget::Bookmark, Widget::Reload})
		CHECK(!L.visible(w));
	CHECK(L.track.isEmpty());
	CHECK(L.rect(Widget::Title) == L.frame);
}

TEST(fullscreen_and_window_have_no_collapse_button_and_no_grips) {
	const Rect screen{0, 0, 800, 450};
	const PanelConfig cfg;
	const Layout F = computeLayout(screen, cfg, LayoutOptions{Mode::Fullscreen, true, true});  // "collapsed" means nothing here
	CHECK(!F.collapsed);
	CHECK(!F.resizable);
	CHECK(F.visible(Widget::Fullscreen));  // it leaves fullscreen
	CHECK(F.visible(Widget::Close));
	CHECK(!F.visible(Widget::Collapse));
	CHECK(!F.visible(Widget::Window));
	CHECK(F.visible(Widget::Content));
	const Layout W = computeLayout(screen, cfg, LayoutOptions{Mode::Window, false, true});
	CHECK(W.visible(Widget::Window));  // it puts the viewer back into the game
	CHECK(!W.visible(Widget::Fullscreen));
	CHECK(!W.visible(Widget::Collapse));
	const Layout N = computeLayout(Rect{0, 0, 300, 200}, cfg, LayoutOptions{Mode::Pip, false, false});  // no window button at all
	CHECK(!N.visible(Widget::Window));
	CHECK(N.visible(Widget::Fullscreen));
	// hidden or empty: nothing
	CHECK(computeLayout(screen, cfg, LayoutOptions{Mode::Hidden, false, true}).frame.isEmpty());
	CHECK(computeLayout(Rect::nothing(), cfg, LayoutOptions{Mode::Pip, false, true}).frame.isEmpty());
}

TEST(the_three_bands_are_stacked_title_over_picture_over_time_line_over_controls) {
	const PanelConfig cfg;
	const Rect f{10, 20, 330, 200};
	const Layout L = computeLayout(f, cfg, LayoutOptions{Mode::Pip, false, true});
	const Rect t = L.rect(Widget::Title), c = L.rect(Widget::Content), s = L.rect(Widget::Scrubber);
	CHECK_EQ(t.y1, f.y1);
	CHECK_EQ(t.height(), cfg.titleH);
	CHECK_EQ(c.y1, t.y0);       // the picture starts under the title bar ...
	CHECK_EQ(c.y0, s.y1);       // ... and ends over the time line
	CHECK_EQ(s.height(), cfg.scrubberH);
	CHECK_EQ(s.y0, f.y0 + cfg.controlsH);  // the controls are under it
	for (const Rect& r : {t, c, s}) {
		CHECK_EQ(r.x0, f.x0);
		CHECK_EQ(r.x1, f.x1);
	}
	CHECK(inside(L.track, s));
	CHECK(!L.track.isEmpty());
}

TEST(the_window_button_exists_only_where_the_window_feature_is_on_and_makes_sense) {
	const PanelConfig cfg;
	const Rect f{0, 0, 300, 200};
	for (const Mode m : {Mode::Pip, Mode::Window}) {
		CHECK(computeLayout(f, cfg, LayoutOptions{m, false, true}).visible(Widget::Window));
		CHECK(!computeLayout(f, cfg, LayoutOptions{m, false, false}).visible(Widget::Window));
	}
	// fullscreen has one button for leaving it, and nothing about another window
	for (const bool win : {false, true}) CHECK(!computeLayout(f, cfg, LayoutOptions{Mode::Fullscreen, false, win}).visible(Widget::Window));
}

TEST(no_two_widgets_overlap_and_every_one_is_inside_the_frame_at_any_size) {
	const PanelConfig cfg;
	for (const Mode m : {Mode::Pip, Mode::Fullscreen, Mode::Window}) {
		for (const bool collapsed : {false, true}) {
			for (const int variant : {0, 1, 2, 3}) {   // with and without the window button, with and without the LIVE button
				const bool win = (variant & 1) != 0, live = (variant & 2) != 0;
				for (double w = 10; w <= 420; w += 7) {
					for (const double h : {10.0, 20.0, 33.0, 60.0, 112.0, 150.0, 300.0}) {
						const Rect f{5, 7, 5 + w, 7 + h};
						const Layout L = computeLayout(f, cfg, LayoutOptions{m, collapsed, win, live});
						if (live ? (L.visible(Widget::Fit) || L.visible(Widget::Reload)) : L.visible(Widget::Live)) {
							th::report(__FILE__, __LINE__, "the LIVE button and fit/reload are not exchanged for each other, live=" + std::to_string(live) + " w=" + std::to_string(w));
							return;
						}
						for (const Widget a : kEveryButton) {
							if (!L.visible(a)) continue;
							if (!inside(L.rect(a), f) || L.rect(a).width() <= 0 || L.rect(a).height() <= 0) {
								th::report(__FILE__, __LINE__, "widget outside the frame or empty, w=" + std::to_string(w) + " h=" + std::to_string(h));
								return;
							}
							for (const Widget b : kEveryButton) {
								if (a >= b || !L.visible(b)) continue;
								if (!disjoint(L.rect(a), L.rect(b))) {
									th::report(__FILE__, __LINE__, "two widgets overlap (" + std::to_string(static_cast<int>(a)) + " and " + std::to_string(static_cast<int>(b)) +
										"), mode " + std::to_string(static_cast<int>(m)) + " collapsed " + std::to_string(collapsed) + " w=" + std::to_string(w) + " h=" + std::to_string(h));
									return;
								}
							}
						}
						for (const Widget a : {Widget::Title, Widget::Scrubber, Widget::Content}) {
							if (L.visible(a) && !inside(L.rect(a), f)) {
								th::report(__FILE__, __LINE__, "a band is outside the frame");
								return;
							}
						}
						// the bands are stacked, never on top of each other, and the row of controls keeps out of the time line and the picture
						const Widget bands[] = {Widget::Title, Widget::Scrubber, Widget::Content};
						for (const Widget a : bands) {
							for (const Widget b : bands) {
								if (a >= b || !L.visible(a) || !L.visible(b)) continue;
								if (!disjoint(L.rect(a), L.rect(b))) {
									th::report(__FILE__, __LINE__, "two bands overlap (" + std::to_string(static_cast<int>(a)) + " and " + std::to_string(static_cast<int>(b)) +
										"), mode " + std::to_string(static_cast<int>(m)) + " w=" + std::to_string(w) + " h=" + std::to_string(h));
									return;
								}
							}
						}
						for (const Widget c : {Widget::Play, Widget::Slower, Widget::Speed, Widget::Faster, Widget::Fit, Widget::Live, Widget::Camera, Widget::Bookmark, Widget::Reload}) {
							for (const Widget b : bands) {
								if (L.visible(c) && L.visible(b) && !disjoint(L.rect(c), L.rect(b))) {
									th::report(__FILE__, __LINE__, "a control overlaps a band, h=" + std::to_string(h));
									return;
								}
							}
						}
						if (!L.titleText.isEmpty() && !inside(L.titleText, f)) {
							th::report(__FILE__, __LINE__, "the title text box is outside the frame");
							return;
						}
						// the title's text never runs under a button
						if (!L.titleText.isEmpty()) {
							for (const Widget b : kEveryButton) {
								if (L.visible(b) && !disjoint(L.titleText, L.rect(b))) {
									th::report(__FILE__, __LINE__, "the title text box overlaps a button");
									return;
								}
							}
						}
					}
				}
			}
		}
	}
	++th::checks();
}

TEST(a_narrow_panel_drops_the_least_important_buttons_first) {
	const PanelConfig cfg;
	for (double w = 20; w <= 300; w += 1) {
		const Layout L = computeLayout(Rect{0, 0, w, 150}, cfg, LayoutOptions{Mode::Pip, false, true});
		// if a widget is gone, everything less important than it is gone too
		bool gone = false;
		for (const Widget x : kImportance) {
			if (!L.visible(x)) gone = true;
			else if (gone) {
				th::report(__FILE__, __LINE__, "a less important button survived a more important one, width " + std::to_string(w));
				return;
			}
		}
	}
	// at the smallest width nothing is dropped, and it takes real narrowness to lose the first one
	CHECK(computeLayout(Rect{0, 0, cfg.minPanel.w, cfg.minPanel.h}, cfg, LayoutOptions{Mode::Pip, false, true}).visible(Widget::Reload));
	++th::checks();
}

TEST(the_afk_and_settings_buttons_fit_the_default_panel_and_are_the_first_to_go_in_a_narrow_one) {
	const PanelConfig cfg;
	const LayoutOptions all{Mode::Pip, false, true, false, true, true, true};  // every button the viewer offers
	const Layout def = computeLayout(Rect{0, 0, cfg.defaultSize.w, cfg.defaultSize.h}, cfg, all);
	const Widget row[] = {Widget::Play, Widget::Slower, Widget::Speed, Widget::Faster, Widget::Fit, Widget::SkipAfk, Widget::Settings,
	                      Widget::Camera, Widget::Bookmark, Widget::Reload, Widget::Export};
	for (const Widget w : row) CHECK(def.visible(w));
	for (std::size_t i = 0; i < std::size(row); ++i) {
		CHECK(inside(def.rect(row[i]), def.frame));
		for (std::size_t j = i + 1; j < std::size(row); ++j) CHECK(disjoint(def.rect(row[i]), def.rect(row[j])));
	}
	// the cog is the rightmost button; "afk" follows the fit button
	CHECK(def.rect(Widget::Settings).x0 > def.rect(Widget::Camera).x0);
	CHECK(def.rect(Widget::SkipAfk).x0 > def.rect(Widget::Fit).x0);
	// the smallest panel keeps what it always kept: the new buttons are the ones that give way
	const Layout small = computeLayout(Rect{0, 0, cfg.minPanel.w, cfg.minPanel.h}, cfg, all);
	CHECK(!small.visible(Widget::SkipAfk));
	CHECK(!small.visible(Widget::Settings));
	CHECK(small.visible(Widget::Reload));
	CHECK(small.visible(Widget::Export));
	// at every width: if any older button is gone, both new ones are gone
	for (double w = 20; w <= 320; w += 1) {
		const Layout L = computeLayout(Rect{0, 0, w, 150}, cfg, all);
		for (const Widget old : {Widget::Reload, Widget::Export, Widget::Fit, Widget::Camera, Widget::Faster, Widget::Slower, Widget::Bookmark, Widget::Speed}) {
			if (!L.visible(old)) {
				CHECK(!L.visible(Widget::SkipAfk));
				CHECK(!L.visible(Widget::Settings));
			}
		}
	}
	// without the options there is no such button
	const Layout plain = computeLayout(Rect{0, 0, cfg.defaultSize.w, cfg.defaultSize.h}, cfg, LayoutOptions{Mode::Pip, false, true});
	CHECK(!plain.visible(Widget::SkipAfk));
	CHECK(!plain.visible(Widget::Settings));
}

// ---- Phase 7: the layout of a recording that is being written ----

TEST(a_live_recording_has_the_live_button_where_fit_and_reload_were) {
	const PanelConfig cfg;
	const Rect f{0, 0, 400, 200};
	const Layout N = computeLayout(f, cfg, LayoutOptions{Mode::Pip, false, true, false});
	const Layout V = computeLayout(f, cfg, LayoutOptions{Mode::Pip, false, true, true});
	CHECK(!N.visible(Widget::Live));
	CHECK(N.visible(Widget::Fit));
	CHECK(N.visible(Widget::Reload));
	REQUIRE(V.visible(Widget::Live));
	CHECK(!V.visible(Widget::Fit));
	CHECK(!V.visible(Widget::Reload));
	// it sits in the left cluster, to the right of the faster button, as high as the others and wider than a square one
	const Rect live = V.rect(Widget::Live), faster = V.rect(Widget::Faster);
	CHECK(live.x0 >= faster.x1);
	CHECK_EQ(live.y0, faster.y0);
	CHECK_EQ(live.y1, faster.y1);
	CHECK(live.width() > live.height());
	// everything else is where it was
	for (const Widget w : {Widget::Play, Widget::Slower, Widget::Speed, Widget::Faster, Widget::Camera, Widget::Bookmark, Widget::Close, Widget::Rec}) {
		CHECK(V.visible(w) == N.visible(w));
		CHECK(V.rect(w) == N.rect(w));
	}
	// the time line and the picture do not care
	CHECK(V.rect(Widget::Scrubber) == N.rect(Widget::Scrubber));
	CHECK(V.rect(Widget::Content) == N.rect(Widget::Content));
	CHECK(V.track == N.track);
}

TEST(the_collapsed_panel_has_no_live_button_either) {
	const Layout L = computeLayout(Rect{0, 0, 300, 180}, PanelConfig{}, LayoutOptions{Mode::Pip, true, true, true});
	CHECK(L.collapsed);
	CHECK(!L.visible(Widget::Live));
	CHECK(computeLayout(Rect::nothing(), PanelConfig{}, LayoutOptions{Mode::Pip, false, true, true}).frame.isEmpty());
	CHECK(!computeLayout(Rect{0, 0, 300, 180}, PanelConfig{}, LayoutOptions{Mode::Hidden, false, true, true}).visible(Widget::Live));
}

TEST(everything_fits_in_the_smallest_live_panel_too) {
	PanelModel p;
	p.setScreen(Size{1000, 700});
	p.setPipRect(Rect{100, 100, 101, 101});  // the smallest the panel can be
	const Layout L = computeLayout(p.frame(), p.config(), LayoutOptions{Mode::Pip, false, true, true});
	for (const Widget w : kLiveButtons) CHECK(L.visible(w));
	CHECK(!L.visible(Widget::Fit));
	CHECK(!L.visible(Widget::Reload));
	CHECK(L.visible(Widget::Scrubber));
	CHECK(!L.track.isEmpty());
}

TEST(a_narrow_live_panel_drops_the_least_important_buttons_first_and_keeps_live_as_long_as_the_speed) {
	const PanelConfig cfg;
	bool sawLive = false, sawNoLive = false;
	for (double w = 20; w <= 300; w += 1) {
		const Layout L = computeLayout(Rect{0, 0, w, 150}, cfg, LayoutOptions{Mode::Pip, false, true, true});
		// if a widget is gone, everything less important than it is gone too
		bool gone = false;
		for (const Widget x : kLiveImportance) {
			if (!L.visible(x)) gone = true;
			else if (gone) {
				th::report(__FILE__, __LINE__, "a less important button survived a more important one, width " + std::to_string(w));
				return;
			}
		}
		CHECK(!L.visible(Widget::Fit));
		CHECK(!L.visible(Widget::Reload));
		sawLive = sawLive || L.visible(Widget::Live);
		sawNoLive = sawNoLive || !L.visible(Widget::Live);
	}
	CHECK(sawLive);
	CHECK(sawNoLive);   // and it is only in a panel far narrower than any the model makes that even it goes
	CHECK(computeLayout(Rect{0, 0, cfg.minPanel.w, cfg.minPanel.h}, cfg, LayoutOptions{Mode::Pip, false, true, true}).visible(Widget::Live));
}

TEST(the_live_button_is_hit_at_its_centre_and_the_gap_beside_it_is_nothing) {
	const PanelConfig cfg;
	const Layout L = computeLayout(Rect{0, 0, 300, 180}, cfg, LayoutOptions{Mode::Pip, false, true, true});
	for (const Widget w : kLiveButtons) {
		REQUIRE(L.visible(w));
		const Hit h = hitTest(L, L.rect(w).center());
		CHECK(h.inside);
		CHECK(h.widget == w);
		CHECK(h.grip == Grip::None);
	}
	// between the LIVE button and the camera button there is room, and it belongs to no widget
	const Rect live = L.rect(Widget::Live), cam = L.rect(Widget::Camera);
	REQUIRE(cam.x0 - live.x1 > 10);
	const Hit gap = hitTest(L, Vec2{(live.x1 + cam.x0) * 0.5, live.center().y});
	CHECK(gap.inside);
	CHECK(gap.widget == Widget::None);
	// where fit and reload would have been
	CHECK(!L.visible(Widget::Fit));
	CHECK(!L.visible(Widget::Reload));
}

TEST(the_recording_indicator_shrinks_to_its_dot_before_the_title_is_squeezed_out) {
	const PanelConfig cfg;
	bool sawFull = false, sawCompact = false;
	for (double w = 60; w <= 400; w += 2) {
		const Layout L = computeLayout(Rect{0, 0, w, 150}, cfg, LayoutOptions{Mode::Pip, false, true});
		if (!L.visible(Widget::Rec)) continue;
		const double recW = L.rect(Widget::Rec).width();
		if (L.recCompact) {
			sawCompact = true;
			CHECK(recW < 20);
		} else {
			sawFull = true;
			CHECK(recW > 40);
		}
	}
	CHECK(sawFull);
	CHECK(sawCompact);
	// the default size has room for the full indicator and some title
	const Layout D = computeLayout(Rect{0, 0, cfg.defaultSize.w, cfg.defaultSize.h}, cfg, LayoutOptions{Mode::Pip, false, true});
	CHECK(!D.recCompact);
	CHECK(D.titleText.width() > 40);
}

// ---- what is under a point ----

TEST(the_centre_of_every_widget_hits_that_widget) {
	const PanelConfig cfg;
	const Layout L = computeLayout(Rect{0, 0, 300, 180}, cfg, LayoutOptions{Mode::Pip, false, true});
	for (const Widget w : kButtons) {
		REQUIRE(L.visible(w));
		const Hit h = hitTest(L, L.rect(w).center());
		CHECK(h.inside);
		CHECK(h.widget == w);
		CHECK(h.grip == Grip::None);
	}
	CHECK(hitTest(L, L.rect(Widget::Content).center()).widget == Widget::Content);
	CHECK(hitTest(L, L.rect(Widget::Scrubber).center()).widget == Widget::Scrubber);
	// a point on the title bar between the buttons is the title (the drag handle)
	CHECK(hitTest(L, L.titleText.center()).widget == Widget::Title);
}

TEST(outside_the_frame_is_not_the_panel_and_the_corners_and_edges_are_grips) {
	const PanelConfig cfg;
	const Rect f{100, 100, 400, 280};
	const Layout L = computeLayout(f, cfg, LayoutOptions{Mode::Pip, false, true});
	CHECK(!hitTest(L, Vec2{99.9, 150}).inside);
	CHECK(!hitTest(L, Vec2{400.1, 150}).inside);
	CHECK(!hitTest(L, Vec2{150, 280.1}).inside);
	CHECK(!hitTest(L, Vec2{150, 99.9}).inside);
	CHECK(hitTest(L, Vec2{100, 100}).inside);  // the frame's own edge belongs to it
	CHECK(hitTest(L, Vec2{100, 100}).grip == Grip::SW);
	CHECK(hitTest(L, Vec2{400, 100}).grip == Grip::SE);
	CHECK(hitTest(L, Vec2{100, 280}).grip == Grip::NW);
	CHECK(hitTest(L, Vec2{400, 280}).grip == Grip::NE);
	CHECK(hitTest(L, Vec2{250, 280}).grip == Grip::N);
	CHECK(hitTest(L, Vec2{250, 100}).grip == Grip::S);
	CHECK(hitTest(L, Vec2{100, 190}).grip == Grip::W);
	CHECK(hitTest(L, Vec2{400, 190}).grip == Grip::E);
	// a grip wins over what it overlaps (the title bar runs under the north grip)
	CHECK(hitTest(L, Vec2{250, 279}).widget == Widget::None);
	CHECK(hitTest(L, Vec2{250, 279}).grip == Grip::N);
}

TEST(grips_exist_only_when_the_panel_can_be_resized) {
	const PanelConfig cfg;
	const Rect f{0, 0, 300, 180};
	for (const Mode m : {Mode::Fullscreen, Mode::Window}) {
		const Layout L = computeLayout(f, cfg, LayoutOptions{m, false, true});
		CHECK(hitTest(L, Vec2{0, 0}).grip == Grip::None);
		CHECK(hitTest(L, Vec2{299, 179}).grip == Grip::None);
	}
	const Layout C = computeLayout(Rect{0, 150, 300, 150 + cfg.titleH}, cfg, LayoutOptions{Mode::Pip, true, true});
	CHECK(hitTest(C, Vec2{0, 150}).grip == Grip::None);
	CHECK(hitTest(C, Vec2{150, 150 + cfg.titleH / 2}).widget == Widget::Title);
	CHECK(hitTest(Layout{}, Vec2{1, 1}).inside == false);  // an empty layout (hidden) is not hit by anything
}

TEST(the_grips_never_overlap_each_other_and_stay_inside_the_frame_even_for_tiny_frames) {
	const Grip grips[] = {Grip::N, Grip::S, Grip::E, Grip::W, Grip::NE, Grip::NW, Grip::SE, Grip::SW};
	for (double w = 1.0; w <= 40.0; w += 0.5) {
		for (double h = 1.0; h <= 40.0; h += 0.5) {
			Layout L;
			L.frame = Rect{3, 4, 3 + w, 4 + h};
			for (const Grip a : grips) {
				const Rect ra = L.gripRect(a);
				if (ra.isEmpty()) continue;
				if (!inside(ra, L.frame)) {
					th::report(__FILE__, __LINE__, "a grip is outside its frame, w=" + std::to_string(w) + " h=" + std::to_string(h));
					return;
				}
				for (const Grip b : grips) {
					if (a >= b) continue;
					const Rect rb = L.gripRect(b);
					if (!rb.isEmpty() && !disjoint(ra, rb)) {
						th::report(__FILE__, __LINE__, "two grips overlap, w=" + std::to_string(w) + " h=" + std::to_string(h));
						return;
					}
				}
			}
		}
	}
}

TEST(the_default_place_is_expanded_and_the_same_wherever_the_panel_was) {
	PanelModel p;
	const Rect first = p.pipRect();
	p.setPipRect(Rect{20, 20, 220, 150});
	p.setCollapsed(true);
	REQUIRE(p.collapsed());
	p.placeDefault();
	CHECK(!p.collapsed());
	CHECK(p.pipRect() == first);
	CHECK(onScreen(p));
}

TEST(the_gaps_between_the_buttons_of_the_controls_row_are_inside_the_panel_but_no_widget) {
	const PanelConfig cfg;
	const Layout L = computeLayout(Rect{0, 0, 400, 200}, cfg, LayoutOptions{Mode::Pip, false, true});
	// between the left and the right cluster of the controls row there is room
	const Rect fit = L.rect(Widget::Fit), cam = L.rect(Widget::Camera);
	REQUIRE(cam.x0 - fit.x1 > 10);
	const Hit h = hitTest(L, Vec2{(fit.x1 + cam.x0) * 0.5, fit.center().y});
	CHECK(h.inside);
	CHECK(h.widget == Widget::None);
	CHECK(h.grip == Grip::None);
}

TEST(random_points_are_always_answered_consistently) {
	const PanelConfig cfg;
	for (std::uint64_t seed = 1; seed <= 100; ++seed) {
		Rng rng(seed);
		const Rect f{static_cast<double>(rng.range(0, 200)), static_cast<double>(rng.range(0, 200)), 0, 0};
		Rect fr = f;
		fr.x1 = fr.x0 + rng.range(30, 600);
		fr.y1 = fr.y0 + rng.range(10, 400);
		const Mode m = static_cast<Mode>(rng.range(1, 3));
		const Layout L = computeLayout(fr, cfg, LayoutOptions{m, rng.chance(0.3), rng.chance(0.8), rng.chance(0.5)});
		for (int i = 0; i < 400; ++i) {
			const Vec2 p{fr.x0 - 20 + rng.range(0, static_cast<int>(fr.width()) + 40), fr.y0 - 20 + rng.range(0, static_cast<int>(fr.height()) + 40)};
			const Hit h = hitTest(L, p);
			if (h.inside != L.frame.contains(p)) {
				th::report(__FILE__, __LINE__, "inside disagrees with the frame");
				return;
			}
			if (!h.inside && (h.widget != Widget::None || h.grip != Grip::None)) {
				th::report(__FILE__, __LINE__, "a point outside hit something");
				return;
			}
			if (h.grip != Grip::None && !L.resizable) {
				th::report(__FILE__, __LINE__, "a grip without a resizable panel");
				return;
			}
			if (h.widget != Widget::None && (!L.visible(h.widget) || !L.rect(h.widget).contains(p))) {
				th::report(__FILE__, __LINE__, "the hit widget is not under the point");
				return;
			}
			if (h.grip != Grip::None && h.widget != Widget::None) {
				th::report(__FILE__, __LINE__, "both a grip and a widget");
				return;
			}
		}
	}
	++th::checks();
}
