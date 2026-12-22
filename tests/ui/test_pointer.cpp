// Phase 6 tests: the panel's pointer handling (ViewerUi): what a press, a move, a release, the wheel and a hotkey turn into.
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>
#include "core/ui/viewer_ui.hpp"
#include "harness.hpp"
#include "rng.hpp"

using namespace ltl;
using namespace ltl::ui;

namespace {

bool near(double a, double b, double eps = 1e-9) { return std::fabs(a - b) <= eps; }

struct UiRig {
	ViewerUi ui;
	double now = 1000.0;
	explicit UiRig(Size screen = Size{800, 450}) { ui.panel().setScreen(screen); }
	Rect r(Widget w) const { return ui.layout().rect(w); }
	Vec2 c(Widget w) const { return r(w).center(); }
	Vec2 titleSpot() const { return ui.layout().titleText.center(); }
	Vec2 trackAt(double fraction) const {
		const Rect& t = ui.layout().track;
		return Vec2{t.x0 + fraction * t.width(), t.center().y};
	}
	bool down(Vec2 p) { return ui.pointerDown(p, now); }
	bool move(Vec2 p) { return ui.pointerMove(p, now); }
	bool up(Vec2 p) { return ui.pointerUp(p, now); }
	bool click(Vec2 p) {
		const bool d = down(p);
		const bool u = up(p);
		return d && u;
	}
	Commands take() { return ui.takeCommands(); }
};

std::vector<Cmd> kinds(const Commands& c) {
	std::vector<Cmd> v;
	for (const Command& x : c) v.push_back(x.cmd);
	return v;
}

} // namespace

TEST(a_press_outside_the_panel_is_not_taken_and_neither_are_the_move_and_release_after_it) {
	UiRig t;
	const Vec2 away{20, 20};  // the panel is at the top right
	REQUIRE(!t.ui.layout().frame.contains(away));
	CHECK(!t.down(away));
	CHECK(!t.move(Vec2{40, 40}));
	CHECK(!t.up(Vec2{40, 40}));
	CHECK(t.take().empty());
	CHECK(!t.ui.gestureActive());
	CHECK(!t.ui.pointerOnPanel());
	// a drag that starts outside and ends over the panel stays the game's: the release is not the panel's either
	CHECK(!t.down(away));
	CHECK(!t.move(t.c(Widget::Content)));
	CHECK(!t.up(t.c(Widget::Content)));
	CHECK(t.take().empty());
}

TEST(a_press_on_the_panel_where_nothing_is_still_belongs_to_the_panel) {
	UiRig t;
	const Rect fit = t.r(Widget::Fit), cam = t.r(Widget::Camera);
	REQUIRE(cam.x0 - fit.x1 > 6);
	const Vec2 gap{(fit.x1 + cam.x0) * 0.5, fit.center().y};
	CHECK(t.down(gap));
	CHECK(t.up(gap));
	CHECK(t.take().empty());
}

TEST(each_button_released_on_gives_its_command) {
	struct Case { Widget w; Cmd c; };
	const Case cases[] = {
		{Widget::Collapse, Cmd::ToggleCollapse}, {Widget::Fullscreen, Cmd::ToggleFullscreen}, {Widget::Window, Cmd::ToggleWindow},
		{Widget::Close, Cmd::Close}, {Widget::Play, Cmd::TogglePlay}, {Widget::Slower, Cmd::SlowDown}, {Widget::Speed, Cmd::ResetSpeed},
		{Widget::Faster, Cmd::SpeedUp}, {Widget::Fit, Cmd::ToggleFit}, {Widget::Camera, Cmd::CameraNext}, {Widget::Bookmark, Cmd::AddBookmark},
		{Widget::Reload, Cmd::Reload},
	};
	for (const Case& k : cases) {
		UiRig t;
		REQUIRE(t.ui.layout().visible(k.w));
		CHECK(t.down(t.c(k.w)));
		CHECK(t.take().empty());  // nothing happens on the press
		CHECK(t.ui.pressed() == k.w);
		CHECK(t.up(t.c(k.w)));
		const Commands got = t.take();
		REQUIRE_EQ(got.size(), 1u);
		CHECK(got[0].cmd == k.c);
		CHECK(t.ui.pressed() == Widget::None);
	}
}

TEST(the_afk_and_settings_buttons_are_there_only_when_asked_for_and_give_their_commands) {
	UiRig t;
	CHECK(!t.ui.layout().visible(Widget::SkipAfk));
	CHECK(!t.ui.layout().visible(Widget::Settings));
	t.ui.setSkipAfkButton(true);
	t.ui.setSettingsButton(true);
	struct Case { Widget w; Cmd c; };
	for (const Case& k : {Case{Widget::SkipAfk, Cmd::ToggleSkipAfk}, Case{Widget::Settings, Cmd::OpenSettings}}) {
		REQUIRE(t.ui.layout().visible(k.w));
		CHECK(t.down(t.c(k.w)));
		CHECK(t.take().empty());  // nothing happens on the press
		CHECK(t.ui.pressed() == k.w);
		CHECK(t.up(t.c(k.w)));
		const Commands got = t.take();
		REQUIRE_EQ(got.size(), 1u);
		CHECK(got[0].cmd == k.c);
	}
}

