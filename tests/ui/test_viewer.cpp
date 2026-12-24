// Phase 6 tests: the viewer, the one object the game's side talks to: its modes and place, what it tells the host and when, the
// input it takes (pointer, wheel, hotkeys), opening a recording (loading, messages, attaching), what the chrome shows, and a fuzz
// over the whole chain (pointer, hotkeys, frames, loading, mode changes) with the invariants the host relies on.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "core/ui/viewer.hpp"
#include "harness.hpp"
#include "rng.hpp"
#include "ui_rig.hpp"

using namespace ltl;
using namespace ltl::ui;
using namespace std::chrono_literals;

namespace {

bool near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) <= eps; }

using EngineResult = Result<std::unique_ptr<replay::ReplayEngine>>;

constexpr double kScreenW = 569.0, kScreenH = 320.0;

bool insideScreen(const Rect& f, Size s) { return f.x0 >= -1e-9 && f.y0 >= -1e-9 && f.x1 <= s.w + 1e-9 && f.y1 <= s.h + 1e-9; }

bool hasText(const DrawList& l, const std::string& s) {
	for (const DrawOp& op : l) {
		if (op.kind == DrawOp::Kind::Text && op.text.find(s) != std::string::npos) return true;
	}
	return false;
}

bool waitUntil(const std::atomic<bool>& flag, int ms = 5000) {
	for (int i = 0; i < ms && !flag.load(); ++i) std::this_thread::sleep_for(1ms);
	return flag.load();
}

// The engine of a loading viewer: polled until it arrives (or the opening ends without one).
std::unique_ptr<replay::ReplayEngine> waitForEngine(Viewer& v, int ms = 8000) {
	for (int i = 0; i < ms; ++i) {
		if (auto e = v.pollLoading()) return e;
		if (!v.loading()) return nullptr;
		std::this_thread::sleep_for(1ms);
	}
	return nullptr;
}

// A job that waits for the cancel and says so.
AsyncOpen::Job blockedJob(std::atomic<bool>& started, std::atomic<bool>& stopped) {
	return [&started, &stopped](replay::ScanControl& ctl) -> EngineResult {
		started = true;
		while (!ctl.cancel.load()) std::this_thread::sleep_for(1ms);
		stopped = true;
		return fail(ErrorCode::Io, "cancelled");
	};
}

AsyncOpen::Job openJob(const rp::Recorded& rec) {
	return [&rec](replay::ScanControl& ctl) -> EngineResult { return replay::ReplayEngine::createFromFile(rec.reader, {}, &ctl); };
}

// A viewer and its host with no recording behind it.
struct Bare {
	ut::FakeHost host;
	Viewer v;
	explicit Bare(ViewerConfig cfg = {}, Size screen = Size{kScreenW, kScreenH}) : v(host, cfg) { v.setScreen(screen); }
};

// A viewer on a real recording: the replay view stands where the layer's would, and the viewer drives it.
struct Rig {
	ut::FakeHost host;
	ut::Playback p;
	Viewer v;
	double now = 50000.0;
	double seekClock = 0.0;
	double seekCostMs = 0.0;

	explicit Rig(sim::Script sc = ut::smallScript(1), ViewerConfig cfg = {}, Size screen = Size{kScreenW, kScreenH})
		: p(std::move(sc)), v(host, cfg) {
		v.setScreen(screen);
	}
	void attach() {
		v.attach(*p.view, [this] { return seekClock += seekCostMs; });
	}
	void openAttached() {
		v.open();
		attach();
	}

	Vec2 c(Widget w) const { return v.ui().layout().rect(w).center(); }
	Vec2 trackAt(double f) const {
		const Rect& t = v.ui().layout().track;
		return Vec2{t.x0 + f * t.width(), t.center().y};
	}
	Vec2 titleSpot() const { return v.ui().layout().titleText.center(); }

	bool down(Vec2 pt) { return v.pointerDown(pt, now); }
	bool move(Vec2 pt) { return v.pointerMove(pt, now); }
	bool up(Vec2 pt) { return v.pointerUp(pt, now); }
	bool click(Vec2 pt) {
		const bool d = down(pt);
		const bool u = up(pt);
		return d && u;
	}
	bool clickOn(Widget w) { return click(c(w)); }

	view::FrameReport frame(double dt = 16.0) {
		now += dt;
		++p.frames;
		v.beforeFrame(now);
		p.last = p.view->frame(view::FrameInput{dt, now, p.vp});
		v.afterFrame(p.last);
		return p.last;
	}
	void frames_(int n, double dt = 16.0) {
		for (int i = 0; i < n; ++i) frame(dt);
	}
	// Frames until the picture has caught up with the engine (the clock must not be running).
	bool settle(int limit = 400) {
		for (int i = 0; i < limit; ++i) {
			frame();
			if (p.last.idle && !(v.session() && v.session()->seekPending())) return true;
		}
		return false;
	}
	const view::Camera& camera() const { return p.view->camera().camera(); }
	// "" when the picture is what the engine's state says it should be
	std::string check() const { return p.check(); }
};

// ---- modes, opening and closing

TEST(a_new_viewer_is_hidden_and_takes_no_input) {
	Rig r;
	CHECK(!r.v.visible());
	CHECK(r.v.mode() == Mode::Hidden);
	CHECK(!r.v.collapsed());
	CHECK(!r.v.pictureWanted());
	CHECK(r.v.contentRect().isEmpty());
	const Vec2 spot{500, 300};
	CHECK(!r.v.pointerDown(spot, r.now));
	CHECK(!r.v.pointerMove(spot, r.now));
	CHECK(!r.v.pointerUp(spot, r.now));
	CHECK(!r.v.scroll(spot, 1.0));
	CHECK(!r.v.escape());
	const Chrome& ch = r.v.chrome(r.now);
	CHECK(ch.statics().empty());
	CHECK(ch.dynamics().empty());
	CHECK_EQ(r.host.calls(), 0);
}

TEST(opening_shows_the_panel_and_tells_the_host_once_and_closing_hides_it_and_tells_it_once) {
	Rig r;
	r.v.open();
	CHECK(r.v.visible());
	CHECK(r.v.mode() == Mode::Pip);
	CHECK_EQ(r.host.states, 1);
	CHECK(insideScreen(r.v.frame(), Size{kScreenW, kScreenH}));
	CHECK(!r.v.pictureWanted());  // nothing to show yet
	r.v.open();
	CHECK_EQ(r.host.states, 1);
	r.v.close();
	CHECK(!r.v.visible());
	CHECK_EQ(r.host.states, 2);
	r.v.close();
	CHECK_EQ(r.host.states, 2);
	CHECK_EQ(r.host.windowOn + r.host.windowOff, 0);
}

TEST(what_opening_shows_is_the_configured_mode_until_the_user_puts_the_viewer_somewhere_else) {
	ViewerConfig cfg;
	cfg.openMode = Mode::Fullscreen;
	Bare b(cfg);
	b.v.open();
	CHECK(b.v.mode() == Mode::Fullscreen);
	CHECK(b.v.frame() == (Rect{0, 0, kScreenW, kScreenH}));
	b.v.close();
	b.v.open();
	CHECK(b.v.mode() == Mode::Fullscreen);  // that is what was asked for
	CHECK(b.v.escape());
	CHECK(b.v.mode() == Mode::Pip);
	b.v.close();
	b.v.open();
	CHECK(b.v.mode() == Mode::Pip);         // the user has put it there since
}

TEST(a_configuration_that_says_hidden_opens_the_panel_in_the_corner) {
	ViewerConfig cfg;
	cfg.openMode = Mode::Hidden;
	Bare b(cfg);
	b.v.open();
	CHECK(b.v.mode() == Mode::Pip);
}

TEST(a_changed_open_mode_setting_is_what_showing_the_viewer_opens_next_and_an_unchanged_one_is_not) {
	Bare b;
	b.v.open();
	CHECK(b.v.mode() == Mode::Pip);
	b.v.close();
	ViewerConfig c;
	c.openMode = Mode::Fullscreen;
	b.v.applyConfig(c);  // the setting changed
	b.v.open();
	CHECK(b.v.mode() == Mode::Fullscreen);
	REQUIRE(b.v.escape());
	CHECK(b.v.mode() == Mode::Pip);  // the user puts it in the corner
	b.v.close();
	b.v.applyConfig(c);  // some setting changed, this one did not
	b.v.open();
	CHECK(b.v.mode() == Mode::Pip);
	b.v.close();
	c.openMode = Mode::Window;
	b.v.applyConfig(c);
	b.v.open();
	CHECK_EQ(b.host.windowOn, 1);  // it asks for the window; the host makes it
	b.v.setMode(Mode::Window);
	CHECK(b.v.mode() == Mode::Window);
	b.v.close();
	c.openMode = Mode::Hidden;  // "hidden" is the corner panel, as when the viewer is made
	b.v.applyConfig(c);
	b.v.open();
	CHECK(b.v.mode() == Mode::Pip);
}