TEST(the_live_button_gives_go_live_where_fit_and_reload_were_and_only_while_the_recording_is_live) {
	UiRig t;
	CHECK(t.ui.layout().visible(Widget::Fit));
	CHECK(!t.ui.layout().visible(Widget::Live));
	t.ui.setLive(true);
	REQUIRE(t.ui.layout().visible(Widget::Live));
	CHECK(!t.ui.layout().visible(Widget::Fit));
	CHECK(!t.ui.layout().visible(Widget::Reload));
	CHECK(t.down(t.c(Widget::Live)));
	CHECK(t.take().empty());   // nothing happens on the press
	CHECK(t.ui.pressed() == Widget::Live);
	CHECK(t.up(t.c(Widget::Live)));
	const Commands got = t.take();
	REQUIRE_EQ(got.size(), 1u);
	CHECK(got[0].cmd == Cmd::GoLive);
	// slid off before the release: nothing
	CHECK(t.down(t.c(Widget::Live)));
	t.move(t.c(Widget::Content));
	CHECK(t.up(t.c(Widget::Content)));
	CHECK(t.take().empty());
	// hovering it is reported like any other button
	t.move(t.c(Widget::Live));
	CHECK(t.ui.hover() == Widget::Live);
	// no longer live: the layout is the old one again, and the place of the button is a gap
	const Rect live = t.r(Widget::Live);
	t.ui.setLive(false);
	CHECK(!t.ui.layout().visible(Widget::Live));
	CHECK(t.ui.layout().visible(Widget::Fit));
	CHECK(t.ui.layout().visible(Widget::Reload));
	CHECK(t.down(live.center()));
	CHECK(t.up(live.center()));
	for (const Command& c : t.take()) CHECK(c.cmd != Cmd::GoLive);
	// the same value again changes nothing
	const Layout before = t.ui.layout();
	t.ui.setLive(false);
	CHECK(t.ui.layout().frame == before.frame);
	CHECK(t.ui.layout().visible(Widget::Fit) == before.visible(Widget::Fit));
}

TEST(a_button_pressed_and_released_somewhere_else_does_nothing_and_coming_back_arms_it_again) {
	UiRig t;
	CHECK(t.down(t.c(Widget::Play)));
	CHECK(t.ui.pressed() == Widget::Play);
	CHECK(t.move(t.c(Widget::Content)));          // slid off
	CHECK(t.ui.pressed() == Widget::None);
	CHECK(t.up(t.c(Widget::Content)));
	CHECK(t.take().empty());
	// off and back on: it acts
	CHECK(t.down(t.c(Widget::Play)));
	t.move(t.c(Widget::Content));
	CHECK(t.ui.pressed() == Widget::None);
	t.move(t.c(Widget::Play));
	CHECK(t.ui.pressed() == Widget::Play);
	CHECK(t.up(t.c(Widget::Play)));
	CHECK_EQ(t.take().size(), 1u);
	// pressed on one button, released on another: nothing, and the other one is not triggered
	CHECK(t.down(t.c(Widget::Play)));
	CHECK(t.up(t.c(Widget::Faster)));
	CHECK(t.take().empty());
	// released outside the panel altogether: still the panel's release, no command
	CHECK(t.down(t.c(Widget::Play)));
	CHECK(t.up(Vec2{5, 5}));
	CHECK(t.take().empty());
}

TEST(hovering_a_widget_is_reported_and_leaving_it_clears_it) {
	UiRig t;
	t.move(t.c(Widget::Faster));
	CHECK(t.ui.hover() == Widget::Faster);
	CHECK(t.ui.pointerOnPanel());
	t.move(t.c(Widget::Content));
	CHECK(t.ui.hover() == Widget::Content);
	t.move(Vec2{5, 5});
	CHECK(t.ui.hover() == Widget::None);
	CHECK(!t.ui.pointerOnPanel());
	// the corner shows its grip
	const Rect f = t.ui.layout().frame;
	t.move(Vec2{f.x1 - 1, f.y0 + 1});
	CHECK(t.ui.hoverGrip() == Grip::SE);
	t.move(t.c(Widget::Content));
	CHECK(t.ui.hoverGrip() == Grip::None);
	// moves over the panel are taken (the editor must not highlight what is under it), moves elsewhere are not
	CHECK(t.move(t.c(Widget::Content)));
	CHECK(!t.move(Vec2{5, 5}));
}

TEST(dragging_the_title_moves_the_panel_by_exactly_the_pointers_distance) {
	UiRig t;
	t.ui.panel().setPipRect(Rect{300, 150, 524, 300});
	const Rect start = t.ui.panel().pipRect();
	const Vec2 p = t.titleSpot();
	CHECK(t.down(p));
	CHECK(t.move(Vec2{p.x - 40, p.y - 25}));
	CHECK(t.move(Vec2{p.x - 100, p.y - 60}));
	CHECK(t.up(Vec2{p.x - 100, p.y - 60}));
	const Rect now = t.ui.panel().pipRect();
	CHECK(near(now.x0, start.x0 - 100));
	CHECK(near(now.y0, start.y0 - 60));
	CHECK(near(now.width(), start.width()));
	CHECK(near(now.height(), start.height()));
	CHECK(t.take().empty());  // a drag is not a click on anything
}

TEST(a_movement_smaller_than_the_dead_zone_does_not_move_the_panel_and_a_bigger_one_loses_nothing) {
	UiRig t;
	t.ui.panel().setPipRect(Rect{300, 150, 524, 300});
	const Rect start = t.ui.panel().pipRect();
	const Vec2 p = t.titleSpot();
	t.down(p);
	t.move(Vec2{p.x + 2, p.y});
	CHECK(t.ui.panel().pipRect() == start);
	t.move(Vec2{p.x + 2.9, p.y});
	CHECK(t.ui.panel().pipRect() == start);
	t.move(Vec2{p.x + 5, p.y + 1});           // out of the dead zone: the whole distance from the press counts
	CHECK(near(t.ui.panel().pipRect().x0, start.x0 + 5));
	CHECK(near(t.ui.panel().pipRect().y0, start.y0 + 1));
	t.move(Vec2{p.x + 1, p.y});               // back inside the zone: once started, the panel follows exactly
	CHECK(near(t.ui.panel().pipRect().x0, start.x0 + 1));
	t.up(Vec2{p.x + 1, p.y});
	CHECK(t.take().empty());
}

TEST(the_panel_cannot_be_dragged_off_the_screen) {
	UiRig t;
	const Vec2 p = t.titleSpot();
	t.down(p);
	t.move(Vec2{p.x + 5000, p.y + 5000});
	CHECK(t.ui.panel().frame().x1 <= t.ui.panel().screen().w + 1e-9);
	CHECK(t.ui.panel().frame().y1 <= t.ui.panel().screen().h + 1e-9);
	t.move(Vec2{p.x - 5000, p.y - 5000});
	CHECK(t.ui.panel().frame().x0 >= -1e-9);
	CHECK(t.ui.panel().frame().y0 >= -1e-9);
	t.up(Vec2{p.x - 5000, p.y - 5000});
}

TEST(two_quick_clicks_on_the_title_collapse_the_panel_and_slow_or_distant_ones_do_not) {
	{
		UiRig t;
		const Vec2 p = t.titleSpot();
		t.now = 1000;
		t.click(p);
		CHECK(t.take().empty());
		t.now = 1200;
		t.click(p);
		CHECK((kinds(t.take()) == std::vector<Cmd>{Cmd::ToggleCollapse}));
		t.now = 1300;
		t.click(p);   // the third click starts a new pair
		CHECK(t.take().empty());
		t.now = 1400;
		t.click(p);
		CHECK((kinds(t.take()) == std::vector<Cmd>{Cmd::ToggleCollapse}));
	}
	{
		UiRig t;
		const Vec2 p = t.titleSpot();
		t.now = 1000;
		t.click(p);
		t.now = 1351;  // too slow
		t.click(p);
		CHECK(t.take().empty());
	}
	{
		UiRig t;
		const Vec2 p = t.titleSpot();
		t.now = 1000;
		t.click(p);
		t.now = 1100;
		t.click(Vec2{p.x - 30, p.y});  // too far away
		CHECK(t.take().empty());
	}
	{
		UiRig t;
		const Vec2 p = t.titleSpot();
		t.now = 1000;
		t.click(p);
		t.now = 1100;
		t.down(p);
		t.move(Vec2{p.x - 40, p.y});   // the second press turns into a drag: not a double click
		t.up(Vec2{p.x - 40, p.y});
		CHECK(t.take().empty());
		t.now = 1150;
		t.click(Vec2{p.x - 40, p.y});  // and the drag did not leave a click behind to pair with
		CHECK(t.take().empty());
	}
	{
		UiRig t;
		const Vec2 p = t.titleSpot();
		t.now = 1000;
		t.click(p);
		t.now = 900;   // a clock that went backwards
		t.click(p);
		CHECK(t.take().empty());
	}
}