TEST(new_settings_reach_the_jump_keys_and_a_session_the_viewer_makes_later) {
	Rig r;
	r.openAttached();
	r.frames_(2);
	REQUIRE(r.p.total() > 50'000.0);
	ViewerConfig c;
	c.session.jumpMs = 20'000.0;
	r.v.applyConfig(c);
	CHECK(r.v.action(Action::JumpForward));
	r.frame();
	CHECK(near(r.p.engine->clock().position(), 20'000.0, 1.0));
	r.v.detach();
	r.attach();  // a session made after the change has the setting as well
	CHECK(r.v.action(Action::JumpForward));
	r.frame();
	CHECK(near(r.p.engine->clock().position(), 40'000.0, 1.0));
	CHECK(r.v.action(Action::JumpBack));
	r.frame();
	CHECK(near(r.p.engine->clock().position(), 20'000.0, 1.0));
}

TEST(fullscreen_is_a_visit_while_the_corner_panel_and_the_window_are_places) {
	Rig r;
	r.v.open();
	const Rect place = r.v.frame();
	r.v.setMode(Mode::Fullscreen);
	r.v.close();
	r.v.open();
	CHECK(r.v.mode() == Mode::Pip);
	CHECK(r.v.frame() == place);
	// the key and the button go there and back, and the panel is where it was
	CHECK(r.v.action(Action::ToggleFullscreen));
	CHECK(r.v.mode() == Mode::Fullscreen);
	CHECK(r.v.action(Action::ToggleFullscreen));
	CHECK(r.v.mode() == Mode::Pip);
	CHECK(r.v.frame() == place);
}

TEST(the_window_is_made_by_the_host_and_the_viewer_waits_for_it) {
	ViewerConfig cfg;
	cfg.openMode = Mode::Window;
	Bare b(cfg);
	b.v.open();
	CHECK_EQ(b.host.windowOn, 1);
	CHECK(!b.v.visible());  // not before the host says the window exists
	CHECK_EQ(b.host.states, 0);
	b.v.setMode(Mode::Window);
	CHECK(b.v.visible());
	CHECK(b.v.mode() == Mode::Window);
	CHECK_EQ(b.host.states, 1);
	b.v.close();
	CHECK(!b.v.visible());
	CHECK_EQ(b.host.windowOff, 1);
	b.v.open();  // a window again: that is where it was
	CHECK_EQ(b.host.windowOn, 2);
}

TEST(a_window_the_user_closed_is_reported_with_set_mode_and_asks_for_nothing_more) {
	Bare b;
	b.v.open();
	b.v.setMode(Mode::Window);  // the host made the window
	b.v.setMode(Mode::Hidden);  // and the user closed it
	CHECK(!b.v.visible());
	CHECK_EQ(b.host.windowOff, 0);
	CHECK_EQ(b.host.windowOn, 0);
	b.v.open();  // it remembers having been in a window
	CHECK_EQ(b.host.windowOn, 1);
}

TEST(a_host_that_makes_the_window_from_inside_the_request_leaves_a_consistent_viewer) {
	ViewerConfig cfg;
	cfg.openMode = Mode::Window;
	Rig r(ut::smallScript(5), cfg);
	r.host.onWindow = [&](bool on) { r.v.setMode(on ? Mode::Window : Mode::Pip); };
	r.v.open();
	CHECK(r.v.mode() == Mode::Window);
	CHECK_EQ(r.host.windowOn, 1);
	CHECK_EQ(r.host.states, 1);
	// the window button asks to go back into the game: the host does it from inside the request
	REQUIRE(r.v.ui().layout().visible(Widget::Window));
	CHECK(r.clickOn(Widget::Window));
	CHECK_EQ(r.host.windowOff, 1);
	CHECK(r.v.mode() == Mode::Pip);
	// and out again
	REQUIRE(r.v.ui().layout().visible(Widget::Window));
	CHECK(r.clickOn(Widget::Window));
	CHECK_EQ(r.host.windowOn, 2);
	CHECK(r.v.mode() == Mode::Window);
	// closing from the window takes the window down; a host that reports it must not bring the viewer back
	r.host.onWindow = [&](bool on) {
		if (!on) r.v.setMode(Mode::Hidden);
	};
	r.v.close();
	CHECK(!r.v.visible());
	CHECK_EQ(r.host.windowOff, 2);
}

TEST(escape_leaves_fullscreen_and_does_nothing_anywhere_else) {
	Bare b;
	CHECK(!b.v.escape());  // hidden
	b.v.open();
	CHECK(!b.v.escape());  // corner panel
	CHECK(b.v.visible());
	b.v.setMode(Mode::Fullscreen);
	const int before = b.host.states;
	CHECK(b.v.escape());
	CHECK(b.v.mode() == Mode::Pip);
	CHECK_EQ(b.host.states, before + 1);
	b.v.setMode(Mode::Window);
	CHECK(!b.v.escape());  // a window is not left with escape
	CHECK(b.v.mode() == Mode::Window);
}

TEST(a_mode_change_ends_the_pointer_gesture_and_a_scrub_in_progress_and_the_release_is_still_the_panels) {
	Rig r;
	r.openAttached();
	r.v.session()->togglePlay();
	REQUIRE(r.down(r.trackAt(0.4)));
	CHECK(r.v.session()->scrubbing());
	CHECK(!r.p.engine->clock().playing());
	r.v.setMode(Mode::Fullscreen);
	CHECK(!r.v.ui().gestureActive());
	CHECK(!r.v.session()->scrubbing());  // it ended where it was: the clock is not left paused
	r.frames_(3);
	CHECK(r.p.engine->clock().playing());
	// the finger is still down: its release is the panel's and does nothing more
	CHECK(r.up(r.trackAt(0.4)));
	CHECK(!r.v.ui().hasCommands());
	// the same for a move of the panel itself
	r.v.setMode(Mode::Pip);
	const Rect at = r.v.frame();
	const Vec2 t = r.titleSpot();
	REQUIRE(r.down(t));
	REQUIRE(r.move(Vec2{t.x - 40, t.y - 20}));
	r.v.setMode(Mode::Fullscreen);
	r.v.setMode(Mode::Pip);
	CHECK(!r.v.ui().gestureActive());
	CHECK(r.v.frame().width() == at.width());
	const Rect now = r.v.frame();
	r.move(Vec2{t.x - 100, t.y - 60});  // the panel no longer follows the pointer
	CHECK(r.v.frame() == now);
	CHECK(r.up(Vec2{t.x - 100, t.y - 60}));
}

TEST(the_panel_stays_on_the_screen_when_the_screen_changes) {
	Rig r;
	r.v.open();
	const Size sizes[] = {{320, 200}, {200, 120}, {1920, 1080}, {569, 320}, {640, 360}};
	for (const Size& s : sizes) {
		r.v.setScreen(s);
		CHECK(insideScreen(r.v.frame(), s));
	}
	r.v.setMode(Mode::Fullscreen);
	r.v.setScreen(Size{800, 600});
	CHECK(r.v.frame() == (Rect{0, 0, 800, 600}));
}

// ---- the place

TEST(the_place_is_saved_and_restored_and_garbage_is_refused) {
	Rig r;
	r.v.open();
	const Vec2 t = r.titleSpot();
	REQUIRE(r.down(t));
	REQUIRE(r.move(Vec2{t.x - 60, t.y - 40}));
	REQUIRE(r.up(Vec2{t.x - 60, t.y - 40}));
	const Rect moved = r.v.frame();
	const std::string saved = r.v.savePlace();
	Rig other;
	CHECK(other.v.restorePlace(saved));
	other.v.open();
	CHECK(other.v.frame() == moved);
	const std::string good = other.v.savePlace();
	const int told = other.host.calls();
	const char* bad[] = {"", "pip", "pip=1,2,3", "pip=a,b,c,d;c=0", "pip=0,0,0,0;c=7", "c=1", "pip=1,2,3,4;c=0;x", "pip=nan,0,10,10;c=0"};
	for (const char* text : bad) {
		CHECK(!other.v.restorePlace(text));
		CHECK_EQ(other.v.savePlace(), good);
	}
	CHECK(!other.v.restorePlace(std::string(1000, '9')));
	CHECK_EQ(other.v.savePlace(), good);
	CHECK_EQ(other.host.calls(), told);
}

TEST(a_move_of_the_panel_tells_the_host_when_it_ends_and_not_before) {
	Rig r;
	r.v.open();
	const int before = r.host.places;
	const Rect start = r.v.frame();
	const Vec2 t = r.titleSpot();
	REQUIRE(r.down(t));
	REQUIRE(r.move(Vec2{t.x - 30, t.y - 20}));
	REQUIRE(r.move(Vec2{t.x - 60, t.y - 40}));
	CHECK_EQ(r.host.places, before);  // still moving
	const Rect during = r.v.frame();
	CHECK(near(during.x0, start.x0 - 60));
	CHECK(near(during.y0, start.y0 - 40));
	CHECK(r.up(Vec2{t.x - 60, t.y - 40}));
	CHECK_EQ(r.host.places, before + 1);
	CHECK(r.v.frame() == during);
}

TEST(a_resize_of_the_panel_tells_the_host_when_it_ends) {
	Rig r;
	r.v.open();
	const Rect start = r.v.frame();
	const Vec2 g = r.v.ui().layout().gripRect(Grip::SW).center();
	REQUIRE(r.down(g));
	REQUIRE(r.move(Vec2{g.x - 50, g.y - 30}));
	CHECK_EQ(r.host.places, 0);
	REQUIRE(r.up(Vec2{g.x - 50, g.y - 30}));
	CHECK_EQ(r.host.places, 1);
	CHECK(r.v.frame().width() > start.width() + 40);
	CHECK(insideScreen(r.v.frame(), Size{kScreenW, kScreenH}));
}

TEST(a_release_the_panel_did_not_take_tells_the_host_nothing) {
	Rig r;
	r.v.open();
	const Vec2 away{20, 20};
	CHECK(!r.down(away));
	CHECK(!r.move(Vec2{30, 30}));
	CHECK(!r.up(Vec2{30, 30}));
	CHECK_EQ(r.host.places, 0);
}

TEST(restoring_a_collapsed_place_collapses_the_panel_and_tells_the_host_once) {
	Rig r;
	r.openAttached();
	const int before = r.host.states;
	CHECK(r.v.pictureWanted());
	CHECK(r.v.restorePlace("pip=300,150,524,300;c=1"));
	CHECK(r.v.collapsed());
	CHECK(!r.v.pictureWanted());
	CHECK_EQ(r.host.states, before + 1);
	CHECK(r.v.restorePlace("pip=300,150,524,300;c=0"));
	CHECK(!r.v.collapsed());
	CHECK(r.v.pictureWanted());
	CHECK_EQ(r.host.states, before + 2);
	CHECK(r.v.restorePlace("pip=300,150,524,300;c=0"));  // the same again: nothing to tell
	CHECK_EQ(r.host.states, before + 2);
}

TEST(a_place_restored_before_the_first_opening_is_where_it_opens) {
	Bare b;
	CHECK(b.v.restorePlace("pip=300,150,524,300;c=1"));
	CHECK_EQ(b.host.states, 0);  // nothing is visible yet: nothing to tell
	b.v.open();
	CHECK(b.v.collapsed());
	CHECK(near(b.v.frame().x0, 300));
}

// ---- what the host is told

TEST(the_host_hears_every_change_of_what_it_has_to_act_on_exactly_once) {
	Rig r;
	int n = 0;
	r.v.open();
	++n;  // corner panel, not collapsed, no picture
	CHECK_EQ(r.host.states, n);
	r.attach();
	++n;  // the picture is wanted now
	CHECK_EQ(r.host.states, n);
	r.attach();  // another session on the same view: nothing changed
	CHECK_EQ(r.host.states, n);
	r.v.setMode(Mode::Fullscreen);
	++n;
	r.v.setMode(Mode::Fullscreen);  // no change
	CHECK_EQ(r.host.states, n);
	r.v.setMode(Mode::Pip);
	++n;
	REQUIRE(r.clickOn(Widget::Collapse));
	++n;  // collapsed AND no picture: one notification for both
	CHECK(r.v.collapsed());
	CHECK(!r.v.pictureWanted());
	CHECK_EQ(r.host.states, n);
	REQUIRE(r.clickOn(Widget::Collapse));
	++n;
	CHECK_EQ(r.host.states, n);
	r.v.detach();
	++n;
	r.v.detach();  // nothing to detach
	CHECK_EQ(r.host.states, n);
	r.v.close();
	++n;
	CHECK_EQ(r.host.states, n);
}

TEST(the_host_is_told_after_the_state_changed_and_never_twice_in_a_row_the_same_thing) {
	struct Seen {
		Mode m;
		bool collapsed, picture;
		bool operator==(const Seen&) const = default;
	};
	Rig r;
	std::vector<Seen> seen;
	r.host.onState = [&] { seen.push_back(Seen{r.v.mode(), r.v.collapsed(), r.v.pictureWanted()}); };
	r.v.open();
	r.attach();
	r.v.setMode(Mode::Fullscreen);
	r.v.escape();
	r.v.action(Action::ToggleCollapse);
	r.v.action(Action::ToggleCollapse);
	r.v.detach();
	r.v.close();
	REQUIRE(seen.size() == 8u);
	for (std::size_t i = 1; i < seen.size(); ++i) CHECK(!(seen[i] == seen[i - 1]));
	CHECK(seen.front() == (Seen{Mode::Pip, false, false}));
	CHECK(seen.back() == (Seen{Mode::Hidden, false, false}));
	CHECK(seen[1] == (Seen{Mode::Pip, false, true}));
}

TEST(a_host_that_closes_the_viewer_when_it_is_told_something_leaves_a_consistent_state) {
	Bare b;
	bool once = true;
	b.host.onState = [&] {
		if (once && b.v.visible()) {
			once = false;
			b.v.close();
		}
	};
	b.v.open();
	CHECK(!b.v.visible());
	CHECK_EQ(b.host.states, 2);  // told about the opening, closed it from inside, told about that too
	b.v.open();
	CHECK(b.v.visible());
	CHECK_EQ(b.host.states, 3);
}

// ---- input while closed, hotkeys, buttons

TEST(while_the_viewer_is_closed_only_the_hotkeys_that_say_so_work) {
	for (int i = 0; i < static_cast<int>(Action::Count); ++i) {
		const Action a = static_cast<Action>(i);
		Bare b;
		const bool expected = a == Action::TogglePanel || a == Action::AddBookmark;
		CHECK(hotkeyFor(a).withoutViewer == expected);  // the table says what the viewer does
		const bool taken = b.v.action(a);
		if (taken != expected) th::report(__FILE__, __LINE__, "wrong answer for action " + std::to_string(i));
		CHECK(taken == expected);
		if (a == Action::TogglePanel) {
			CHECK(b.v.visible());
			CHECK_EQ(b.host.states, 1);
		} else if (a == Action::AddBookmark) {
			CHECK(!b.v.visible());
			CHECK_EQ(b.host.bookmarks, 1);
			CHECK_EQ(b.host.calls(), 1);
		} else {
			CHECK(!b.v.visible());
			CHECK_EQ(b.host.calls(), 0);
		}
	}
}

TEST(the_toggle_key_opens_and_closes_and_is_always_taken) {
	Bare b;
	CHECK(b.v.action(Action::TogglePanel));
	CHECK(b.v.visible());
	CHECK(b.v.action(Action::TogglePanel));
	CHECK(!b.v.visible());
	b.v.setMode(Mode::Fullscreen);
	CHECK(b.v.action(Action::TogglePanel));
	CHECK(!b.v.visible());
	b.v.setMode(Mode::Window);
	CHECK(b.v.action(Action::TogglePanel));
	CHECK(!b.v.visible());
	CHECK_EQ(b.host.windowOff, 1);  // closing a window takes the window down
}

TEST(each_button_does_what_it_says_when_it_is_clicked) {
	{
		Rig r;
		r.openAttached();
		REQUIRE(r.v.ui().layout().visible(Widget::Play));
		CHECK(r.clickOn(Widget::Play));
		CHECK(r.p.engine->clock().playing());
		CHECK(r.v.session()->transport().playing);
		CHECK(r.clickOn(Widget::Play));
		CHECK(!r.p.engine->clock().playing());
	}
	{
		Rig r;
		r.openAttached();
		for (const Widget w : {Widget::Slower, Widget::Speed, Widget::Faster}) REQUIRE(r.v.ui().layout().visible(w));
		const double s0 = r.p.engine->clock().speed();
		CHECK(r.clickOn(Widget::Faster));
		const double s1 = r.p.engine->clock().speed();
		CHECK(s1 > s0);
		CHECK(r.clickOn(Widget::Faster));
		const double s2 = r.p.engine->clock().speed();
		CHECK(s2 > s1);
		CHECK(r.clickOn(Widget::Slower));
		CHECK(r.p.engine->clock().speed() < s2);
		CHECK(r.clickOn(Widget::Speed));
		CHECK(near(r.p.engine->clock().speed(), 1.0));
	}
	{
		Rig r;
		r.openAttached();
		REQUIRE(r.v.ui().layout().visible(Widget::Fit));
		CHECK(!r.p.engine->clock().fitting());
		CHECK(r.clickOn(Widget::Fit));
		CHECK(r.p.engine->clock().fitting());
		CHECK(r.clickOn(Widget::Fit));
		CHECK(!r.p.engine->clock().fitting());
	}
	{
		Rig r;
		r.openAttached();
		REQUIRE(r.v.ui().layout().visible(Widget::Camera));
		using view::CameraMode;
		CHECK(r.p.view->camera().mode() == CameraMode::FollowEdits);
		CHECK(r.clickOn(Widget::Camera));
		CHECK(r.p.view->camera().mode() == CameraMode::FollowEditor);
		CHECK(r.clickOn(Widget::Camera));
		CHECK(r.p.view->camera().mode() == CameraMode::FitLevel);
		CHECK(r.clickOn(Widget::Camera));
		CHECK(r.p.view->camera().mode() == CameraMode::Free);
		CHECK(r.clickOn(Widget::Camera));
		CHECK(r.p.view->camera().mode() == CameraMode::FollowEdits);
	}
	{
		Rig r;
		r.openAttached();
		REQUIRE(r.v.ui().layout().visible(Widget::Bookmark));
		REQUIRE(r.v.ui().layout().visible(Widget::Reload));
		CHECK(r.clickOn(Widget::Bookmark));
		CHECK_EQ(r.host.bookmarks, 1);
		CHECK(r.clickOn(Widget::Reload));
		CHECK_EQ(r.host.reloads, 1);
		CHECK_EQ(r.host.bookmarks, 1);
	}
	{
		Rig r;
		r.openAttached();
		CHECK(r.clickOn(Widget::Close));
		CHECK(!r.v.visible());
	}
}

TEST(the_bookmark_button_always_asks_the_host_which_says_what_it_can_do_about_it) {
	// The button is drawn dimmed while nothing is being recorded; the click still goes to the host (which tells the player why
	// nothing happened), exactly like the hotkey does while the viewer is closed.
	Rig r;
	r.openAttached();
	r.v.setCanBookmark(false);
	CHECK(r.clickOn(Widget::Bookmark));
	CHECK_EQ(r.host.bookmarks, 1);
}

TEST(the_transport_buttons_do_nothing_without_a_recording) {
	Rig r;
	r.v.open();
	for (const Widget w : {Widget::Play, Widget::Slower, Widget::Speed, Widget::Faster, Widget::Fit, Widget::Camera}) {
		if (r.v.ui().layout().visible(w)) CHECK(r.clickOn(w));
	}
	CHECK_EQ(r.host.calls(), 1 + r.host.places);  // the opening, and the places the clicks settled
	CHECK(!r.p.engine->clock().playing());
	CHECK(near(r.p.engine->clock().speed(), 1.0));
	CHECK(!r.p.engine->clock().fitting());
	CHECK(r.p.view->camera().mode() == view::CameraMode::FollowEdits);
}

TEST(a_button_pressed_and_released_elsewhere_does_nothing_and_one_moved_off_and_back_does_fire) {
	Rig r;
	r.openAttached();
	REQUIRE(r.down(r.c(Widget::Faster)));
	CHECK(r.v.ui().pressed() == Widget::Faster);
	r.move(r.c(Widget::Content));
	CHECK(r.v.ui().pressed() == Widget::None);
	CHECK(r.up(r.c(Widget::Content)));  // the release is the panel's, and nothing fires
	CHECK(near(r.p.engine->clock().speed(), 1.0));
	REQUIRE(r.down(r.c(Widget::Faster)));
	r.move(r.c(Widget::Content));
	r.move(r.c(Widget::Faster));
	CHECK(r.v.ui().pressed() == Widget::Faster);
	CHECK(r.up(r.c(Widget::Faster)));
	CHECK(near(r.p.engine->clock().speed(), 2.0));
}

TEST(the_collapse_button_shrinks_the_panel_to_its_title_bar_stops_the_picture_and_tells_the_host) {
	Rig r;
	r.openAttached();
	const Rect full = r.v.frame();
	CHECK(r.v.pictureWanted());
	CHECK(!r.v.contentRect().isEmpty());
	const int places = r.host.places;
	REQUIRE(r.clickOn(Widget::Collapse));
	CHECK(r.v.collapsed());
	CHECK(!r.v.pictureWanted());
	CHECK(r.v.frame().height() < full.height());
	CHECK(r.v.contentRect().isEmpty());
	CHECK(r.host.places > places);
	REQUIRE(r.clickOn(Widget::Collapse));
	CHECK(!r.v.collapsed());
	CHECK(r.v.pictureWanted());
	CHECK(r.v.frame() == full);
	// a double click on the title bar does the same, a slow second click does not
	const Vec2 t = r.titleSpot();
	r.click(t);
	r.now += 100;
	r.click(t);
	CHECK(r.v.collapsed());
	REQUIRE(r.clickOn(Widget::Collapse));
	CHECK(!r.v.collapsed());
	r.now += 5000;
	r.click(r.titleSpot());
	r.now += 1000;
	r.click(r.titleSpot());
	CHECK(!r.v.collapsed());
}

TEST(a_collapsed_panel_that_goes_fullscreen_comes_back_collapsed) {
	Rig r;
	r.openAttached();
	REQUIRE(r.clickOn(Widget::Collapse));
	CHECK(r.v.action(Action::ToggleFullscreen));
	CHECK(r.v.mode() == Mode::Fullscreen);
	CHECK(!r.v.collapsed());
	CHECK(r.v.pictureWanted());  // fullscreen shows the picture
	CHECK(r.v.escape());
	CHECK(r.v.mode() == Mode::Pip);
	CHECK(r.v.collapsed());
	CHECK(!r.v.pictureWanted());
	// fullscreen has nothing to collapse
	r.v.setMode(Mode::Fullscreen);
	CHECK(r.v.action(Action::ToggleCollapse));  // known, and nothing happens
	CHECK(r.v.mode() == Mode::Fullscreen);
	CHECK(!r.v.ui().layout().visible(Widget::Collapse));
}

TEST(the_fullscreen_button_goes_there_and_back) {
	Rig r;
	r.openAttached();
	const Rect place = r.v.frame();
	REQUIRE(r.clickOn(Widget::Fullscreen));
	CHECK(r.v.mode() == Mode::Fullscreen);
	CHECK(r.v.frame() == (Rect{0, 0, kScreenW, kScreenH}));
	REQUIRE(r.v.ui().layout().visible(Widget::Fullscreen));
	REQUIRE(r.clickOn(Widget::Fullscreen));
	CHECK(r.v.mode() == Mode::Pip);
	CHECK(r.v.frame() == place);
}

TEST(the_window_button_asks_the_host_and_is_not_there_when_the_window_feature_is_off) {
	Rig r;
	r.openAttached();
	REQUIRE(r.v.ui().layout().visible(Widget::Window));
	CHECK(r.clickOn(Widget::Window));
	CHECK_EQ(r.host.windowOn, 1);
	CHECK(r.v.mode() == Mode::Pip);  // the host has not said yes yet
	r.v.setWindowButton(false);
	CHECK(!r.v.ui().layout().visible(Widget::Window));
	// the buttons beside it moved over to take its place, and none of them asks for a window
	REQUIRE(r.clickOn(Widget::Fullscreen));
	CHECK(r.v.mode() == Mode::Fullscreen);
	CHECK(r.v.escape());
	CHECK_EQ(r.host.windowOn, 1);
	r.v.setWindowButton(true);
	CHECK(r.v.ui().layout().visible(Widget::Window));
}

TEST(hotkeys_reach_the_transport_the_camera_and_the_host_while_the_viewer_is_open) {
	const auto fresh = [] {
		auto r = std::make_unique<Rig>(ut::withBookmarks(ut::smallScript(7, 2, 200), 3));
		r->openAttached();
		return r;
	};
	{
		auto r = fresh();
		CHECK(r->v.action(Action::PlayPause));
		CHECK(r->p.engine->clock().playing());
		CHECK(r->v.action(Action::PlayPause));
		CHECK(!r->p.engine->clock().playing());
	}
	{
		auto r = fresh();
		CHECK(r->v.action(Action::SpeedUp));
		CHECK(near(r->p.engine->clock().speed(), 2.0));
		CHECK(r->v.action(Action::SlowDown));
		CHECK(near(r->p.engine->clock().speed(), 1.0));
	}
	{
		auto r = fresh();
		CHECK(r->v.action(Action::GoToEnd));
		r->frame();
		CHECK(near(r->p.fraction(), 1.0, 1e-9));
		CHECK(r->v.action(Action::JumpBack));
		r->frame();
		CHECK(r->p.fraction() < 1.0);
		CHECK(r->p.fraction() > 0.0);
		CHECK(r->v.action(Action::GoToStart));
		r->frame();
		CHECK(near(r->p.fraction(), 0.0, 1e-9));
		CHECK(r->v.action(Action::JumpForward));
		r->frame();
		CHECK(r->p.fraction() > 0.0);
	}
	{
		auto r = fresh();
		const auto& marks = r->p.engine->timeline().bookmarks;
		REQUIRE_EQ(marks.size(), 3u);
		REQUIRE(marks[1].rt > marks[0].rt + 2000);
		CHECK(r->v.action(Action::NextBookmark));
		r->frame();
		const std::uint64_t at1 = r->p.engine->position().recording;
		CHECK(at1 >= marks[0].rt);
		CHECK(at1 <= marks[0].rt + 500);
		CHECK(r->v.action(Action::NextBookmark));
		r->frame();
		const std::uint64_t at2 = r->p.engine->position().recording;
		CHECK(at2 >= marks[1].rt);
		CHECK(at2 <= marks[1].rt + 500);
		CHECK(r->v.action(Action::PreviousBookmark));
		r->frame();
		const std::uint64_t at3 = r->p.engine->position().recording;
		CHECK(at3 >= marks[0].rt);
		CHECK(at3 <= marks[0].rt + 500);
	}
	{
		auto r = fresh();
		CHECK(r->v.action(Action::CameraNext));
		CHECK(r->p.view->camera().mode() == view::CameraMode::FollowEditor);
	}
	{
		auto r = fresh();
		CHECK(r->v.action(Action::AddBookmark));
		CHECK_EQ(r->host.bookmarks, 1);
	}
	{
		auto r = fresh();
		CHECK(r->v.action(Action::ToggleCollapse));
		CHECK(r->v.collapsed());
		CHECK(r->v.action(Action::ToggleCollapse));
		CHECK(!r->v.collapsed());
		CHECK(r->v.action(Action::ToggleFullscreen));
		CHECK(r->v.mode() == Mode::Fullscreen);
		CHECK(r->v.action(Action::ToggleFullscreen));
		CHECK(r->v.mode() == Mode::Pip);
		CHECK(r->v.action(Action::TogglePanel));
		CHECK(!r->v.visible());
	}
}

TEST(hotkeys_without_a_recording_are_known_and_do_nothing_but_what_the_host_does) {
	for (int i = 0; i < static_cast<int>(Action::Count); ++i) {
		const Action a = static_cast<Action>(i);
		if (a == Action::TogglePanel) continue;
		Bare b;
		b.v.open();
		const int base = b.host.calls();
		const bool known = b.v.action(a);
		if (!known) th::report(__FILE__, __LINE__, "an action the panel does not know: " + std::to_string(i));
		CHECK(known);
		int expected = 0;  // the calls to the host that the action is supposed to make
		if (a == Action::ToggleFullscreen) expected = 1;  // the new state
		if (a == Action::ToggleCollapse) expected = 2;    // the new state, and the place to save
		if (a == Action::AddBookmark) expected = 1;
		CHECK_EQ(b.host.calls(), base + expected);
		CHECK(!b.v.hasSession());
	}
}

// ---- the time line, the picture

TEST(a_drag_on_the_time_line_pauses_scrubs_and_lets_go_where_the_pointer_is) {
	Rig r;
	r.openAttached();
	r.v.session()->togglePlay();
	r.frames_(10);
	REQUIRE(r.down(r.trackAt(0.5)));
	CHECK(r.v.session()->scrubbing());
	CHECK(!r.p.engine->clock().playing());      // the drag holds the clock
	CHECK(r.v.session()->transport().playing);  // and the button keeps saying "playing"
	r.frame();
	CHECK(near(r.p.fraction(), 0.5, 0.02));
	REQUIRE(r.move(r.trackAt(0.25)));
	r.frame();
	CHECK(near(r.p.fraction(), 0.25, 0.02));
	const int places = r.host.places;
	REQUIRE(r.up(r.trackAt(0.25)));
	CHECK(!r.v.session()->scrubbing());
	r.frames_(2);
	CHECK(near(r.p.fraction(), 0.25, 0.05));    // and it plays on from there
	CHECK(r.p.engine->clock().playing());
	CHECK(r.host.places > places);
	CHECK(r.check().empty());
}

TEST(a_gesture_the_host_cancels_in_the_middle_of_a_scrub_does_not_leave_the_clock_paused) {
	Rig r;
	r.openAttached();
	r.v.session()->togglePlay();
	REQUIRE(r.down(r.trackAt(0.3)));
	r.move(r.trackAt(0.6));
	r.frame();
	r.v.pointerCancel();
	CHECK(!r.v.session()->scrubbing());
	r.frames_(3);
	CHECK(r.p.engine->clock().playing());
	CHECK(near(r.p.fraction(), 0.6, 0.05));
	CHECK(!r.up(r.trackAt(0.6)));  // nothing is held any more: the release is the game's
}

TEST(dragging_the_picture_pans_it_and_the_wheel_zooms_about_the_pointer) {
	Rig r;
	r.openAttached();
	r.frames_(5);
	const view::Camera before = r.camera();
	const Vec2 mid = r.c(Widget::Content);
	REQUIRE(r.down(mid));
	REQUIRE(r.move(Vec2{mid.x + 1, mid.y}));  // inside the dead zone: nothing yet
	CHECK(r.p.view->camera().mode() == view::CameraMode::FollowEdits);
	REQUIRE(r.move(Vec2{mid.x + 20, mid.y - 10}));
	REQUIRE(r.up(Vec2{mid.x + 20, mid.y - 10}));
	CHECK(r.p.view->camera().mode() == view::CameraMode::Free);
	const view::Camera panned = r.camera();
	CHECK(near(panned.center.x, before.center.x - 20.0 / before.zoom, 1e-6));
	CHECK(near(panned.center.y, before.center.y + 10.0 / before.zoom, 1e-6));
	// the wheel: zoom about the pointer, whatever is under it stays under it
	const Vec2 at{mid.x + 30, mid.y + 10};
	REQUIRE(r.v.scroll(at, 2.0));
	const view::Camera zoomed = r.camera();
	CHECK(zoomed.zoom > panned.zoom);
	const Vec2 m2 = r.v.contentRect().center();
	const auto levelAt = [&](const view::Camera& c) {
		return Vec2{c.center.x + (at.x - m2.x) / c.zoom, c.center.y + (at.y - m2.y) / c.zoom};
	};
	CHECK(near(levelAt(zoomed).x, levelAt(panned).x, 1e-6));
	CHECK(near(levelAt(zoomed).y, levelAt(panned).y, 1e-6));
	// outside the panel the wheel is the game's; over a button it is taken and does nothing
	CHECK(!r.v.scroll(Vec2{5, 5}, 1.0));
	CHECK(r.v.scroll(r.c(Widget::Play), 1.0));
	CHECK(near(r.camera().zoom, zoomed.zoom, 1e-12));
}

TEST(the_wheel_and_a_drag_over_the_picture_without_a_recording_are_taken_and_do_nothing) {
	Rig r;
	r.v.open();
	const Vec2 mid = r.c(Widget::Content);
	const view::Camera before = r.camera();
	CHECK(r.v.scroll(mid, 3.0));
	CHECK(r.down(mid));
	CHECK(r.move(Vec2{mid.x + 30, mid.y}));
	CHECK(r.up(Vec2{mid.x + 30, mid.y}));
	CHECK(!r.v.hasSession());
	CHECK(r.camera().center == before.center);
	CHECK(near(r.camera().zoom, before.zoom, 1e-12));
}

// ---- opening a recording

TEST(loading_shows_a_message_with_progress_and_hands_the_engine_over_once) {
	rp::Recorded rec = rp::record(ut::smallScript(31));
	Bare b;
	b.v.open();
	std::atomic<bool> release{false}, started{false};
	b.v.startLoading([&](replay::ScanControl& ctl) -> EngineResult {
		ctl.eventsTotal = 100;
		ctl.eventsDone = 25;
		started = true;
		while (!release.load()) std::this_thread::sleep_for(1ms);
		return replay::ReplayEngine::createFromFile(rec.reader, {}, &ctl);
	});
	CHECK(b.v.loading());
	REQUIRE(waitUntil(started));
	CHECK(b.v.pollLoading() == nullptr);  // not yet
	CHECK(b.v.loading());
	b.v.chrome(0.0);
	CHECK(b.v.overlay().kind == Overlay::Kind::Loading);
	CHECK(!b.v.overlay().text.empty());
	CHECK(near(b.v.overlay().progress, 0.25, 1e-9));
	release = true;
	std::unique_ptr<replay::ReplayEngine> e = waitForEngine(b.v);
	REQUIRE(e != nullptr);
	CHECK(!b.v.loading());
	CHECK(e->timeline().total() > 0);
	CHECK(b.v.pollLoading() == nullptr);  // once
	b.v.chrome(0.0);
	CHECK(b.v.overlay().kind == Overlay::Kind::None);
}

TEST(a_failed_opening_says_why_and_hands_over_nothing) {
	Bare b;
	b.v.open();
	b.v.startLoading([](replay::ScanControl&) -> EngineResult { return fail(ErrorCode::Io, "the file is gone"); });
	CHECK(waitForEngine(b.v) == nullptr);
	CHECK(!b.v.loading());
	b.v.chrome(0.0);
	CHECK(b.v.overlay().kind == Overlay::Kind::Error);
	CHECK(b.v.overlay().text.rfind("Could not open the recording", 0) == 0u);
	CHECK(b.v.overlay().text.find("the file is gone") != std::string::npos);
	CHECK(b.v.pollLoading() == nullptr);
	// a message of any length is cut to something that fits a small panel
	b.v.startLoading([](replay::ScanControl&) -> EngineResult { return fail(ErrorCode::Io, std::string(2000, 'x')); });
	CHECK(waitForEngine(b.v) == nullptr);
	b.v.chrome(0.0);
	CHECK(b.v.overlay().text.size() < 300u);
	// a job that throws is a failure too, not a crash
	b.v.startLoading([](replay::ScanControl&) -> EngineResult { throw std::runtime_error("boom"); });
	CHECK(waitForEngine(b.v) == nullptr);
	b.v.chrome(0.0);
	CHECK(b.v.overlay().kind == Overlay::Kind::Error);
	CHECK(b.v.overlay().text.find("boom") != std::string::npos);
}

TEST(a_new_opening_replaces_the_one_in_progress) {
	Bare b;
	b.v.open();
	std::atomic<bool> started{false}, stopped{false};
	b.v.startLoading(blockedJob(started, stopped));
	REQUIRE(waitUntil(started));
	rp::Recorded rec = rp::record(ut::smallScript(32));
	b.v.startLoading(openJob(rec));
	CHECK(stopped.load());  // the first was asked to stop and has
	std::unique_ptr<replay::ReplayEngine> e = waitForEngine(b.v);
	REQUIRE(e != nullptr);
	CHECK(e->timeline().total() > 0);
}

TEST(the_empty_and_error_messages_replace_each_other_and_a_new_opening_clears_them) {
	Bare b;
	b.v.open();
	b.v.showEmpty("Nothing has been recorded for this level yet");
	b.v.chrome(0.0);
	CHECK(b.v.overlay().kind == Overlay::Kind::Empty);
	CHECK_EQ(b.v.overlay().text, std::string("Nothing has been recorded for this level yet"));
	b.v.showError("Recording is turned off");
	b.v.chrome(0.0);
	CHECK(b.v.overlay().kind == Overlay::Kind::Error);
	CHECK_EQ(b.v.overlay().text, std::string("Recording is turned off"));
	b.v.showEmpty("again");
	b.v.chrome(0.0);
	CHECK(b.v.overlay().kind == Overlay::Kind::Empty);  // the newest message is the one that is shown
	CHECK_EQ(b.v.overlay().text, std::string("again"));
	// a new opening clears both, and loading outranks them
	std::atomic<bool> started{false}, stopped{false};
	b.v.startLoading(blockedJob(started, stopped));
	b.v.chrome(0.0);
	CHECK(b.v.overlay().kind == Overlay::Kind::Loading);
	REQUIRE(waitUntil(started));
	// saying something instead stops the opening
	b.v.showEmpty("No recording");
	CHECK(stopped.load());
	CHECK(!b.v.loading());
	b.v.chrome(0.0);
	CHECK(b.v.overlay().kind == Overlay::Kind::Empty);
	b.v.showError("");  // an empty text is no message: it clears what was shown
	b.v.chrome(0.0);
	CHECK(b.v.overlay().kind == Overlay::Kind::None);
}

TEST(attaching_a_recording_clears_the_messages_and_makes_the_picture_wanted) {
	Rig r;
	r.v.open();
	r.v.showError("something");
	r.v.chrome(r.now);
	CHECK(r.v.overlay().kind == Overlay::Kind::Error);
	CHECK(!r.v.pictureWanted());
	r.attach();
	r.v.chrome(r.now);
	CHECK(r.v.overlay().kind == Overlay::Kind::None);
	CHECK(r.v.pictureWanted());
	CHECK(r.v.hasSession());
}

TEST(a_viewer_that_is_destroyed_while_loading_stops_the_scan) {
	std::atomic<bool> started{false}, stopped{false};
	{
		Bare b;
		b.v.open();
		b.v.startLoading(blockedJob(started, stopped));
		REQUIRE(waitUntil(started));
	}
	CHECK(stopped.load());
}

TEST(detaching_in_the_middle_of_a_scrub_leaves_nothing_behind_and_the_release_is_still_the_panels) {
	Rig r;
	r.openAttached();
	r.v.session()->togglePlay();
	REQUIRE(r.down(r.trackAt(0.4)));
	CHECK(r.v.session()->scrubbing());
	r.v.detach();
	CHECK(!r.v.hasSession());
	CHECK(!r.v.ui().gestureActive());
	CHECK(!r.v.ui().hasCommands());
	CHECK(!r.v.pictureWanted());
	CHECK(r.up(r.trackAt(0.4)));  // the press was the panel's: so is the release, and it does nothing
	CHECK(!r.v.ui().hasCommands());
	r.frame();                    // the viewer is still usable
	CHECK(r.v.visible());
}

TEST(a_recording_that_arrives_in_the_middle_of_a_panel_drag_does_not_end_the_drag) {
	Rig r;
	r.v.open();
	const Rect start = r.v.frame();
	const Vec2 t = r.titleSpot();
	REQUIRE(r.down(t));
	REQUIRE(r.move(Vec2{t.x - 40, t.y - 20}));
	r.attach();  // the engine arrived
	CHECK(r.v.ui().gestureActive());
	REQUIRE(r.move(Vec2{t.x - 80, t.y - 40}));
	CHECK(r.up(Vec2{t.x - 80, t.y - 40}));
	CHECK(near(r.v.frame().x0, start.x0 - 80));
	CHECK(near(r.v.frame().y0, start.y0 - 40));
}

TEST(a_recording_that_arrives_in_the_middle_of_a_scrub_or_a_pan_ends_that_gesture) {
	Rig r;
	r.v.open();
	REQUIRE(r.down(r.trackAt(0.4)));  // the time line is there, though without a recording it does nothing
	CHECK(r.v.ui().scrubbing());
	r.attach();
	CHECK(!r.v.ui().gestureActive());
	CHECK(!r.v.session()->scrubbing());
	CHECK(r.up(r.trackAt(0.4)));
	const Vec2 mid = r.c(Widget::Content);
	REQUIRE(r.down(mid));
	REQUIRE(r.move(Vec2{mid.x + 30, mid.y}));
	r.attach();
	CHECK(!r.v.ui().gestureActive());
	CHECK(r.up(mid));
}

// A viewer on a recording whose disk can be made to fail.
struct FlakyViewer {
	ut::FlakyRig f;
	ut::FakeHost host;
	Viewer v;
	double now = 50000.0, clk = 0.0;

	explicit FlakyViewer(sim::Script sc) : f(std::move(sc)), v(host) {
		v.setScreen(Size{kScreenW, kScreenH});
		v.open();
		v.attach(*f.p.view, [this] { return clk; });
	}
	// A frame in two halves, as the layer does it: the seek sees the disk as it is, the tick sees it as `tickFails` says.
	void frameWith(bool tickFails) {
		now += 16.0;
		v.beforeFrame(now);
		f.failing(tickFails);
		f.p.last = f.p.view->frame(view::FrameInput{16.0, now, f.p.vp});
		v.afterFrame(f.p.last);
	}
	Overlay overlay() {
		v.chrome(now);
		return v.overlay();
	}
};

TEST(a_seek_that_fails_is_told_and_outranks_the_empty_message_but_not_a_replay_that_stopped_or_an_error_or_loading) {
	// a seek that fails on a replay that is otherwise fine
	{
		FlakyViewer x(ut::smallScript(40, 2, 200));
		x.frameWith(false);  // the first picture is built while the disk works
		x.v.showEmpty("Nothing recorded");
		CHECK(x.overlay().kind == Overlay::Kind::Empty);
		x.f.failing(true);
		x.v.action(Action::GoToEnd);
		x.frameWith(false);
		CHECK(!x.v.session()->failed());
		CHECK(x.overlay().kind == Overlay::Kind::Error);
		CHECK(x.overlay().text.rfind("Could not jump there", 0) == 0u);
		// a seek that works again takes the message away, and the empty one is what is left
		x.v.action(Action::GoToStart);
		x.frameWith(false);
		CHECK(x.overlay().kind == Overlay::Kind::Empty);
	}
	// a replay that stopped outranks the seek failure it came with, an error the host reports outranks that, loading outranks all
	{
		FlakyViewer x(ut::smallScript(41, 2, 200));
		x.f.failing(true);
		x.v.action(Action::GoToEnd);
		x.frameWith(true);  // the seek fails and so does the very first tick
		CHECK(x.v.session()->failed());
		CHECK(!x.v.session()->seekFailure().empty());
		x.v.showEmpty("Nothing recorded");
		CHECK(x.overlay().text.rfind("The replay stopped", 0) == 0u);
		x.v.showError("Something else");
		CHECK_EQ(x.overlay().text, std::string("Something else"));
		std::atomic<bool> started{false}, stopped{false};
		x.v.startLoading(blockedJob(started, stopped));
		CHECK(x.overlay().kind == Overlay::Kind::Loading);
		REQUIRE(waitUntil(started));
		x.v.showEmpty("");
		CHECK(stopped.load());
		// the replay stays stopped for this session; a new session (the host reopened the recording) starts clean
		CHECK(x.overlay().text.rfind("The replay stopped", 0) == 0u);
		x.v.detach();
		x.f.failing(false);
		x.v.attach(*x.f.p.view, [&x] { return x.clk; });
		CHECK(x.overlay().kind == Overlay::Kind::None);
	}
}

TEST(collapsing_with_the_hotkey_in_the_middle_of_a_scrub_ends_the_scrub) {
	Rig r;
	r.openAttached();
	r.v.session()->togglePlay();
	REQUIRE(r.down(r.trackAt(0.4)));
	CHECK(r.v.session()->scrubbing());
	CHECK(r.v.action(Action::ToggleCollapse));
	CHECK(r.v.collapsed());
	CHECK(!r.v.session()->scrubbing());
	CHECK(!r.v.ui().hasCommands());
	r.frames_(3);
	CHECK(r.p.engine->clock().playing());
	CHECK(r.up(r.trackAt(0.4)));  // the release is still the panel's
	CHECK(!r.v.ui().hasCommands());
}

// ---- what the chrome shows

TEST(the_chrome_is_empty_while_hidden_and_complete_while_shown) {
	Rig r;
	r.openAttached();
	{
		const Chrome& ch = r.v.chrome(r.now);
		CHECK(!ch.statics().empty());
		CHECK(!ch.dynamics().empty());
	}
	r.v.close();
	CHECK(r.v.chrome(r.now).statics().empty());
	CHECK(r.v.chrome(r.now).dynamics().empty());
	r.v.open();
	CHECK(!r.v.chrome(r.now).statics().empty());
}

TEST(an_unchanged_viewer_is_not_redrawn) {
	Rig r;
	r.openAttached();
	r.v.setTitle("A level");
	r.v.chrome(r.now);
	const std::uint64_t s = r.v.chrome(r.now).staticRevision();
	const std::uint64_t d = r.v.chrome(r.now).dynamicRevision();
	for (int i = 0; i < 5; ++i) r.v.chrome(r.now);
	CHECK_EQ(r.v.chrome(r.now).staticRevision(), s);
	CHECK_EQ(r.v.chrome(r.now).dynamicRevision(), d);
}

TEST(the_title_the_recording_state_and_the_bookmark_flag_reach_the_drawing) {
	Rig r;
	r.openAttached();
	REQUIRE(!r.v.ui().layout().recCompact);
	r.v.setTitle("My level - 3 sessions");
	CHECK(hasText(r.v.chrome(r.now).statics(), "My level"));
	RecStatus rs;
	rs.state = RecStatus::State::Active;
	rs.sessionMs = 65'000;
	r.v.setRecStatus(rs);
	CHECK(hasText(r.v.chrome(r.now).dynamics(), "REC 1:05"));
	rs.state = RecStatus::State::Paused;
	r.v.setRecStatus(rs);
	CHECK(hasText(r.v.chrome(r.now).dynamics(), "PAUSED"));
	rs.state = RecStatus::State::Stopped;
	r.v.setRecStatus(rs);
	CHECK(hasText(r.v.chrome(r.now).dynamics(), "REC OFF"));
	rs.state = RecStatus::State::NoSession;
	r.v.setRecStatus(rs);
	CHECK(hasText(r.v.chrome(r.now).dynamics(), "NOT REC"));
	// the bookmark flag changes how the button is drawn, and only when it changes
	r.v.setCanBookmark(false);
	const std::uint64_t rev = r.v.chrome(r.now).staticRevision();
	r.v.setCanBookmark(true);
	const std::uint64_t rev2 = r.v.chrome(r.now).staticRevision();
	CHECK(rev2 > rev);
	r.v.setCanBookmark(true);
	CHECK_EQ(r.v.chrome(r.now).staticRevision(), rev2);
}

TEST(the_transport_the_chrome_shows_is_the_sessions) {
	Rig r;
	r.openAttached();
	r.v.chrome(r.now);
	CHECK(!r.v.chromeInput().transport.playing);
	CHECK(r.v.chromeInput().hasSession);
	r.v.action(Action::PlayPause);
	r.v.chrome(r.now);
	CHECK(r.v.chromeInput().transport.playing);
	r.frames_(30);
	r.v.chrome(r.now);
	CHECK(r.v.chromeInput().transport.fraction > 0.0);
	r.v.action(Action::SpeedUp);
	r.v.chrome(r.now);
	CHECK(near(r.v.chromeInput().transport.speed, 2.0));
	r.v.detach();
	r.v.chrome(r.now);
	CHECK(!r.v.chromeInput().hasSession);
	CHECK(!r.v.chromeInput().transport.playing);
}

TEST(tooltips_follow_the_pointer_over_buttons_and_the_time_line_and_are_off_elsewhere) {
	Rig r;
	r.openAttached();
	r.v.pointerMove(r.c(Widget::Play), r.now);
	r.v.chrome(r.now);
	CHECK(!r.v.chromeInput().tooltip.empty());
	CHECK_EQ(r.v.chromeInput().tooltip, widgetTip(Widget::Play, r.v.chromeInput()));
	CHECK(r.v.chromeInput().tooltipAt == r.c(Widget::Play));
	// over the time line: what is at that place
	const Vec2 on = r.trackAt(0.5);
	r.v.pointerMove(on, r.now);
	r.v.chrome(r.now);
	const double x = on.x - r.v.ui().layout().track.x0;
	CHECK(!r.v.chromeInput().tooltip.empty());
	CHECK_EQ(r.v.chromeInput().tooltip, hoverText(r.v.scrubber(), r.p.engine->warp(), x));
	// elsewhere on the panel there is nothing to say, and outside it nothing either
	r.v.pointerMove(r.c(Widget::Content), r.now);
	r.v.chrome(r.now);
	CHECK(r.v.chromeInput().tooltip.empty());
	r.v.pointerMove(Vec2{5, 5}, r.now);
	r.v.chrome(r.now);
	CHECK(r.v.chromeInput().tooltip.empty());
	// while scrubbing it is the position, even when the pointer has left the bar
	REQUIRE(r.down(r.trackAt(0.3)));
	const Vec2 away{r.trackAt(0.4).x, r.trackAt(0.4).y + 40.0};
	REQUIRE(r.move(away));
	r.v.chrome(r.now);
	CHECK(!r.v.chromeInput().tooltip.empty());
	CHECK_EQ(r.v.chromeInput().tooltip, hoverText(r.v.scrubber(), r.p.engine->warp(), away.x - r.v.ui().layout().track.x0));
	REQUIRE(r.up(away));
	// while panning there is nothing to explain
	const Vec2 mid = r.c(Widget::Content);
	REQUIRE(r.down(mid));
	REQUIRE(r.move(Vec2{mid.x + 30, mid.y}));
	r.v.chrome(r.now);
	CHECK(r.v.chromeInput().tooltip.empty());
	REQUIRE(r.up(Vec2{mid.x + 30, mid.y}));
	// a button that is held down has no tip any more (the player has made up their mind), and has it again when let go
	REQUIRE(r.down(r.c(Widget::Play)));
	r.v.chrome(r.now);
	CHECK(r.v.chromeInput().tooltip.empty());
	REQUIRE(r.up(r.c(Widget::Play)));
	r.v.chrome(r.now);
	CHECK(!r.v.chromeInput().tooltip.empty());
}

TEST(the_time_line_is_built_when_a_recording_is_attached_and_rebuilt_when_the_panel_is_resized) {
	Rig r;
	r.v.open();
	r.v.chrome(r.now);
	CHECK(r.v.chromeInput().scrubber == nullptr);  // no recording: no time line
	r.attach();
	r.v.chrome(r.now);
	REQUIRE(r.v.chromeInput().scrubber != nullptr);
	CHECK(!r.v.scrubber().empty());
	const double w0 = r.v.scrubber().width;
	CHECK(near(w0, r.v.ui().layout().track.width()));
	const std::uint64_t rev1 = r.v.chromeInput().scrubberRevision;
	r.v.chrome(r.now);
	CHECK_EQ(r.v.chromeInput().scrubberRevision, rev1);  // nothing changed
	// the panel gets wider: the model is built again for the new track
	const Vec2 g = r.v.ui().layout().gripRect(Grip::SW).center();
	REQUIRE(r.down(g));
	REQUIRE(r.move(Vec2{g.x - 50, g.y - 30}));
	REQUIRE(r.up(Vec2{g.x - 50, g.y - 30}));
	r.v.chrome(r.now);
	CHECK(r.v.scrubber().width > w0 + 40.0);
	CHECK(r.v.chromeInput().scrubberRevision > rev1);
	// collapsed: no time line at all; expanded: it is back
	REQUIRE(r.clickOn(Widget::Collapse));
	r.v.chrome(r.now);
	CHECK(r.v.chromeInput().scrubber == nullptr);
	REQUIRE(r.clickOn(Widget::Collapse));
	r.v.chrome(r.now);
	CHECK(r.v.chromeInput().scrubber != nullptr);
	r.v.detach();
	r.v.chrome(r.now);
	CHECK(r.v.chromeInput().scrubber == nullptr);
}

// ---- the whole chain at random

constexpr double kEps = 1e-6;
bool within(const Rect& r, const Rect& f) { return r.x0 >= f.x0 - kEps && r.y0 >= f.y0 - kEps && r.x1 <= f.x1 + kEps && r.y1 <= f.y1 + kEps; }
bool within(Vec2 p, const Rect& f) { return p.x >= f.x0 - kEps && p.x <= f.x1 + kEps && p.y >= f.y0 - kEps && p.y <= f.y1 + kEps; }

bool finiteOp(const DrawOp& o) {
	if (!std::isfinite(o.box.x0) || !std::isfinite(o.box.y0) || !std::isfinite(o.box.x1) || !std::isfinite(o.box.y1)) return false;
	for (std::uint8_t i = 0; i < o.n; ++i)
		if (!std::isfinite(o.p[i].x) || !std::isfinite(o.p[i].y)) return false;
	return std::isfinite(o.width) && std::isfinite(o.radius) && std::isfinite(o.size);
}

// "" when every operation is well formed and inside the frame
std::string badOps(const DrawList& l, const Rect& frame) {
	for (const DrawOp& o : l) {
		if (!finiteOp(o)) return "an operation that is not finite";
		switch (o.kind) {
			case DrawOp::Kind::Rect:
				if (!within(o.box, frame)) return "a rectangle outside the panel";
				if (!(o.box.width() > 0.0 && o.box.height() > 0.0)) return "an empty rectangle";
				break;
			case DrawOp::Kind::Poly:
				if (o.n < 3 || o.n > 8) return "a polygon with a wrong number of vertices";
				for (std::uint8_t i = 0; i < o.n; ++i)
					if (!within(o.p[i], frame)) return "a vertex outside the panel";
				break;
			case DrawOp::Kind::Line:
				if (o.n != 2 || !within(o.p[0], frame) || !within(o.p[1], frame)) return "a line outside the panel";
				break;
			case DrawOp::Kind::Dot:
				if (!within(o.p[0], frame)) return "a dot outside the panel";
				break;
			case DrawOp::Kind::Text:
				if (o.text.empty()) return "an empty text";
				if (!within(o.box, frame)) return "a text outside the panel";
				if (!(o.box.width() > 0.0 && o.box.height() > 0.0)) return "a text box without area";
				break;
		}
	}
	return {};
}

struct Mirror {
	Mode mode = Mode::Hidden;
	bool collapsed = false, picture = false;
	bool operator==(const Mirror&) const = default;
};

TEST(random_input_frames_loading_and_hotkeys_keep_the_viewer_consistent) {
	const int runs = vt::runs(16);
	for (int run = 0; run < runs; ++run) {
		if (vt::onlySeed() >= 0 && vt::onlySeed() != run) continue;
		Rng rng(7000u + static_cast<std::uint64_t>(run));
		const std::string tag = " (run " + std::to_string(run) + ")";
		bool reported = false;
		const auto bad = [&](const std::string& what, int step) {
			if (reported) return;  // the first thing that went wrong is the one to look at
			reported = true;
			th::report(__FILE__, __LINE__, what + ", step " + std::to_string(step) + tag);
		};
		sim::Script script = ut::withBookmarks(ut::smallScript(900 + static_cast<std::uint64_t>(run), static_cast<std::uint32_t>(1 + rng.below(3)),
			static_cast<std::uint32_t>(40 + rng.below(160))), static_cast<std::size_t>(rng.below(5)));
		rp::Recorded loadRec = rp::record(script);  // what the loader's jobs read, from the worker thread only
		Rig r(std::move(script));
		r.seekCostMs = rng.chance(0.5) ? 0.0 : static_cast<double>(rng.range(1, 40));
		r.v.setScreen(Size{static_cast<double>(rng.range(260, 1400)), static_cast<double>(rng.range(180, 800))});

		// what a host that knows only what it was told believes
		Mirror mirror;
		int step = 0;
		r.host.onState = [&] {
			const Mirror now{r.v.mode(), r.v.collapsed(), r.v.pictureWanted()};
			if (now == mirror) bad("the host was told the same thing twice", step);
			mirror = now;
		};
		r.host.onWindow = [&](bool on) {
			if (rng.chance(0.8)) r.v.setMode(on ? Mode::Window : Mode::Pip);
		};

		const auto unit = [&] { return static_cast<double>(rng.below(10001)) / 10000.0; };
		const auto pick = [&]() -> Vec2 {
			const Layout& L = r.v.ui().layout();
			switch (rng.below(6)) {
				case 0: {  // the middle of a widget
					std::vector<Widget> vis;
					for (int i = 1; i < kWidgetCount; ++i)
						if (L.items[i].visible) vis.push_back(static_cast<Widget>(i));
					if (!vis.empty()) return L.rect(vis[rng.below(vis.size())]).center();
					break;
				}
				case 1:  // on the time line
					if (!L.track.isEmpty()) return Vec2{L.track.x0 + L.track.width() * unit(), L.track.center().y};
					break;
				case 2:  // at the edge of the panel, where the grips are
					if (!L.frame.isEmpty()) {
						const double dx = rng.chance(0.5) ? 1.0 : -1.0, dy = rng.chance(0.5) ? 1.0 : -1.0;
						return Vec2{(dx > 0 ? L.frame.x1 : L.frame.x0) - dx * 2.0 * unit(), (dy > 0 ? L.frame.y1 : L.frame.y0) - dy * 2.0 * unit()};
					}
					break;
				default: break;
			}
			const Size sc = r.v.ui().panel().screen();
			return Vec2{unit() * (sc.w + 10.0) - 5.0, unit() * (sc.h + 10.0) - 5.0};
		};
		const auto makeJob = [&]() -> AsyncOpen::Job {
			switch (rng.below(4)) {
				case 0: return openJob(loadRec);
				case 1: return [](replay::ScanControl&) -> EngineResult { return fail(ErrorCode::Io, "no such file"); };
				case 2:
					return [](replay::ScanControl& ctl) -> EngineResult {
						while (!ctl.cancel.load()) std::this_thread::sleep_for(1ms);
						return fail(ErrorCode::Io, "cancelled");
					};
				default: return [](replay::ScanControl&) -> EngineResult { throw std::runtime_error("boom"); };
			}
		};
		const std::array<Mode, 4> modes = {Mode::Hidden, Mode::Pip, Mode::Fullscreen, Mode::Window};

		bool down = false, pressTaken = false, cancelled = false;
		const int steps = 500;
		for (step = 0; step < steps && !reported; ++step) {
			const int before = r.host.calls();
			const ViewerSession* sessionBefore = r.v.session();
			const std::uint64_t seeksBefore = sessionBefore ? r.v.session()->seeks() : 0;
			bool framed = false;
			const int what = static_cast<int>(rng.below(100));
			if (what < 10) {
				if (!down) {
					const Vec2 p = pick();
					const bool expect = r.v.visible() && r.v.ui().layout().frame.contains(p);
					pressTaken = r.down(p);
					if (pressTaken != expect) bad(expect ? "a press on the panel was not taken" : "a press off the panel was taken", step);
					down = true;
					cancelled = false;
				}
			} else if (what < 25) {
				r.move(pick());
			} else if (what < 35) {
				if (down) {
					const bool taken = r.up(pick());
					const bool expect = pressTaken && !cancelled;
					if (taken != expect) bad(expect ? "the release of a press the panel took was not taken" : "the release of a press the panel did not take was taken", step);
					down = false;
				}
			} else if (what < 40) {
				double notches = static_cast<double>(rng.range(-5, 5));
				if (rng.chance(0.05)) notches = std::numeric_limits<double>::quiet_NaN();
				if (rng.chance(0.03)) notches = std::numeric_limits<double>::infinity();
				r.v.scroll(pick(), notches);
			} else if (what < 47) {
				Action a = static_cast<Action>(rng.below(static_cast<std::uint64_t>(Action::Count)));
				if (a == Action::TogglePanel && rng.chance(0.7)) a = Action::PlayPause;
				r.v.action(a);
			} else if (what < 49) {
				r.v.escape();
			} else if (what < 53) {
				r.v.setMode(modes[rng.below(modes.size())]);
			} else if (what < 55) {
				if (rng.chance(0.5)) r.v.open();
				else r.v.close();
			} else if (what < 57) {
				r.v.setScreen(Size{static_cast<double>(rng.range(160, 1500)), static_cast<double>(rng.range(120, 900))});
			} else if (what < 61) {
				if (r.v.hasSession()) r.v.detach();
				else r.attach();
			} else if (what < 62) {
				r.v.pointerCancel();
				if (down) {
					cancelled = true;
					if (rng.chance(0.5)) down = false;  // the host never gets the release
				}
				if (rng.chance(0.5)) r.v.otherButton(rng.chance(0.5));
			} else if (what < 65) {
				switch (rng.below(4)) {
					case 0: r.v.setTitle(std::string(rng.below(60), 'T')); break;
					case 1: {
						RecStatus rs;
						rs.state = static_cast<RecStatus::State>(rng.below(4));
						rs.sessionMs = rng.below(100'000'000);
						rs.writerHealthy = rng.chance(0.8);
						r.v.setRecStatus(rs);
						break;
					}
					case 2: r.v.setCanBookmark(rng.chance(0.5)); break;
					default: r.v.setWindowButton(rng.chance(0.5)); break;
				}
			} else if (what < 68) {
				r.v.startLoading(makeJob());
			} else if (what < 70) {
				const std::string text(rng.below(300), 'm');
				if (rng.chance(0.5)) r.v.showEmpty(text);
				else r.v.showError(text);
			} else if (what < 71) {
				if (rng.chance(0.6)) {
					const Rect at = r.v.frame();
					if (!r.v.restorePlace(r.v.savePlace())) bad("the place that was just saved was refused", step);
					const Rect now = r.v.frame();  // the place is saved to a tenth of a point
					if (r.v.visible() && !(near(now.x0, at.x0, 0.1) && near(now.y0, at.y0, 0.1) && near(now.x1, at.x1, 0.1) && near(now.y1, at.y1, 0.1))) bad("restoring the saved place moved the panel", step);
					if (!r.v.visible() && !(now == at)) bad("restoring the saved place showed something while hidden", step);
				} else {
					r.v.restorePlace(rng.chance(0.5) ? "pip=1,2,3" : "pip=10,10,200,150;c=1");
				}
			} else {
				framed = true;
				r.frame(static_cast<double>(rng.range(1, 250)));
				if (r.p.last.engineFailed) bad("the engine failed on a recording that is fine", step);
				if (r.v.loading()) {
					if (std::unique_ptr<replay::ReplayEngine> e = r.v.pollLoading()) {
						e.reset();  // the host would build a layer around it
						if (rng.chance(0.7)) r.attach();
					}
				}
			}

			// ---- what must hold after every input
			const Size screen = r.v.ui().panel().screen();
			if (r.v.visible()) {
				const Rect f = r.v.frame();
				if (!(f.x1 > f.x0 && f.y1 > f.y0)) bad("a panel without area", step);
				if (!insideScreen(f, screen)) bad("the panel left the screen", step);
				if ((r.v.mode() == Mode::Fullscreen || r.v.mode() == Mode::Window) && !(f == (Rect{0, 0, screen.w, screen.h}))) bad("a full-screen panel that is not the screen", step);
			} else if (r.v.pictureWanted()) {
				bad("a picture wanted while the viewer is hidden", step);
			}
			if (!(Mirror{r.v.mode(), r.v.collapsed(), r.v.pictureWanted()} == mirror)) bad("the host's idea of the viewer is out of date", step);
			if (r.v.ui().hasCommands()) bad("commands left undrained", step);
			if (r.v.session() && r.v.session()->scrubbing() != r.v.ui().scrubbing()) bad("the scrub of the session and of the pointer are out of step", step);
			if (framed && sessionBefore && r.v.session() == sessionBefore && r.v.session()->seeks() > seeksBefore + 1) bad("more than one seek in a frame", step);
			if (r.host.calls() - before > 8) bad("one input made " + std::to_string(r.host.calls() - before) + " calls to the host", step);
			if (framed || rng.chance(0.15)) {
				const Chrome& ch = r.v.chrome(r.now);
				if (!r.v.visible()) {
					if (!ch.statics().empty() || !ch.dynamics().empty()) bad("drawing while hidden", step);
				} else {
					const std::string why = badOps(ch.statics(), r.v.frame()) + badOps(ch.dynamics(), r.v.frame());
					if (!why.empty()) bad(why, step);
				}
			}
		}

		// the stream ends: nothing is held, nothing is left open, and the picture is what the engine says
		r.v.pointerCancel();
		r.v.showEmpty("end");  // stops an opening that is still going
		if (r.v.session() && r.v.session()->scrubbing()) bad("a scrub was left open", step);
		if (!reported) {
			r.p.engine->clock().pause();
			if (!r.settle()) bad("the picture did not settle", step);
			const std::string why = r.check();
			if (!why.empty()) bad("the picture is wrong: " + why, step);
		}
	}
	++th::checks();
}

} // namespace

// ---- the settings and the Skip AFK buttons ----

TEST(the_settings_and_afk_buttons_reach_the_host_only_when_the_config_offers_them) {
	{
		Rig r;  // the default configuration offers neither
		r.openAttached();
		CHECK(!r.v.ui().layout().visible(Widget::Settings));
		CHECK(!r.v.ui().layout().visible(Widget::SkipAfk));
	}
	ViewerConfig cfg;
	cfg.ui.settingsButton = true;
	cfg.ui.skipAfkButton = true;
	Rig r(ut::smallScript(1), cfg);
	r.openAttached();
	REQUIRE(r.v.ui().layout().visible(Widget::Settings));
	REQUIRE(r.v.ui().layout().visible(Widget::SkipAfk));
	CHECK(r.clickOn(Widget::Settings));
	CHECK_EQ(r.host.settingsOpened, 1);
	REQUIRE(r.v.session() != nullptr);
	CHECK(r.v.session()->skipIdle());  // the default is on
	CHECK(r.clickOn(Widget::SkipAfk));
	REQUIRE_EQ(r.host.skipAfk.size(), 1u);
	CHECK(!r.host.skipAfk[0]);         // one press: off, and the host is told so it can keep the choice
	CHECK(!r.v.session()->skipIdle());
	CHECK(r.clickOn(Widget::SkipAfk));
	REQUIRE_EQ(r.host.skipAfk.size(), 2u);
	CHECK(r.host.skipAfk[1]);
	CHECK(r.v.session()->skipIdle());
	REQUIRE(!r.host.notices.empty());  // the player is told what the press did
	CHECK(r.host.notices.back().find("Skip AFK on") != std::string::npos);
	// the settings button works without a recording too (it is the mod's, not the recording's)
	Bare b(cfg);
	b.v.open();
	b.v.pointerDown(b.v.ui().layout().rect(Widget::Settings).center(), 1.0);
	b.v.pointerUp(b.v.ui().layout().rect(Widget::Settings).center(), 2.0);
	CHECK_EQ(b.host.settingsOpened, 1);
}