TEST(a_double_click_on_the_title_does_nothing_outside_the_pip_mode) {
	for (const Mode m : {Mode::Fullscreen, Mode::Window}) {
		UiRig t;
		t.ui.panel().setMode(m);
		const Vec2 p = t.titleSpot();
		t.now = 1000;
		t.click(p);
		t.now = 1100;
		t.click(p);
		CHECK(t.take().empty());
		// and the title cannot be dragged
		const Rect before = t.ui.panel().frame();
		t.down(p);
		t.move(Vec2{p.x - 100, p.y - 100});
		t.up(Vec2{p.x - 100, p.y - 100});
		CHECK(t.ui.panel().frame() == before);
	}
}

TEST(the_recording_indicator_is_part_of_the_drag_handle) {
	UiRig t;
	t.ui.panel().setPipRect(Rect{300, 150, 524, 300});
	const Rect start = t.ui.panel().pipRect();
	REQUIRE(t.ui.layout().visible(Widget::Rec));
	const Vec2 p = t.c(Widget::Rec);
	t.down(p);
	t.move(Vec2{p.x - 30, p.y});
	t.up(Vec2{p.x - 30, p.y});
	CHECK(near(t.ui.panel().pipRect().x0, start.x0 - 30));
	CHECK(t.take().empty());
}

TEST(dragging_a_corner_resizes_and_the_panel_keeps_the_opposite_corner) {
	UiRig t;
	t.ui.panel().setPipRect(Rect{300, 150, 524, 300});
	const Rect start = t.ui.panel().pipRect();
	const Vec2 corner{start.x1 - 1, start.y0 + 1};  // the bottom right grip
	REQUIRE(hitTest(t.ui.layout(), corner).grip == Grip::SE);
	CHECK(t.down(corner));
	CHECK(t.move(Vec2{corner.x + 40, corner.y - 30}));
	CHECK(t.up(Vec2{corner.x + 40, corner.y - 30}));
	const Rect now = t.ui.panel().pipRect();
	CHECK(near(now.x0, start.x0));
	CHECK(near(now.y1, start.y1));
	CHECK(near(now.x1, start.x1 + 40));
	CHECK(near(now.y0, start.y0 - 30));
	CHECK(t.take().empty());
}

TEST(pressing_the_time_line_scrubs_and_releasing_ends_the_scrub_at_the_pointer) {
	UiRig t;
	const Rect tr = t.ui.layout().track;
	CHECK(t.down(t.trackAt(0.25)));
	{
		const Commands c = t.take();
		REQUIRE_EQ(c.size(), 2u);
		CHECK(c[0].cmd == Cmd::ScrubBegin);
		CHECK(c[1].cmd == Cmd::ScrubTo);
		CHECK(near(c[1].value, 0.25, 1e-9));
	}
	CHECK(t.ui.scrubbing());
	t.move(t.trackAt(0.5));
	t.move(t.trackAt(0.6));
	t.move(t.trackAt(0.75));
	CHECK(t.ui.scrubbing());
	CHECK(near(t.ui.scrubberX(), 0.75 * tr.width(), 1e-6));
	{
		const Commands c = t.take();
		REQUIRE_EQ(c.size(), 1u);   // the burst of moves is one command: the newest position
		CHECK(c[0].cmd == Cmd::ScrubTo);
		CHECK(near(c[0].value, 0.75, 1e-9));
	}
	CHECK(t.up(t.trackAt(0.8)));
	{
		const Commands c = t.take();
		REQUIRE_EQ(c.size(), 1u);
		CHECK(c[0].cmd == Cmd::ScrubEnd);
		CHECK(near(c[0].value, 0.8, 1e-9));
	}
	CHECK(!t.ui.scrubbing());
	CHECK(t.ui.scrubberX() < 0.0 || t.ui.pointerOnPanel());
}

TEST(a_scrub_follows_the_pointer_beyond_the_panel_and_stops_at_the_ends) {
	UiRig t;
	t.down(t.trackAt(0.5));
	(void)t.take();
	CHECK(t.move(Vec2{-500, -500}));    // far outside the panel: still the scrub's
	{
		const Commands c = t.take();
		REQUIRE_EQ(c.size(), 1u);
		CHECK_EQ(c[0].value, 0.0);
	}
	CHECK(t.move(Vec2{5000, 5000}));
	{
		const Commands c = t.take();
		REQUIRE_EQ(c.size(), 1u);
		CHECK_EQ(c[0].value, 1.0);
	}
	CHECK(t.ui.scrubberX() >= 0.0);     // the tooltip still has a place on the line
	CHECK(t.up(Vec2{5000, 5000}));
	const Commands c = t.take();
	REQUIRE_EQ(c.size(), 1u);
	CHECK(c[0].cmd == Cmd::ScrubEnd);
	CHECK_EQ(c[0].value, 1.0);
}

TEST(pressing_the_margin_of_the_time_line_scrubs_to_the_end_it_is_nearer_to) {
	UiRig t;
	const Rect s = t.r(Widget::Scrubber), tr = t.ui.layout().track;
	REQUIRE(tr.x0 > s.x0 + 1);
	t.down(Vec2{s.x0 + 3.5, s.center().y});   // past the edge grip (3 points), before the bar (4)
	const Commands c = t.take();
	REQUIRE_EQ(c.size(), 2u);
	CHECK_EQ(c[1].value, 0.0);
	t.up(Vec2{s.x0 + 3.5, s.center().y});
	(void)t.take();
	t.down(Vec2{s.x1 - 3.5, s.center().y});
	const Commands d = t.take();
	REQUIRE_EQ(d.size(), 2u);
	CHECK_EQ(d[1].value, 1.0);
}

TEST(dragging_the_picture_pans_it_after_a_dead_zone_and_the_whole_distance_arrives) {
	UiRig t;
	const Vec2 p = t.c(Widget::Content);
	CHECK(t.down(p));
	CHECK(t.move(Vec2{p.x + 2, p.y}));    // inside the dead zone
	CHECK(t.take().empty());
	t.move(Vec2{p.x + 10, p.y - 4});
	t.move(Vec2{p.x + 14, p.y - 6});
	t.move(Vec2{p.x + 20, p.y - 9});
	CHECK(t.up(Vec2{p.x + 20, p.y - 9}));
	const Commands c = t.take();
	REQUIRE_EQ(c.size(), 1u);              // the pans add up into one
	CHECK(c[0].cmd == Cmd::Pan);
	CHECK(near(c[0].a.x, 20));             // all of it, including the part that was in the dead zone
	CHECK(near(c[0].a.y, -9));
}

TEST(a_click_on_the_picture_without_moving_does_nothing) {
	UiRig t;
	t.click(t.c(Widget::Content));
	CHECK(t.take().empty());
	// and a small tremble does not pan
	const Vec2 p = t.c(Widget::Content);
	t.down(p);
	t.move(Vec2{p.x + 1, p.y + 1});
	t.move(Vec2{p.x - 1, p.y});
	t.up(p);
	CHECK(t.take().empty());
}

TEST(the_wheel_over_the_picture_zooms_about_the_pointer) {
	UiRig t;
	const Vec2 p = t.c(Widget::Content);
	CHECK(t.ui.scroll(p, 1.0));
	Commands c = t.take();
	REQUIRE_EQ(c.size(), 1u);
	CHECK(c[0].cmd == Cmd::Zoom);
	CHECK(near(c[0].value, t.ui.config().zoomPerNotch));
	CHECK(c[0].a == p);
	CHECK(t.ui.scroll(p, -2.0));
	c = t.take();
	REQUIRE_EQ(c.size(), 1u);
	CHECK(near(c[0].value, std::pow(t.ui.config().zoomPerNotch, -2.0)));
	// one huge event is cut
	t.ui.scroll(p, 1e9);
	c = t.take();
	REQUIRE_EQ(c.size(), 1u);
	CHECK(near(c[0].value, std::pow(t.ui.config().zoomPerNotch, t.ui.config().maxNotchesPerEvent)));
	// nothing for a wheel that is not a number or does not turn
	t.ui.scroll(p, 0.0);
	t.ui.scroll(p, std::numeric_limits<double>::quiet_NaN());
	t.ui.scroll(p, std::numeric_limits<double>::infinity());
	CHECK(t.take().empty());
}

TEST(the_wheel_elsewhere_on_the_panel_is_taken_without_effect_and_outside_it_is_not_taken) {
	UiRig t;
	CHECK(t.ui.scroll(t.c(Widget::Scrubber), 1.0));
	CHECK(t.ui.scroll(t.c(Widget::Play), 1.0));
	CHECK(t.ui.scroll(t.titleSpot(), -1.0));
	CHECK(t.take().empty());
	CHECK(!t.ui.scroll(Vec2{5, 5}, 1.0));
	CHECK(t.take().empty());
}

TEST(cancelling_a_scrub_ends_it_where_it_is_so_the_clock_does_not_stay_paused) {
	UiRig t;
	t.down(t.trackAt(0.3));
	t.move(t.trackAt(0.45));
	(void)t.take();
	t.ui.pointerCancel();
	const Commands c = t.take();
	REQUIRE_EQ(c.size(), 1u);
	CHECK(c[0].cmd == Cmd::ScrubEnd);
	CHECK(near(c[0].value, 0.45, 1e-9));
	CHECK(!t.ui.gestureActive());
	// moves after the cancel are plain hovering
	t.move(t.trackAt(0.9));
	CHECK(t.take().empty());
	// and the release that follows is not the panel's: the press was cancelled
	CHECK(!t.up(t.trackAt(0.9)));
}

TEST(cancelling_with_nothing_going_on_does_nothing) {
	UiRig t;
	t.ui.pointerCancel();
	CHECK(t.take().empty());
	t.down(t.c(Widget::Play));
	t.ui.pointerCancel();
	CHECK(t.take().empty());
	CHECK(t.ui.pressed() == Widget::None);
}

TEST(cancelling_a_move_leaves_the_panel_where_it_is_and_stops_following_the_pointer) {
	UiRig t;
	t.ui.panel().setPipRect(Rect{300, 150, 524, 300});
	const Vec2 p = t.titleSpot();
	t.down(p);
	t.move(Vec2{p.x - 50, p.y});
	t.ui.pointerCancel();
	const Rect at = t.ui.panel().pipRect();
	CHECK(near(at.x0, 250));
	t.move(Vec2{p.x - 200, p.y});
	CHECK(t.ui.panel().pipRect() == at);
}

TEST(a_press_that_arrives_while_another_is_still_down_ends_the_first_properly) {
	UiRig t;
	t.down(t.trackAt(0.2));
	(void)t.take();
	t.down(t.c(Widget::Play));   // the release of the first press never came
	const Commands c = t.take();
	REQUIRE_EQ(c.size(), 1u);
	CHECK(c[0].cmd == Cmd::ScrubEnd);
	CHECK(!t.ui.scrubbing());
	CHECK(t.ui.pressed() == Widget::Play);
	t.up(t.c(Widget::Play));
	CHECK((kinds(t.take()) == std::vector<Cmd>{Cmd::TogglePlay}));
}

TEST(every_hotkey_action_has_its_command) {
	struct Case { Action a; Cmd c; };
	const Case cases[] = {
		{Action::ToggleFullscreen, Cmd::ToggleFullscreen}, {Action::ToggleCollapse, Cmd::ToggleCollapse}, {Action::PlayPause, Cmd::TogglePlay},
		{Action::SpeedUp, Cmd::SpeedUp}, {Action::SlowDown, Cmd::SlowDown}, {Action::JumpBack, Cmd::JumpBack}, {Action::JumpForward, Cmd::JumpForward},
		{Action::PreviousBookmark, Cmd::PreviousBookmark}, {Action::NextBookmark, Cmd::NextBookmark}, {Action::AddBookmark, Cmd::AddBookmark},
		{Action::CameraNext, Cmd::CameraNext}, {Action::GoToStart, Cmd::GoToStart}, {Action::GoToEnd, Cmd::GoToEnd},
		{Action::GoLive, Cmd::GoLive}, {Action::ToggleLoop, Cmd::ToggleLoop},
	};
	for (const Case& k : cases) {
		UiRig t;
		CHECK(t.ui.action(k.a));
		const Commands c = t.take();
		REQUIRE_EQ(c.size(), 1u);
		CHECK(c[0].cmd == k.c);
	}
	UiRig t;
	CHECK(!t.ui.action(Action::TogglePanel));   // showing and hiding the viewer is the Viewer's
	CHECK(t.take().empty());
	CHECK(!t.ui.action(Action::Count));
	// collapsing means nothing outside PiP: the action is known and does nothing
	t.ui.panel().setMode(Mode::Fullscreen);
	CHECK(t.ui.action(Action::ToggleCollapse));
	CHECK(t.take().empty());
	// every action of the table is one the panel knows (apart from TogglePanel)
	for (std::size_t i = 0; i < kActionCount; ++i) {
		UiRig u;
		const Action a = hotkeyTable()[i].action;
		if (a == Action::TogglePanel) continue;
		CHECK(u.ui.action(a));
	}
}

TEST(in_fullscreen_everything_belongs_to_the_panel) {
	UiRig t;
	t.ui.panel().setMode(Mode::Fullscreen);
	for (const Vec2 p : {Vec2{0, 0}, Vec2{799, 449}, Vec2{400, 225}, Vec2{3, 300}}) {
		CHECK(t.down(p));
		CHECK(t.up(p));
		CHECK(t.ui.scroll(p, 1.0));
	}
	t.take();
	// the picture can be panned and zoomed there too
	const Vec2 p = t.c(Widget::Content);
	t.down(p);
	t.move(Vec2{p.x + 30, p.y + 30});
	t.up(Vec2{p.x + 30, p.y + 30});
	const Commands c = t.take();
	REQUIRE_EQ(c.size(), 1u);
	CHECK(c[0].cmd == Cmd::Pan);
}

TEST(the_time_line_tooltip_position_is_known_only_over_the_line) {
	UiRig t;
	CHECK(t.ui.scrubberX() < 0.0);
	t.move(t.trackAt(0.5));
	CHECK(near(t.ui.scrubberX(), 0.5 * t.ui.layout().track.width(), 1e-6));
	t.move(t.c(Widget::Content));
	CHECK(t.ui.scrubberX() < 0.0);
	t.move(Vec2{5, 5});
	CHECK(t.ui.scrubberX() < 0.0);
}

TEST(a_burst_of_pointer_moves_is_one_command_not_a_thousand) {
	UiRig t;
	t.down(t.trackAt(0.1));
	for (int i = 0; i < 1000; ++i) t.move(t.trackAt(0.1 + 0.0008 * i));
	CHECK(t.take().size() <= 3u);
	t.up(t.trackAt(0.9));
	(void)t.take();
	const Vec2 p = t.c(Widget::Content);
	t.down(p);
	double sum = 0;
	for (int i = 1; i <= 1000; ++i) {
		t.move(Vec2{p.x + 0.01 * i, p.y});
		sum = 0.01 * i;
	}
	const Commands c = t.take();
	REQUIRE_EQ(c.size(), 1u);
	CHECK(near(c[0].a.x, sum, 1e-6));
}

TEST(random_input_keeps_the_panel_valid_balances_every_scrub_and_never_storms) {
	for (std::uint64_t seed = 1; seed <= 300; ++seed) {
		Rng rng(seed);
		UiRig t(Size{static_cast<double>(rng.range(200, 1400)), static_cast<double>(rng.range(120, 800))});
		int open = 0;                // scrubs begun and not ended
		bool pressTaken = false;
		bool down = false;
		for (int step = 0; step < 200; ++step) {
			t.now += rng.range(0, 400);
			const Rect f = t.ui.layout().frame;
			Vec2 p{rng.range(-50, static_cast<int>(t.ui.panel().screen().w) + 50) * 1.0, rng.range(-50, static_cast<int>(t.ui.panel().screen().h) + 50) * 1.0};
			if (!f.isEmpty() && rng.chance(0.6)) p = Vec2{f.x0 + rng.range(0, static_cast<int>(f.width())), f.y0 + rng.range(0, static_cast<int>(f.height()))};
			switch (rng.range(0, 9)) {
				case 0: case 1:
					if (!down) {
						pressTaken = t.down(p);
						down = true;
					}
					break;
				case 2: case 3: case 4: t.move(p); break;
				case 5: case 6:
					if (down) {
						const bool taken = t.up(p);
						if (taken != pressTaken) {
							th::report(__FILE__, __LINE__, "the release was not treated like its press, seed " + std::to_string(seed));
							return;
						}
						down = false;
					}
					break;
				case 7: t.ui.scroll(p, rng.range(-5, 5)); break;
				case 8:
					if (rng.chance(0.3)) {
						t.ui.pointerCancel();
						down = false;
					}
					break;
				case 9:
					if (!down && rng.chance(0.3)) {
						t.ui.panel().setScreen(Size{static_cast<double>(rng.range(100, 1500)), static_cast<double>(rng.range(100, 900))});
						if (rng.chance(0.3)) t.ui.panel().setMode(static_cast<Mode>(rng.range(1, 3)));
					}
					break;
			}
			const Commands c = t.take();
			if (c.size() > 4) {
				th::report(__FILE__, __LINE__, "a single input made " + std::to_string(c.size()) + " commands, seed " + std::to_string(seed));
				return;
			}
			for (const Command& x : c) {
				if (x.cmd == Cmd::ScrubBegin) {
					if (open != 0) {
						th::report(__FILE__, __LINE__, "a scrub began inside another, seed " + std::to_string(seed));
						return;
					}
					++open;
				} else if (x.cmd == Cmd::ScrubEnd) {
					if (open != 1) {
						th::report(__FILE__, __LINE__, "a scrub ended that had not begun, seed " + std::to_string(seed));
						return;
					}
					--open;
				} else if (x.cmd == Cmd::ScrubTo) {
					if (open != 1) {
						th::report(__FILE__, __LINE__, "a scrub position outside a scrub, seed " + std::to_string(seed));
						return;
					}
					if (!(x.value >= 0.0 && x.value <= 1.0)) {
						th::report(__FILE__, __LINE__, "a scrub position outside 0..1, seed " + std::to_string(seed));
						return;
					}
				}
			}
			const PanelModel& pm = t.ui.panel();
			if (pm.visible()) {
				const Rect fr = pm.frame();
				if (fr.x0 < -1e-9 || fr.y0 < -1e-9 || fr.x1 > pm.screen().w + 1e-9 || fr.y1 > pm.screen().h + 1e-9) {
					th::report(__FILE__, __LINE__, "the panel left the screen, seed " + std::to_string(seed));
					return;
				}
			}
		}
		// the stream ends; a cancel closes whatever is open
		t.ui.pointerCancel();
		for (const Command& x : t.take()) {
			if (x.cmd == Cmd::ScrubEnd) --open;
		}
		if (open != 0) {
			th::report(__FILE__, __LINE__, "a scrub was left open at the end, seed " + std::to_string(seed));
			return;
		}
	}
	++th::checks();
}

TEST(while_the_game_is_dragging_something_the_panel_does_not_take_the_moves_over_it) {
	UiRig t;
	// the left button went down outside the panel
	CHECK(!t.down(Vec2{20, 20}));
	CHECK(!t.move(t.c(Widget::Play)));
	CHECK(t.ui.hover() == Widget::None);
	CHECK(!t.ui.pointerOnPanel());
	CHECK(!t.up(t.c(Widget::Play)));
	CHECK(t.take().empty());
	// afterwards it is hovered again
	CHECK(t.move(t.c(Widget::Play)));
	CHECK(t.ui.hover() == Widget::Play);
	// another button (the editor's pan) is held
	t.ui.otherButton(true);
	CHECK(!t.move(t.c(Widget::Content)));
	CHECK(t.ui.hover() == Widget::None);
	t.ui.otherButton(true);
	t.ui.otherButton(false);
	CHECK(!t.move(t.c(Widget::Content)));   // one is still held
	t.ui.otherButton(false);
	t.ui.otherButton(false);                // an extra release is harmless
	CHECK(t.move(t.c(Widget::Content)));
	// a cancel forgets what is held
	t.ui.otherButton(true);
	t.ui.pointerCancel();
	CHECK(t.move(t.c(Widget::Content)));
	// the wheel is still the panel's over it
	t.ui.otherButton(true);
	CHECK(t.ui.scroll(t.c(Widget::Content), 1.0));
	t.ui.otherButton(false);
	(void)t.take();
}

// ---- a change that comes from inside (the viewer changed the panel's mode or the recording behind it) ----

TEST(a_change_from_inside_ends_the_gesture_but_the_press_stays_the_panels_until_its_release) {
	UiRig t;
	t.down(t.trackAt(0.3));
	t.move(t.trackAt(0.45));
	(void)t.take();
	t.ui.cancelGesture();
	const Commands c = t.take();
	REQUIRE_EQ(c.size(), 1u);
	CHECK(c[0].cmd == Cmd::ScrubEnd);
	CHECK(near(c[0].value, 0.45, 1e-9));
	CHECK(!t.ui.gestureActive());
	CHECK(t.ui.pressHeld());
	// moves are plain hovering now: nothing scrubs
	CHECK(t.move(t.trackAt(0.9)));
	CHECK(t.take().empty());
	// and the release is the panel's, as the press was: the game saw neither of them
	CHECK(t.up(t.trackAt(0.9)));
	CHECK(t.take().empty());
	CHECK(!t.ui.pressHeld());
	// afterwards the next press is a press like any other
	CHECK(t.down(t.c(Widget::Play)));
	CHECK(t.up(t.c(Widget::Play)));
	CHECK((kinds(t.take()) == std::vector<Cmd>{Cmd::TogglePlay}));
}

TEST(a_change_from_inside_does_not_make_a_drag_the_game_began_the_panels) {
	UiRig t;
	CHECK(!t.down(Vec2{20, 20}));  // the game's press
	t.ui.cancelGesture();
	CHECK(!t.ui.pressHeld());
	CHECK(!t.move(t.c(Widget::Play)));  // the game is still dragging: nothing is lit up, nothing taken
	CHECK(t.ui.hover() == Widget::None);
	CHECK(!t.up(t.c(Widget::Play)));
	CHECK(t.take().empty());
	// the full cancel (the window lost the pointer) does forget what the game was doing
	CHECK(!t.down(Vec2{20, 20}));
	t.ui.pointerCancel();
	CHECK(t.move(t.c(Widget::Play)));
}

TEST(only_the_gestures_that_need_the_recording_are_asked_to_end_when_it_changes) {
	UiRig t;
	CHECK(!t.ui.sessionGestureActive());
	const Vec2 grip = t.ui.layout().gripRect(Grip::SW).center();
	struct Case { Vec2 at; bool session; const char* what; };
	const Case cases[] = {
		{t.titleSpot(), false, "the title bar (moving the panel)"},
		{grip, false, "a resize grip"},
		{t.trackAt(0.5), true, "the time line"},
		{t.c(Widget::Content), true, "the picture"},
		{t.c(Widget::Play), true, "a button"},
	};
	for (const Case& k : cases) {
		REQUIRE(t.down(k.at));
		CHECK(t.ui.gestureActive());
		if (t.ui.sessionGestureActive() != k.session) th::report(__FILE__, __LINE__, std::string("wrong for ") + k.what);
		CHECK(t.ui.sessionGestureActive() == k.session);
		t.up(k.at);
		(void)t.take();
		CHECK(!t.ui.sessionGestureActive());
	}
}
