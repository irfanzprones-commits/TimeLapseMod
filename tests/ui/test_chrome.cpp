// Phase 6 tests: what the viewer looks like, as a list of drawing operations (Chrome), and when that list has to be redrawn.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>
#include "core/replay/timeline.hpp"
#include "core/replay/warp.hpp"
#include "core/ui/chrome.hpp"
#include "core/ui/format.hpp"
#include "harness.hpp"
#include "rng.hpp"

using namespace ltl;
using namespace ltl::ui;

namespace {

constexpr double kEps = 1e-6;

bool within(const Rect& r, const Rect& f) { return r.x0 >= f.x0 - kEps && r.y0 >= f.y0 - kEps && r.x1 <= f.x1 + kEps && r.y1 <= f.y1 + kEps; }
bool within(Vec2 p, const Rect& f) { return p.x >= f.x0 - kEps && p.x <= f.x1 + kEps && p.y >= f.y0 - kEps && p.y <= f.y1 + kEps; }

// A timeline built by hand: sessions of the given lengths end to end, bookmarks at the given recording times, a density profile.
replay::Timeline handTimeline(std::vector<std::uint64_t> sessionLengths, std::vector<std::uint64_t> bookmarkTimes, std::vector<std::uint16_t> density) {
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

struct Rig {
	ChromeInput in;
	Chrome ch;
	ScrubberModel model;
	PanelConfig cfg;
	bool windowButton = true;

	explicit Rig(Mode mode = Mode::Pip, bool collapsed = false, Size screen = Size{800, 450}) {
		PanelModel p;
		p.setScreen(screen);
		p.setMode(mode);
		p.setCollapsed(collapsed);
		setup(p, true);
	}
	explicit Rig(const PanelModel& p, bool window = true) { setup(p, window); }

	void setup(const PanelModel& p, bool window) {
		cfg = p.config();
		windowButton = window;
		in.layout = computeLayout(p.frame(), cfg, LayoutOptions{p.mode(), p.collapsed(), windowButton});
		in.mode = p.mode();
		in.collapsed = p.collapsed();
		in.title = "My level";
		in.hasSession = true;
		in.canBookmark = true;
		in.rec.kind = RecView::Kind::Recording;
		in.rec.dotOn = true;
		in.rec.text = "REC 0:07";
		in.transport.totalMs = 120'000;
		in.transport.positionMs = 7000;
		in.transport.fraction = 7.0 / 120.0;
		in.transport.speed = 1.0;
	}
	// The recording is being written: the layout has the LIVE button (in place of fit and reload), in this state.
	void live(LiveState state, std::uint64_t behindMs = 0) {
		in.layout = computeLayout(in.layout.frame, cfg, LayoutOptions{in.mode, in.collapsed, windowButton, true});
		in.transport.live = state;
		in.transport.liveBehindMs = behindMs;
	}
	// A time line model for the track the layout has: `sessions`/`bookmarks`/`density` as in handTimeline().
	void withModel(std::vector<std::uint64_t> sessions, std::vector<std::uint64_t> bookmarks, std::vector<std::uint16_t> density) {
		const replay::Timeline tl = handTimeline(std::move(sessions), std::move(bookmarks), std::move(density));
		model = buildScrubber(tl, plainWarp(tl), in.layout.track.isEmpty() ? 0.0 : in.layout.track.width());
		in.scrubber = &model;
		++in.scrubberRevision;
	}
	Chrome::Changed update() { return ch.update(in); }
};

// the first Rect op with exactly this box
const DrawOp* rectAt(const DrawList& l, const Rect& r) {
	for (const DrawOp& o : l)
		if (o.kind == DrawOp::Kind::Rect && o.box == r) return &o;
	return nullptr;
}

Rgba fillOf(const DrawList& l, const Rect& r) {
	const DrawOp* o = rectAt(l, r);
	REQUIRE(o != nullptr);
	return o->fill;
}

bool containedIn(const DrawOp& o, const Rect& r) {
	switch (o.kind) {
		case DrawOp::Kind::Rect: case DrawOp::Kind::Text: return within(o.box, r);
		case DrawOp::Kind::Poly: case DrawOp::Kind::Line: {
			bool in = o.n > 0;
			for (std::uint8_t i = 0; i < o.n; ++i) in = in && within(o.p[i], r);
			return in;
		}
		case DrawOp::Kind::Dot: return within(o.p[0], r);
	}
	return false;
}

bool touches(const DrawOp& o, const Rect& r) {
	switch (o.kind) {
		case DrawOp::Kind::Rect: case DrawOp::Kind::Text: return o.box.intersects(r);
		case DrawOp::Kind::Poly: case DrawOp::Kind::Line: {
			for (std::uint8_t i = 0; i < o.n; ++i)
				if (within(o.p[i], r)) return true;
			return false;
		}
		case DrawOp::Kind::Dot: return within(o.p[0], r);
	}
	return false;
}

// the ops that lie inside `r` without being `r` itself (a Rect with exactly that box)
std::vector<const DrawOp*> opsInside(const DrawList& l, const Rect& r) {
	std::vector<const DrawOp*> v;
	for (const DrawOp& o : l) {
		if (o.kind == DrawOp::Kind::Rect && o.box == r) continue;
		if (containedIn(o, r)) v.push_back(&o);
	}
	return v;
}

int countKind(const std::vector<const DrawOp*>& v, DrawOp::Kind k) {
	int n = 0;
	for (const DrawOp* o : v) n += o->kind == k ? 1 : 0;
	return n;
}

const DrawOp* textIn(const DrawList& l, const Rect& r) {
	for (const DrawOp& o : l)
		if (o.kind == DrawOp::Kind::Text && within(o.box, r)) return &o;
	return nullptr;
}

const DrawOp* findText(const DrawList& l, const std::string& s) {
	for (const DrawOp& o : l)
		if (o.kind == DrawOp::Kind::Text && o.text == s) return &o;
	return nullptr;
}

const DrawOp* lineOfWidth(const DrawList& l, double w) {
	for (const DrawOp& o : l)
		if (o.kind == DrawOp::Kind::Line && o.width == w) return &o;
	return nullptr;
}

bool finite(const DrawOp& o) {
	if (!std::isfinite(o.box.x0) || !std::isfinite(o.box.y0) || !std::isfinite(o.box.x1) || !std::isfinite(o.box.y1)) return false;
	for (std::uint8_t i = 0; i < o.n; ++i)
		if (!std::isfinite(o.p[i].x) || !std::isfinite(o.p[i].y)) return false;
	return std::isfinite(o.width) && std::isfinite(o.radius) && std::isfinite(o.size);
}

// "" when every operation is well formed and inside the frame
std::string validate(const DrawList& l, const Rect& frame) {
	for (const DrawOp& o : l) {
		if (o.kind == DrawOp::Kind::Rect || o.kind == DrawOp::Kind::Text) {
			if (!finite(o)) return "a box that is not finite";
		}
		switch (o.kind) {
			case DrawOp::Kind::Rect:
				if (!within(o.box, frame)) return "a rectangle outside the frame";
				if (!(o.box.width() > 0.0 && o.box.height() > 0.0)) return "an empty rectangle";
				break;
			case DrawOp::Kind::Poly:
				if (o.n < 3 || o.n > 8) return "a polygon with " + std::to_string(o.n) + " vertices";
				if (!finite(o)) return "a vertex that is not finite";
				for (std::uint8_t i = 0; i < o.n; ++i)
					if (!within(o.p[i], frame)) return "a vertex outside the frame";
				break;
			case DrawOp::Kind::Line:
				if (o.n != 2) return "a line without two ends";
				if (!finite(o)) return "a line end that is not finite";
				if (!within(o.p[0], frame) || !within(o.p[1], frame)) return "a line end outside the frame";
				if (!(o.width > 0.0)) return "a line without width";
				break;
			case DrawOp::Kind::Dot:
				if (!finite(o)) return "a dot that is not finite";
				if (!within(o.p[0], frame)) return "a dot outside the frame";
				if (!(o.radius > 0.0)) return "a dot without radius";
				break;
			case DrawOp::Kind::Text:
				if (o.text.empty()) return "an empty text";
				if (!(o.size > 0.0)) return "a text without size";
				if (o.size < 4.0 - kEps || o.size > 8.0 + kEps) return "a text size out of range";   // never unreadably small, never taller than the bars
				if (!within(o.box, frame)) return "a text box outside the frame";
				if (!(o.box.width() > 0.0 && o.box.height() > 0.0)) return "a text box without area";
				break;
		}
	}
	return {};
}

const Widget kButtons[] = {Widget::Collapse, Widget::Fullscreen, Widget::Window, Widget::Close, Widget::Play, Widget::Slower,
	Widget::Speed, Widget::Faster, Widget::Fit, Widget::Camera, Widget::Bookmark, Widget::Reload};

// the same with the LIVE button instead of fit and reload
const Widget kLiveButtons[] = {Widget::Collapse, Widget::Fullscreen, Widget::Window, Widget::Close, Widget::Play, Widget::Slower,
	Widget::Speed, Widget::Faster, Widget::Live, Widget::Camera, Widget::Bookmark};

const LiveState kLiveStates[] = {LiveState::Off, LiveState::Following, LiveState::CatchingUp, LiveState::Detached};

// "red" and "amber" as the eye sees them, not as one particular number: the badge may be restyled, its meaning may not
bool reddish(Rgba c) { return c.r > c.g + 80 && c.r > c.b + 80 && std::abs(static_cast<int>(c.g) - static_cast<int>(c.b)) < 30; }
bool amberish(Rgba c) { return c.r > c.b + 120 && c.g > c.b + 60 && c.g < c.r; }
bool bluish(Rgba c) { return c.b > c.r + 80 && c.b > c.g + 40; }
int luminance(Rgba c) { return static_cast<int>(c.r) + c.g + c.b; }

} // namespace

// ---- when what is redrawn ----

TEST(a_hidden_panel_draws_nothing) {
	Rig r(Mode::Hidden);
	CHECK(r.in.layout.frame.isEmpty());
	r.update();
	CHECK(r.ch.statics().empty());
	CHECK(r.ch.dynamics().empty());
}

TEST(a_panel_whose_mode_is_hidden_draws_nothing_whatever_its_layout_says) {
	Rig r;   // a layout of a shown panel ...
	r.in.mode = Mode::Hidden;   // ... but the viewer is hidden
	r.update();
	CHECK(r.ch.statics().empty());
	CHECK(r.ch.dynamics().empty());
}

TEST(the_first_update_builds_both_lists_and_an_unchanged_input_changes_nothing) {
	Rig r;
	Chrome::Changed c = r.update();
	CHECK(c.statics && c.dynamics);
	CHECK(!r.ch.statics().empty());
	CHECK(!r.ch.dynamics().empty());
	const std::uint64_t s = r.ch.staticRevision(), d = r.ch.dynamicRevision();
	c = r.update();
	CHECK(!c.statics && !c.dynamics);
	CHECK_EQ(r.ch.staticRevision(), s);
	CHECK_EQ(r.ch.dynamicRevision(), d);
}

TEST(a_new_hover_or_press_redraws_the_static_part_once) {
	Rig r;
	r.update();
	r.in.hover = Widget::Play;
	Chrome::Changed c = r.update();
	CHECK(c.statics);
	c = r.update();
	CHECK(!c.statics && !c.dynamics);
	r.in.pressed = Widget::Play;
	CHECK(r.update().statics);
	r.in.pressed = Widget::None;
	r.in.hover = Widget::None;
	CHECK(r.update().statics);
	r.in.grip = Grip::SE;
	CHECK(r.update().statics);
	CHECK(!r.update().statics);
}

TEST(the_playhead_redraws_only_the_dynamic_part_and_a_slow_sweep_does_not_redraw_every_frame) {
	Rig r;
	r.update();
	const double w = r.in.layout.track.width();
	r.in.transport.fraction += 3.0 / w;  // three points: visible
	Chrome::Changed c = r.update();
	CHECK(!c.statics);
	CHECK(c.dynamics);
	c = r.update();
	CHECK(!c.statics && !c.dynamics);
	// a hundredth of a point per frame over ten points: rebuilt about once per quarter point, never every frame
	int rebuilt = 0;
	for (int i = 0; i < 1000; ++i) {
		r.in.transport.fraction += 0.01 / w;
		const Chrome::Changed d = r.update();
		CHECK(!d.statics);
		rebuilt += d.dynamics ? 1 : 0;
	}
	CHECK(rebuilt >= 38 && rebuilt <= 42);
}

TEST(the_time_text_changes_once_per_second_of_recording_time) {
	Rig r;
	r.update();
	r.in.transport.positionMs = 7999;
	CHECK(!r.update().dynamics);
	r.in.transport.positionMs = 8000;
	Chrome::Changed c = r.update();
	CHECK(c.dynamics);
	CHECK(!c.statics);
	r.in.transport.totalMs = 121'000;
	CHECK(r.update().dynamics);
}

TEST(the_rec_dot_blinking_redraws_only_the_dynamic_part) {
	Rig r;
	r.update();
	r.in.rec.dotOn = false;
	const Chrome::Changed c = r.update();
	CHECK(c.dynamics);
	CHECK(!c.statics);
	r.in.rec.text = "REC 0:08";
	CHECK(r.update().dynamics);
	r.in.rec.kind = RecView::Kind::Problem;
	CHECK(r.update().dynamics);
}

TEST(the_speed_the_play_state_and_the_other_button_states_redraw_the_static_part) {
	Rig r;
	r.update();
	r.in.transport.speed = 2.0;
	CHECK(r.update().statics);
	r.in.transport.playing = true;
	CHECK(r.update().statics);
	r.in.transport.fitting = true;
	CHECK(r.update().statics);
	r.in.transport.camera = view::CameraMode::Free;
	CHECK(r.update().statics);
	r.in.transport.cameraFallback = true;
	CHECK(r.update().statics);
	r.in.hasSession = false;
	CHECK(r.update().statics);
	r.in.canBookmark = false;
	CHECK(r.update().statics);
	r.in.title = "Another level";
	CHECK(r.update().statics);
	r.in.overlay.kind = Overlay::Kind::Loading;
	CHECK(r.update().statics);
	r.in.overlay.progress = 0.5;
	CHECK(r.update().statics);
	r.in.overlay.progress = 0.501;  // less than a percent: not visible
	CHECK(!r.update().statics);
}

TEST(every_input_the_static_part_reads_redraws_it_when_it_changes_on_its_own) {
	// A change in one thing only: the layout is not recomputed here, so each of its parts has to be noticed by itself.
	struct Change {
		const char* what;
		void (*apply)(ChromeInput&);
	};
	static const Change changes[] = {
		{"the frame", [](ChromeInput& in) { in.layout.frame.x0 -= 1.0; }},
		{"the track", [](ChromeInput& in) { in.layout.track.x1 -= 5.0; }},
		{"the mode", [](ChromeInput& in) { in.mode = Mode::Window; }},
		{"collapsed", [](ChromeInput& in) { in.collapsed = !in.collapsed; }},
		{"the window button", [](ChromeInput& in) { in.layout.items[static_cast<int>(Widget::Window)].visible = false; }},
		{"the compact indicator", [](ChromeInput& in) { in.layout.recCompact = !in.layout.recCompact; }},
		{"the faster button", [](ChromeInput& in) { in.layout.items[static_cast<int>(Widget::Faster)].visible = false; }},
		{"the reload button", [](ChromeInput& in) { in.layout.items[static_cast<int>(Widget::Reload)].visible = false; }},
		{"the camera button", [](ChromeInput& in) { in.layout.items[static_cast<int>(Widget::Camera)].visible = false; }},
		{"the fit button", [](ChromeInput& in) { in.layout.items[static_cast<int>(Widget::Fit)].visible = false; }},
		{"the title", [](ChromeInput& in) { in.title = "Another level"; }},
		{"having a recording", [](ChromeInput& in) { in.hasSession = false; }},
		{"being able to bookmark", [](ChromeInput& in) { in.canBookmark = false; }},
		{"playing", [](ChromeInput& in) { in.transport.playing = true; }},
		{"the speed", [](ChromeInput& in) { in.transport.speed = 4.0; }},
		{"fitting", [](ChromeInput& in) { in.transport.fitting = true; }},
		{"the fit running out of range", [](ChromeInput& in) { in.transport.fitSaturated = true; }},
		{"the camera mode", [](ChromeInput& in) { in.transport.camera = view::CameraMode::Free; }},
		{"the camera fallback", [](ChromeInput& in) { in.transport.cameraFallback = true; }},
		{"the kind of message", [](ChromeInput& in) { in.overlay.kind = Overlay::Kind::Empty; }},
		{"the text of the message", [](ChromeInput& in) { in.overlay.text = "Something else"; }},
		{"the progress", [](ChromeInput& in) { in.overlay.progress = 0.4; }},
		{"the hover", [](ChromeInput& in) { in.hover = Widget::Close; }},
		{"the pressed button", [](ChromeInput& in) { in.pressed = Widget::Close; }},
		{"the grip", [](ChromeInput& in) { in.grip = Grip::W; }},
		{"the time line's revision", [](ChromeInput& in) { ++in.scrubberRevision; }},
	};
	for (const Change& c : changes) {
		Rig r;
		r.update();
		ChromeInput next = r.in;
		c.apply(next);
		const std::uint64_t s0 = r.ch.staticRevision(), d0 = r.ch.dynamicRevision();
		const Chrome::Changed got = r.ch.update(next);
		if (!got.statics) th::report(__FILE__, __LINE__, std::string("a change in ") + c.what + " did not redraw the static part");
		if (r.ch.staticRevision() == s0) th::report(__FILE__, __LINE__, std::string("a change in ") + c.what + " did not move the static revision");
		if (got.dynamics && r.ch.dynamicRevision() == d0) th::report(__FILE__, __LINE__, std::string("a change in ") + c.what + " redrew the dynamic part without moving its revision");
		// and the same change again is nothing new
		const Chrome::Changed again = r.ch.update(next);
		if (again.statics || again.dynamics) th::report(__FILE__, __LINE__, std::string("an unchanged input after a change in ") + c.what + " redrew something");
	}
	// a time line model appearing is a change of its own
	Rig r;
	r.update();
	ScrubberModel model;
	ChromeInput next = r.in;
	next.scrubber = &model;
	CHECK(r.ch.update(next).statics);
}

TEST(every_input_the_dynamic_part_reads_redraws_it_alone_when_it_changes_on_its_own) {
	struct Change {
		const char* what;
		void (*apply)(ChromeInput&);
	};
	static const Change changes[] = {
		{"the playhead", [](ChromeInput& in) { in.transport.fraction = 0.5; }},
		{"scrubbing", [](ChromeInput& in) { in.transport.scrubbing = true; }},
		{"the kind of indicator", [](ChromeInput& in) { in.rec.kind = RecView::Kind::Paused; }},
		{"the blink", [](ChromeInput& in) { in.rec.dotOn = false; }},
		{"the indicator's text", [](ChromeInput& in) { in.rec.text = "REC 0:08"; }},
		{"the position's second", [](ChromeInput& in) { in.transport.positionMs += 1000; }},
		{"the total's second", [](ChromeInput& in) { in.transport.totalMs += 1000; }},
		{"the tooltip", [](ChromeInput& in) { in.tooltip = "Pause"; }},
		{"the pointer on the time line", [](ChromeInput& in) { in.scrubberX = 20.0; }},
	};
	for (const Change& c : changes) {
		Rig r;
		r.update();
		ChromeInput next = r.in;
		c.apply(next);
		const std::uint64_t s0 = r.ch.staticRevision(), d0 = r.ch.dynamicRevision();
		const Chrome::Changed got = r.ch.update(next);
		if (!got.dynamics) th::report(__FILE__, __LINE__, std::string("a change in ") + c.what + " did not redraw the dynamic part");
		if (got.statics) th::report(__FILE__, __LINE__, std::string("a change in ") + c.what + " redrew the static part");
		if (r.ch.dynamicRevision() == d0) th::report(__FILE__, __LINE__, std::string("a change in ") + c.what + " did not move the dynamic revision");
		if (r.ch.staticRevision() != s0) th::report(__FILE__, __LINE__, std::string("a change in ") + c.what + " moved the static revision");
	}
	// the tooltip's place only matters while there is a tooltip
	Rig r;
	r.in.tooltip = "Pause";
	r.in.tooltipAt = Vec2{100, 100};
	r.update();
	ChromeInput moved = r.in;
	moved.tooltipAt = Vec2{140, 100};
	CHECK(r.ch.update(moved).dynamics);
	ChromeInput moved2 = moved;
	moved2.tooltipAt = Vec2{140, 130};
	CHECK(r.ch.update(moved2).dynamics);
	Rig q;
	q.update();
	ChromeInput far = q.in;
	far.tooltipAt = Vec2{300, 300};
	const Chrome::Changed none = q.ch.update(far);
	CHECK(!none.statics && !none.dynamics);   // no tooltip: where the pointer is does not matter to the drawing
}

TEST(a_new_time_line_model_redraws_the_static_part) {
	Rig r;
	r.update();
	r.withModel({120'000}, {5000, 15'000}, std::vector<std::uint16_t>(40, 2));
	CHECK(r.update().statics);
	CHECK(!r.update().statics);
	r.in.scrubber = nullptr;
	CHECK(r.update().statics);
}

TEST(two_charts_fed_the_same_input_draw_the_same_thing) {
	Rig a, b;
	a.withModel({60'000, 60'000}, {1000, 9000}, std::vector<std::uint16_t>(30, 3));
	b.withModel({60'000, 60'000}, {1000, 9000}, std::vector<std::uint16_t>(30, 3));
	a.in.hover = b.in.hover = Widget::Faster;
	a.in.tooltip = b.in.tooltip = "Faster";
	a.in.tooltipAt = b.in.tooltipAt = a.in.layout.rect(Widget::Faster).center();
	a.update();
	b.update();
	CHECK(a.ch.statics() == b.ch.statics());
	CHECK(a.ch.dynamics() == b.ch.dynamics());
}

TEST(a_cleared_chart_is_empty_and_clearing_twice_is_not_a_change) {
	Rig r;
	r.update();
	r.ch.clear();
	CHECK(r.ch.statics().empty() && r.ch.dynamics().empty());
	const std::uint64_t s = r.ch.staticRevision(), d = r.ch.dynamicRevision();
	r.ch.clear();
	CHECK_EQ(r.ch.staticRevision(), s);
	CHECK_EQ(r.ch.dynamicRevision(), d);
	const Chrome::Changed c = r.update();  // and it comes back
	CHECK(c.statics && c.dynamics);
	CHECK(!r.ch.statics().empty());
}

// ---- the buttons ----

TEST(a_button_looks_different_when_hovered_pressed_active_or_unavailable) {
	Rig r;
	r.update();
	const Rect play = r.in.layout.rect(Widget::Play);
	REQUIRE(r.in.layout.visible(Widget::Play));
	const Rgba normal = fillOf(r.ch.statics(), play);
	r.in.hover = Widget::Play;
	r.update();
	const Rgba hover = fillOf(r.ch.statics(), play);
	r.in.pressed = Widget::Play;
	r.update();
	const Rgba pressed = fillOf(r.ch.statics(), play);
	r.in.hover = Widget::None;
	r.in.pressed = Widget::None;
	r.in.hasSession = false;
	r.update();
	const Rgba off = fillOf(r.ch.statics(), play);
	CHECK(!(normal == hover));
	CHECK(!(hover == pressed));
	CHECK(!(normal == pressed));
	CHECK(!(off == normal));
	// an unavailable button does not light up under the pointer
	r.in.hover = Widget::Play;
	r.update();
	CHECK(fillOf(r.ch.statics(), play) == off);
	// the fit button is lit while fitting, the bookmark button is dim while nothing is being recorded
	r.in.hasSession = true;
	r.in.hover = Widget::None;
	r.update();
	const Rect fit = r.in.layout.rect(Widget::Fit), bm = r.in.layout.rect(Widget::Bookmark);
	const Rgba fitOff = fillOf(r.ch.statics(), fit), bmOn = fillOf(r.ch.statics(), bm);
	r.in.transport.fitting = true;
	r.in.canBookmark = false;
	r.update();
	CHECK(!(fillOf(r.ch.statics(), fit) == fitOff));
	CHECK(!(fillOf(r.ch.statics(), bm) == bmOn));
}

TEST(the_play_button_shows_a_triangle_when_paused_and_two_bars_when_playing) {
	Rig r;
	r.update();
	const Rect play = r.in.layout.rect(Widget::Play);
	auto inside = [&] { return opsInside(r.ch.statics(), play); };
	CHECK_EQ(countKind(inside(), DrawOp::Kind::Poly), 1);
	CHECK_EQ(countKind(inside(), DrawOp::Kind::Rect), 0);
	r.in.transport.playing = true;
	r.update();
	CHECK_EQ(countKind(inside(), DrawOp::Kind::Poly), 0);
	CHECK_EQ(countKind(inside(), DrawOp::Kind::Rect), 2);
}

TEST(the_collapse_button_points_up_to_collapse_and_down_to_expand) {
	for (const bool collapsed : {false, true}) {
		Rig r(Mode::Pip, collapsed);
		r.update();
		const Rect b = r.in.layout.rect(Widget::Collapse);
		REQUIRE(r.in.layout.visible(Widget::Collapse));
		const auto ops = opsInside(r.ch.statics(), b);
		const DrawOp* tri = nullptr;
		for (const DrawOp* o : ops)
			if (o->kind == DrawOp::Kind::Poly) tri = o;
		REQUIRE(tri != nullptr);
		REQUIRE_EQ(tri->n, 3);
		// the apex is the vertex in the middle of the base
		double apexY = 0.0, baseY = 0.0;
		for (int i = 0; i < 3; ++i) {
			if (std::fabs(tri->p[i].x - b.center().x) < kEps) apexY = tri->p[i].y;
			else baseY = tri->p[i].y;
		}
		if (collapsed) CHECK(apexY < baseY);   // y is up: the apex below its base is a triangle pointing down
		else CHECK(apexY > baseY);
	}
}

TEST(the_fullscreen_button_is_one_frame_to_enter_and_a_frame_in_a_frame_to_leave) {
	Rig pip;
	pip.update();
	Rig full(Mode::Fullscreen);
	full.update();
	REQUIRE(pip.in.layout.visible(Widget::Fullscreen));
	REQUIRE(full.in.layout.visible(Widget::Fullscreen));
	CHECK_EQ(countKind(opsInside(pip.ch.statics(), pip.in.layout.rect(Widget::Fullscreen)), DrawOp::Kind::Rect), 1);
	CHECK_EQ(countKind(opsInside(full.ch.statics(), full.in.layout.rect(Widget::Fullscreen)), DrawOp::Kind::Rect), 2);
}

TEST(the_icon_of_a_button_that_cannot_be_used_is_dimmer_than_one_that_can) {
	auto lum = [](Rgba c) { return static_cast<int>(c.r) + c.g + c.b; };
	Rig on, off;
	off.in.hasSession = false;
	on.update();
	off.update();
	const Rect play = on.in.layout.rect(Widget::Play);
	const auto a = opsInside(on.ch.statics(), play), b = opsInside(off.ch.statics(), play);
	REQUIRE_EQ(a.size(), 1u);
	REQUIRE_EQ(b.size(), 1u);
	CHECK(lum(b[0]->fill) < lum(a[0]->fill));
	// the same for the words on the buttons
	const DrawOp* ta = textIn(on.ch.statics(), on.in.layout.rect(Widget::Speed));
	const DrawOp* tb = textIn(off.ch.statics(), off.in.layout.rect(Widget::Speed));
	REQUIRE(ta != nullptr);
	REQUIRE(tb != nullptr);
	CHECK(lum(tb->fill) < lum(ta->fill));
}

TEST(a_text_is_measured_in_characters_not_in_bytes) {
	CHECK(std::fabs(approxTextWidth("\xC3\xA9\xC3\xA9", 10.0) - approxTextWidth("ab", 10.0)) < 1e-9);
	CHECK(std::fabs(approxTextWidth("\xE2\x82\xAC", 10.0) - approxTextWidth("x", 10.0)) < 1e-9);
	CHECK(approxTextWidth("abcd", 10.0) > approxTextWidth("abc", 10.0));
	CHECK_EQ(approxTextWidth("", 10.0), 0.0);
}

TEST(the_speed_button_says_the_speed_and_the_camera_button_the_mode) {
	Rig r;
	r.in.transport.speed = 0.25;
	r.in.transport.camera = view::CameraMode::FitLevel;
	r.update();
	const DrawOp* sp = textIn(r.ch.statics(), r.in.layout.rect(Widget::Speed));
	REQUIRE(sp != nullptr);
	CHECK_EQ(sp->text, "0.25x");
	const DrawOp* cam = textIn(r.ch.statics(), r.in.layout.rect(Widget::Camera));
	REQUIRE(cam != nullptr);
	CHECK_EQ(cam->text, "All");
	std::vector<std::string> words;
	for (const view::CameraMode m : {view::CameraMode::FollowEdits, view::CameraMode::FollowEditor, view::CameraMode::FitLevel, view::CameraMode::Free}) {
		r.in.transport.camera = m;
		r.update();
		const DrawOp* t = textIn(r.ch.statics(), r.in.layout.rect(Widget::Camera));
		REQUIRE(t != nullptr);
		words.push_back(t->text);
	}
	CHECK(words == (std::vector<std::string>{"Edit", "Cam", "All", "Free"}));
	// the words are small: the speed's text is at most 7.5 points tall, the others at most 6.5 (they scale down with a small button, never up)
	r.update();
	const DrawOp* speed = textIn(r.ch.statics(), r.in.layout.rect(Widget::Speed));
	const DrawOp* fit = textIn(r.ch.statics(), r.in.layout.rect(Widget::Fit));
	const DrawOp* camw = textIn(r.ch.statics(), r.in.layout.rect(Widget::Camera));
	REQUIRE(speed != nullptr);
	REQUIRE(fit != nullptr);
	REQUIRE(camw != nullptr);
	CHECK(speed->size <= 7.5 + kEps);
	CHECK(fit->size <= 6.5 + kEps);
	CHECK(camw->size <= 6.5 + kEps);
	CHECK(speed->size >= fit->size);
	CHECK(r.in.layout.rect(Widget::Speed).height() * 0.55 > 7.5);   // so the caps above are what limits them in this panel
}

TEST(an_icon_stays_inside_its_button_and_does_not_touch_the_next_one) {
	for (const Mode mode : {Mode::Pip, Mode::Fullscreen, Mode::Window}) {
		for (const double sw : {200.0, 320.0, 569.0, 1280.0}) {
			Rig r(mode, false, Size{sw, 360});
			r.in.transport.playing = (static_cast<int>(sw) % 2) == 0;
			r.update();
			const DrawList& L = r.ch.statics();
			for (const Widget w : kButtons) {
				if (!r.in.layout.visible(w)) continue;
				const Rect box = r.in.layout.rect(w);
				const auto mine = opsInside(L, box);
				CHECK(!mine.empty());  // every button has a face
				for (const DrawOp& o : L) {
					if (o.kind == DrawOp::Kind::Rect && o.box == box) continue;
					if (!touches(o, box)) continue;
					// whatever touches this button either lies inside it, or is a surface that is bigger (the bar it sits on)
					if (!containedIn(o, box)) {
						const bool surface = o.kind == DrawOp::Kind::Rect && o.box.width() > box.width() && o.box.height() >= box.height();
						CHECK(surface);
					}
				}
			}
		}
	}
}

TEST(the_time_line_draws_one_mark_per_bookmark_per_session_start_and_per_busy_column) {
	Rig bare;
	bare.update();
	Rig r;
	std::vector<std::uint16_t> density(60, 0);
	for (std::size_t i = 0; i < density.size(); ++i) density[i] = static_cast<std::uint16_t>(i % 5 == 0 ? 0 : (i % 7) + 1);
	r.withModel({20'000, 20'000, 20'000}, {5000, 15'000, 25'000, 45'000}, density);
	r.update();
	std::size_t busy = 0;
	for (const std::uint8_t v : r.model.activity) busy += v > 0 ? 1 : 0;
	REQUIRE(busy > 0);
	CHECK_EQ(r.model.sessionStarts.size(), 2u);
	CHECK_EQ(r.model.bookmarks.size(), 4u);
	CHECK_EQ(r.ch.statics().size(), bare.ch.statics().size() + busy + 2 + 4);
	// the activity columns are inside the track, the marks run the full height of the time line
	const Rect track = r.in.layout.track, scrub = r.in.layout.rect(Widget::Scrubber);
	CHECK_EQ(opsInside(r.ch.statics(), track).size(), busy);
	std::size_t marks = 0;
	for (const DrawOp& o : r.ch.statics())
		if (o.kind == DrawOp::Kind::Rect && o.box.y0 == scrub.y0 + 1.0 && o.box.y1 == scrub.y1 - 1.0) ++marks;
	CHECK_EQ(marks, 4u);
	CHECK_EQ(validate(r.ch.statics(), r.in.layout.frame), "");
}

TEST(the_activity_bars_have_the_height_of_their_value_at_least_a_point_and_never_leave_the_track) {
	Rig r;
	const Rect t = r.in.layout.track;
	REQUIRE(!t.isEmpty());
	ScrubberModel m;
	m.totalWarped = 1000.0;
	m.totalRecording = 1000;
	m.width = t.width();
	m.columnWidth = t.width() / 3.0 + 2.0;   // three columns; the last one would run past the end of the track
	m.activity = {255, 128, 1};
	r.model = m;
	r.in.scrubber = &r.model;
	++r.in.scrubberRevision;
	r.update();
	const auto bars = opsInside(r.ch.statics(), t);
	REQUIRE_EQ(bars.size(), 3u);
	REQUIRE(t.height() / 255.0 < 1.0);
	for (std::size_t i = 0; i < 3; ++i) {
		CHECK(std::fabs(bars[i]->box.x0 - (t.x0 + static_cast<double>(i) * m.columnWidth)) < kEps);
		CHECK(std::fabs(bars[i]->box.y0 - t.y0) < kEps);   // they grow from the bottom of the track
	}
	CHECK(std::fabs(bars[0]->box.height() - t.height()) < kEps);
	CHECK(std::fabs(bars[1]->box.height() - t.height() * 128.0 / 255.0) < kEps);
	CHECK(std::fabs(bars[2]->box.height() - 1.0) < kEps);   // the quietest column that is not idle is still seen
	CHECK(std::fabs(bars[2]->box.x1 - t.x1) < kEps);        // and the last one ends where the track does
}

TEST(a_mark_for_several_bookmarks_is_wider_than_one_for_a_single_bookmark_and_both_sit_on_the_track) {
	Rig r;
	const Rect t = r.in.layout.track, scrub = r.in.layout.rect(Widget::Scrubber);
	REQUIRE(!t.isEmpty());
	ScrubberModel m;
	m.totalWarped = 1000.0;
	m.totalRecording = 1000;
	m.width = t.width();
	BookmarkMark one, many;
	one.x = 20.0;
	one.count = 1;
	many.x = 60.0;
	many.count = 4;
	m.bookmarks = {one, many};
	r.model = m;
	r.in.scrubber = &r.model;
	++r.in.scrubberRevision;
	r.update();
	std::vector<const DrawOp*> marks;
	for (const DrawOp& o : r.ch.statics())
		if (o.kind == DrawOp::Kind::Rect && o.box.y0 == scrub.y0 + 1.0 && o.box.y1 == scrub.y1 - 1.0) marks.push_back(&o);
	REQUIRE_EQ(marks.size(), 2u);
	CHECK(std::fabs(marks[0]->box.width() - 2.0) < kEps);
	CHECK(std::fabs(marks[1]->box.width() - 3.0) < kEps);
	CHECK(std::fabs((marks[0]->box.x0 + marks[0]->box.x1) * 0.5 - (t.x0 + 20.0)) < kEps);
	CHECK(std::fabs((marks[1]->box.x0 + marks[1]->box.x1) * 0.5 - (t.x0 + 60.0)) < kEps);
}

TEST(a_picture_too_small_for_a_progress_bar_gets_the_text_but_no_bar) {
	const PanelConfig cfg;
	for (const double contentH : {10.0, 20.0, 23.0}) {   // the bar would not fit under the text, or even in the picture
		Rig r;
		const Rect f{100, 100, 300, 100 + cfg.titleH + cfg.scrubberH + cfg.controlsH + contentH};
		r.in.layout = computeLayout(f, cfg, LayoutOptions{Mode::Pip, false, true});
		r.in.overlay.kind = Overlay::Kind::Loading;
		r.in.overlay.text = "Opening";
		r.in.overlay.progress = 0.5;
		r.update();
		const Rect c = r.in.layout.rect(Widget::Content);
		REQUIRE(std::fabs(c.height() - contentH) < kEps);
		std::size_t bars = 0;
		for (const DrawOp& o : r.ch.statics())
			if (o.kind == DrawOp::Kind::Rect && std::fabs(o.box.height() - 2.0) < kEps && within(o.box, f) && o.box.width() > 10.0) ++bars;
		CHECK_EQ(bars, 0u);
		CHECK(findText(r.ch.statics(), "Opening 50%") != nullptr);
	}
	Rig big;   // the default panel has room for both
	big.in.overlay.kind = Overlay::Kind::Loading;
	big.in.overlay.text = "Opening";
	big.in.overlay.progress = 0.5;
	big.update();
	std::size_t bars = 0;
	for (const DrawOp& o : big.ch.statics())
		if (o.kind == DrawOp::Kind::Rect && std::fabs(o.box.height() - 2.0) < kEps && o.box.width() > 10.0) ++bars;
	CHECK_EQ(bars, 2u);   // the empty bar and its filled part
}

TEST(the_panel_is_framed_by_a_thin_border_drawn_last_and_a_grip_is_lit_only_while_it_can_be_used) {
	Rig r;
	r.update();
	const DrawOp& last = r.ch.statics().back();
	CHECK(last.kind == DrawOp::Kind::Rect);
	CHECK(last.box == r.in.layout.frame);
	CHECK_EQ(last.fill.a, 0);       // not filled: the picture shows through
	CHECK(last.stroke.a > 0);
	CHECK(last.width > 0.0);
	// the grip under the pointer is lit inside the frame, below the border
	r.in.grip = Grip::E;
	r.update();
	const Rect g = r.in.layout.gripRect(Grip::E);
	REQUIRE(!g.isEmpty());
	CHECK(rectAt(r.ch.statics(), g) != nullptr);
	CHECK(r.ch.statics().back().box == r.in.layout.frame);
	// not in a mode (or a state) in which nothing can be resized
	Rig f(Mode::Fullscreen);
	f.in.grip = Grip::E;
	f.update();
	CHECK(rectAt(f.ch.statics(), f.in.layout.gripRect(Grip::E)) == nullptr);
	Rig c(Mode::Pip, true);
	c.in.grip = Grip::E;
	c.update();
	CHECK(rectAt(c.ch.statics(), c.in.layout.gripRect(Grip::E)) == nullptr);
}

// ---- text ----

TEST(a_long_title_is_cut_to_what_fits_and_a_short_one_is_left_alone) {
	Rig r;
	r.in.title = "A very very long level name that cannot possibly fit into the title bar of a small panel";
	r.update();
	const Rect box = r.in.layout.titleText;
	REQUIRE(!box.isEmpty());
	const DrawOp* t = textIn(r.ch.statics(), box);
	REQUIRE(t != nullptr);
	CHECK(t->text.size() < r.in.title.size());
	CHECK(t->text.size() >= 3 && t->text.substr(t->text.size() - 3) == "...");
	CHECK(approxTextWidth(t->text, t->size) <= box.width() + 1e-6);
	CHECK(approxTextWidth(t->text + "x", t->size) > box.width());  // and it is not cut shorter than it has to be
	r.in.title = "Short";
	r.update();
	CHECK_EQ(textIn(r.ch.statics(), box)->text, "Short");
	r.in.title.clear();
	r.update();
	CHECK(textIn(r.ch.statics(), box) == nullptr);
}

TEST(the_message_over_the_picture_says_what_is_going_on) {
	Rig r;
	const Rect content = r.in.layout.rect(Widget::Content);
	REQUIRE(r.in.layout.visible(Widget::Content));
	auto contentText = [&]() -> std::string {
		const DrawOp* t = textIn(r.ch.statics(), content);
		return t ? t->text : std::string("<none>");
	};
	auto bars = [&] {
		int n = 0;
		for (const DrawOp& o : r.ch.statics())
			if (o.kind == DrawOp::Kind::Rect && within(o.box, content) && o.box.height() < 4.0) ++n;
		return n;
	};
	r.in.overlay = Overlay{Overlay::Kind::Loading, "Opening the recording", 0.5};
	r.update();
	CHECK_EQ(contentText(), "Opening the recording 50%");
	CHECK_EQ(bars(), 2);  // the empty bar and the filled part
	r.in.overlay.progress = 0.0;
	r.update();
	CHECK_EQ(contentText(), "Opening the recording 0%");
	CHECK_EQ(bars(), 1);  // just the empty bar
	r.in.overlay.progress = 7.0;  // beyond the end: 100 %, not more
	r.update();
	CHECK_EQ(contentText(), "Opening the recording 100%");
	r.in.overlay.progress = -1.0;  // unknown: no number, no bar
	r.update();
	CHECK_EQ(contentText(), "Opening the recording");
	CHECK_EQ(bars(), 0);
	// an error is told in another colour than an empty recording
	r.in.overlay = Overlay{Overlay::Kind::Error, "boom", -1.0};
	r.update();
	const Rgba errorInk = textIn(r.ch.statics(), content)->fill;
	r.in.overlay = Overlay{Overlay::Kind::Empty, "nothing yet", -1.0};
	r.update();
	CHECK_EQ(contentText(), "nothing yet");
	CHECK(!(textIn(r.ch.statics(), content)->fill == errorInk));
	// no overlay: no cover
	r.in.overlay = Overlay{};
	r.update();
	CHECK(rectAt(r.ch.statics(), content) == nullptr);
	CHECK(textIn(r.ch.statics(), content) == nullptr);
	// a message without words has no text op (the host would have to make a label out of nothing)
	r.in.overlay = Overlay{Overlay::Kind::Empty, "", -1.0};
	r.update();
	CHECK(textIn(r.ch.statics(), content) == nullptr);
}

TEST(the_tooltip_stays_inside_the_panel_wherever_the_pointer_is) {
	Rig r;
	const Rect f = r.in.layout.frame;
	r.in.tooltip = "Open the recording again, with everything recorded so far";
	for (const Vec2 at : {Vec2{f.x0, f.y0}, Vec2{f.x1, f.y1}, Vec2{f.x0, f.y1}, Vec2{f.x1, f.y0}, f.center(), Vec2{f.x0, f.center().y}}) {
		r.in.tooltipAt = at;
		r.update();
		CHECK_EQ(validate(r.ch.dynamics(), f), "");
		CHECK_EQ(validate(r.ch.statics(), f), "");
		CHECK(findText(r.ch.dynamics(), r.in.tooltip) != nullptr);
	}
	// a pointer that is not a number: the tip goes to the middle, not nowhere
	r.in.tooltipAt = Vec2{std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()};
	r.update();
	CHECK_EQ(validate(r.ch.dynamics(), f), "");
	CHECK(findText(r.ch.dynamics(), r.in.tooltip) != nullptr);
	// the tip is beside the pointer, never on it: above it, or below it when there is no room above
	r.in.tooltip = "Pause";
	for (double k = 0.0; k <= 1.0001; k += 0.05) {
		const Vec2 at{f.x0 + f.width() * 0.5, f.y0 + f.height() * k};
		r.in.tooltipAt = at;
		r.update();
		const DrawOp* box = nullptr;
		for (const DrawOp& o : r.ch.dynamics())
			if (o.kind == DrawOp::Kind::Rect && o.stroke.a > 0) box = &o;   // the tip's frame
		REQUIRE(box != nullptr);
		CHECK(!box->box.contains(at));
		if (f.y1 - at.y >= 40.0) CHECK(box->box.y0 >= at.y);                        // room above: it is above
		if (f.y1 - at.y <= 12.0 && at.y - f.y0 >= 40.0) CHECK(box->box.y1 <= at.y);  // no room above, room below: it is below
	}
	// a pointer elsewhere moves the tip, a pointer a fraction of a point away does not
	r.in.tooltipAt = f.center();
	r.update();
	r.in.tooltipAt.x += 0.2;
	CHECK(!r.update().dynamics);
	r.in.tooltipAt.x += 3.0;
	CHECK(r.update().dynamics);
}

TEST(the_tooltip_texts_follow_the_state) {
	Rig r;
	for (const Widget w : kButtons) CHECK(!widgetTip(w, r.in).empty());
	CHECK_EQ(widgetTip(Widget::Play, r.in), "Play");
	r.in.transport.playing = true;
	CHECK_EQ(widgetTip(Widget::Play, r.in), "Pause");
	CHECK_EQ(widgetTip(Widget::Fit, r.in), "Play the whole recording in 30s");
	r.in.transport.fitTargetMs = 120'000;
	CHECK_EQ(widgetTip(Widget::Fit, r.in), "Play the whole recording in 2:00");
	r.in.transport.fitting = true;
	CHECK(widgetTip(Widget::Fit, r.in).find("Stop") != std::string::npos);
	CHECK_EQ(widgetTip(Widget::Bookmark, r.in), "Add a bookmark here");
	r.in.canBookmark = false;
	CHECK_EQ(widgetTip(Widget::Bookmark, r.in), "No recording is being made: nothing to bookmark");
	r.in.transport.camera = view::CameraMode::FollowEdits;
	CHECK_EQ(widgetTip(Widget::Camera, r.in), "Camera: follow edits");
	r.in.transport.camera = view::CameraMode::FitLevel;
	CHECK_EQ(widgetTip(Widget::Camera, r.in), "Camera: whole level");
	r.in.transport.camera = view::CameraMode::Free;
	CHECK_EQ(widgetTip(Widget::Camera, r.in), "Camera: free");
	r.in.transport.cameraFallback = true;
	r.in.transport.camera = view::CameraMode::FollowEditor;
	CHECK_EQ(widgetTip(Widget::Camera, r.in), "Camera: follow the editor's camera (no camera was recorded: following edits)");
	r.in.transport.cameraFallback = false;
	CHECK(widgetTip(Widget::Camera, r.in).find("no camera was recorded") == std::string::npos);
	r.in.collapsed = true;
	CHECK(widgetTip(Widget::Collapse, r.in).find("Expand") != std::string::npos);
	r.in.collapsed = false;
	CHECK(widgetTip(Widget::Collapse, r.in).find("Collapse") != std::string::npos);
	r.in.mode = Mode::Fullscreen;
	CHECK(widgetTip(Widget::Fullscreen, r.in).find("Leave") != std::string::npos);
	r.in.mode = Mode::Window;
	CHECK(widgetTip(Widget::Window, r.in).find("back") != std::string::npos);
	r.in.rec.tooltip = "disk full";
	CHECK_EQ(widgetTip(Widget::Rec, r.in), "disk full");
	CHECK(widgetTip(Widget::Content, r.in).empty());
	CHECK(widgetTip(Widget::Scrubber, r.in).empty());  // the time line's tip is the position under the pointer, made by the viewer
	CHECK(widgetTip(Widget::None, r.in).empty());
}

// ---- the dynamic part ----

TEST(the_collapsed_panel_draws_only_inside_its_title_bar) {
	Rig r(Mode::Pip, true);
	REQUIRE(r.in.layout.collapsed);
	r.update();
	const Rect f = r.in.layout.frame;
	CHECK_EQ(validate(r.ch.statics(), f), "");
	CHECK_EQ(validate(r.ch.dynamics(), f), "");
	CHECK(lineOfWidth(r.ch.dynamics(), 2.0) == nullptr);  // no playhead
	// the recording indicator is still there: a collapsed bar is the way to keep an eye on it
	CHECK_EQ(countKind(opsInside(r.ch.dynamics(), f), DrawOp::Kind::Dot), 1);
	// and the same panel expanded again draws the time line
	Rig e(Mode::Pip, false);
	e.update();
	CHECK(lineOfWidth(e.ch.dynamics(), 2.0) != nullptr);
}

TEST(the_rec_indicator_is_a_dot_and_a_text_or_just_a_dot_when_there_is_no_room) {
	Rig a;
	a.update();
	REQUIRE(!a.in.layout.recCompact);
	CHECK_EQ(countKind(opsInside(a.ch.dynamics(), a.in.layout.frame), DrawOp::Kind::Dot), 1);
	CHECK(findText(a.ch.dynamics(), "REC 0:07") != nullptr);
	// a blinking dot is dimmed, not removed: the indicator does not move
	const DrawOp* lit = nullptr;
	for (const DrawOp& o : a.ch.dynamics())
		if (o.kind == DrawOp::Kind::Dot) lit = &o;
	REQUIRE(lit != nullptr);
	const Vec2 where = lit->p[0];
	const std::uint8_t litAlpha = lit->fill.a;
	a.in.rec.dotOn = false;
	a.update();
	int dots = 0;
	for (const DrawOp& o : a.ch.dynamics()) {
		if (o.kind != DrawOp::Kind::Dot) continue;
		++dots;
		CHECK(o.p[0] == where);
		CHECK(o.fill.a < litAlpha);
	}
	CHECK_EQ(dots, 1);
	// the colours say what is going on
	std::vector<Rgba> colours;
	for (const RecView::Kind k : {RecView::Kind::Recording, RecView::Kind::Paused, RecView::Kind::Problem, RecView::Kind::Off}) {
		a.in.rec.kind = k;
		a.in.rec.dotOn = true;
		a.update();
		for (const DrawOp& o : a.ch.dynamics())
			if (o.kind == DrawOp::Kind::Dot) colours.push_back(o.fill);
	}
	REQUIRE_EQ(colours.size(), 4u);
	for (std::size_t i = 0; i < colours.size(); ++i)
		for (std::size_t j = i + 1; j < colours.size(); ++j) CHECK(!(colours[i] == colours[j]));
	// a narrow panel: just the dot
	Rig b;
	b.in.layout = computeLayout(Rect{0, 0, 150, 100}, PanelConfig{}, LayoutOptions{Mode::Pip, false, true});
	REQUIRE(b.in.layout.recCompact);
	b.update();
	CHECK_EQ(countKind(opsInside(b.ch.dynamics(), b.in.layout.frame), DrawOp::Kind::Dot), 1);
	CHECK(findText(b.ch.dynamics(), "REC 0:07") == nullptr);
	// no words, no text op for the indicator
	a.in.rec.text.clear();
	a.update();
	CHECK(textIn(a.ch.dynamics(), a.in.layout.rect(Widget::Rec)) == nullptr);
}

TEST(the_time_is_shown_whole_when_it_fits_between_the_buttons_the_position_alone_when_not_and_nothing_when_even_that_does_not) {
	Rig wide(Mode::Fullscreen);
	wide.update();
	CHECK(findText(wide.ch.dynamics(), "0:07 / 2:00") != nullptr);
	Rig pip;  // the default panel
	pip.update();
	CHECK(findText(pip.ch.dynamics(), "0:07 / 2:00") != nullptr);
	// the smallest panel: the gap between the clusters of buttons is a little over 20 points
	PanelModel p;
	p.setScreen(Size{800, 450});
	p.setPipRect(Rect{100, 100, 100 + 176, 100 + 112});
	Rig small(p);
	small.update();
	CHECK(findText(small.ch.dynamics(), "0:07 / 2:00") == nullptr);
	CHECK(findText(small.ch.dynamics(), "0:07") != nullptr);
	small.in.transport.positionMs = 3'723'000;  // 1:02:03: does not fit either
	small.in.transport.totalMs = 3'800'000;
	small.update();
	for (const DrawOp& o : small.ch.dynamics()) CHECK(!(o.kind == DrawOp::Kind::Text && o.text.find(':') != std::string::npos && o.text.find("REC") == std::string::npos));
	// no recording open: no time
	Rig none;
	none.in.hasSession = false;
	none.update();
	for (const DrawOp& o : none.ch.dynamics()) CHECK(!(o.kind == DrawOp::Kind::Text && o.text.find('/') != std::string::npos));
	// an empty recording: no time either
	Rig empty;
	empty.in.transport.totalMs = 0;
	empty.update();
	for (const DrawOp& o : empty.ch.dynamics()) CHECK(!(o.kind == DrawOp::Kind::Text && o.text.find('/') != std::string::npos));
}

TEST(the_playhead_is_where_the_fraction_says_and_stays_on_the_track) {
	Rig r;
	const Rect t = r.in.layout.track, scrub = r.in.layout.rect(Widget::Scrubber);
	REQUIRE(!t.isEmpty());
	struct Case { double fraction; double expectX; };
	const double nan = std::numeric_limits<double>::quiet_NaN();
	const Case cases[] = {{0.0, t.x0}, {0.5, t.x0 + t.width() * 0.5}, {1.0, t.x1}, {-3.0, t.x0}, {7.0, t.x1}, {nan, t.x0}};
	for (const Case& c : cases) {
		r.in.transport.fraction = c.fraction;
		r.update();
		const DrawOp* ph = lineOfWidth(r.ch.dynamics(), 2.0);
		REQUIRE(ph != nullptr);
		CHECK(std::fabs(ph->p[0].x - c.expectX) < 1e-9);
		CHECK(ph->p[0].x == ph->p[1].x);
		CHECK_EQ(ph->p[0].y, scrub.y0);
		CHECK_EQ(ph->p[1].y, scrub.y1);
	}
	// without a recording there is no playhead
	r.in.hasSession = false;
	r.update();
	CHECK(lineOfWidth(r.ch.dynamics(), 2.0) == nullptr);
}

TEST(the_pointer_on_the_time_line_draws_a_thin_line_and_not_while_scrubbing) {
	Rig r;
	const Rect t = r.in.layout.track;
	r.update();
	CHECK(lineOfWidth(r.ch.dynamics(), 1.0) == nullptr);
	r.in.scrubberX = 40.0;
	r.update();
	const DrawOp* hl = lineOfWidth(r.ch.dynamics(), 1.0);
	REQUIRE(hl != nullptr);
	CHECK(std::fabs(hl->p[0].x - (t.x0 + 40.0)) < 1e-9);
	r.in.scrubberX = 1.0e9;  // beyond the end: stops there
	r.update();
	CHECK(std::fabs(lineOfWidth(r.ch.dynamics(), 1.0)->p[0].x - t.x1) < 1e-9);
	r.in.scrubberX = 40.0;
	r.in.transport.scrubbing = true;
	r.update();
	CHECK(lineOfWidth(r.ch.dynamics(), 1.0) == nullptr);
	r.in.transport.scrubbing = false;
	r.in.scrubberX = -1.0;
	r.update();
	CHECK(lineOfWidth(r.ch.dynamics(), 1.0) == nullptr);
}

// ---- everything stays inside, whatever the state ----

TEST(every_operation_is_valid_and_inside_the_frame_for_every_panel_size_the_model_can_produce) {
	for (std::uint64_t seed = 1; seed <= 400; ++seed) {
		Rng rng(seed);
		PanelModel p;
		p.setScreen(Size{static_cast<double>(rng.range(60, 1600)), static_cast<double>(rng.range(40, 900))});
		const Mode mode = static_cast<Mode>(rng.range(1, 3));
		p.setMode(mode);
		if (mode == Mode::Pip) {
			const double x0 = rng.range(0, 600), y0 = rng.range(0, 400);
			p.setPipRect(Rect{x0, y0, x0 + rng.range(50, 900), y0 + rng.range(50, 600)});
			p.setCollapsed(rng.chance(0.25));
		}
		Rig r(p, rng.chance(0.8));
		const bool liveLayout = rng.chance(0.5);
		if (liveLayout) r.live(LiveState::Following);
		for (int step = 0; step < 10; ++step) {
			r.in.transport.live = liveLayout ? static_cast<LiveState>(rng.range(0, 3)) : LiveState::Off;
			r.in.transport.liveBehindMs = rng.below(5'000'000);
			r.in.transport.loop = rng.chance(0.3);
			r.in.hover = static_cast<Widget>(rng.range(0, kWidgetCount - 1));
			r.in.pressed = rng.chance(0.3) ? r.in.hover : Widget::None;
			r.in.grip = static_cast<Grip>(rng.range(0, 8));
			r.in.transport.playing = rng.chance(0.5);
			r.in.transport.speed = std::pow(2.0, rng.range(-2, 6));
			r.in.transport.fitting = rng.chance(0.3);
			r.in.transport.camera = static_cast<view::CameraMode>(rng.range(0, 3));
			r.in.transport.fraction = rng.chance(0.1) ? (rng.chance(0.5) ? -1.0 : 7.0) : static_cast<double>(rng.range(0, 1000)) / 1000.0;
			r.in.transport.positionMs = rng.below(5'000'000);
			r.in.transport.totalMs = rng.below(5'000'000);
			r.in.transport.scrubbing = rng.chance(0.2);
			r.in.hasSession = rng.chance(0.8);
			r.in.canBookmark = rng.chance(0.5);
			r.in.rec.kind = static_cast<RecView::Kind>(rng.range(0, 3));
			r.in.rec.dotOn = rng.chance(0.5);
			r.in.rec.text = rng.chance(0.5) ? "REC 12:34" : "PAUSED";
			r.in.title = std::string(static_cast<std::size_t>(rng.range(0, 80)), 'x');
			r.in.overlay = Overlay{static_cast<Overlay::Kind>(rng.range(0, 3)), "message " + std::string(static_cast<std::size_t>(rng.range(0, 90)), 'm'),
				rng.chance(0.5) ? -1.0 : static_cast<double>(rng.range(0, 100)) / 100.0};
			r.in.scrubberX = rng.chance(0.4) ? static_cast<double>(rng.range(0, 1000)) : -1.0;
			const Rect f = r.in.layout.frame;
			r.in.tooltip = rng.chance(0.4) ? std::string(static_cast<std::size_t>(rng.range(1, 90)), 't') : std::string();
			r.in.tooltipAt = Vec2{f.x0 + static_cast<double>(rng.range(-20, 900)), f.y0 + static_cast<double>(rng.range(-20, 600))};
			if (rng.chance(0.5) && !r.in.layout.track.isEmpty()) {
				std::vector<std::uint16_t> density(static_cast<std::size_t>(rng.range(1, 200)));
				for (auto& d : density) d = static_cast<std::uint16_t>(rng.range(0, 30));
				std::vector<std::uint64_t> marks;
				for (int k = rng.range(0, 6); k > 0; --k) marks.push_back(rng.below(100'000));
				r.withModel({static_cast<std::uint64_t>(rng.range(1000, 60'000)), static_cast<std::uint64_t>(rng.range(1000, 60'000))}, marks, density);
			} else if (rng.chance(0.3)) {
				r.in.scrubber = nullptr;
			}
			r.update();
			const std::string a = validate(r.ch.statics(), f), b = validate(r.ch.dynamics(), f);
			if (!a.empty() || !b.empty()) {
				th::report(__FILE__, __LINE__, "seed " + std::to_string(seed) + " step " + std::to_string(step) + " mode " + std::to_string(static_cast<int>(mode)) +
					" frame " + std::to_string(f.width()) + "x" + std::to_string(f.height()) + ": statics: " + a + " / dynamics: " + b);
				return;
			}
			++th::checks();
		}
	}
}

TEST(the_drawing_survives_panels_far_smaller_than_the_model_would_ever_make) {
	// The layout does not care about the panel's minimum size; the chrome must not draw nonsense either.
	const double sizes[] = {1, 2, 3, 5, 8, 13, 14, 15, 21, 30, 34, 55, 89, 144, 233};
	long cases = 0;
	for (const double w : sizes) {
		for (const double h : sizes) {
			for (const Mode mode : {Mode::Pip, Mode::Fullscreen, Mode::Window}) {
				for (const bool collapsed : {false, true}) {
					const Grip grips[] = {Grip::N, Grip::S, Grip::E, Grip::W, Grip::NE, Grip::NW, Grip::SE, Grip::SW};
					for (int variant = 0; variant < 16; ++variant) {   // each grip, without and with the LIVE button
						const Grip grip = grips[variant % 8];
						const bool live = variant >= 8;
						Rig r;
						r.in.layout = computeLayout(Rect{10, 20, 10 + w, 20 + h}, PanelConfig{}, LayoutOptions{mode, collapsed, true, live});
						r.in.transport.live = live ? static_cast<LiveState>(1 + variant % 3) : LiveState::Off;
						r.in.transport.liveBehindMs = 12'345;
						r.in.transport.loop = live;
						r.in.mode = mode;
						r.in.collapsed = collapsed;
						r.in.tooltip = "Open the recording again";
						r.in.tooltipAt = Vec2{10 + w * 0.5, 20 + h * 0.5};
						r.in.overlay = Overlay{Overlay::Kind::Loading, "Opening the recording", 0.3};
						r.in.grip = grip;
						r.withModel({60'000}, {1000, 30'000}, std::vector<std::uint16_t>(20, 4));
						r.update();
						const Rect f = r.in.layout.frame;
						const std::string a = validate(r.ch.statics(), f), b = validate(r.ch.dynamics(), f);
						if (!a.empty() || !b.empty()) {
							th::report(__FILE__, __LINE__, std::to_string(w) + "x" + std::to_string(h) + " mode " + std::to_string(static_cast<int>(mode)) +
								(collapsed ? " collapsed" : "") + " grip " + std::to_string(static_cast<int>(grip)) + (live ? " live" : "") + ": statics: " + a + " / dynamics: " + b);
							return;
						}
						++cases;
					}
				}
			}
		}
	}
	CHECK(cases > 8000);
}

// ---- Phase 7: the LIVE button and the loop mark ----

TEST(the_live_badge_is_red_while_following_amber_while_catching_up_and_a_button_with_a_red_dot_when_it_is_somewhere_else) {
	Rig base;
	base.live(LiveState::Detached);
	base.update();
	const Rgba plainFill = fillOf(base.ch.statics(), base.in.layout.rect(Widget::Faster));   // an ordinary button
	const DrawOp* plainText = textIn(base.ch.statics(), base.in.layout.rect(Widget::Speed));
	REQUIRE(plainText != nullptr);
	for (const LiveState st : {LiveState::Following, LiveState::CatchingUp, LiveState::Detached}) {
		Rig r;
		r.live(st, 5000);
		r.update();
		REQUIRE(r.in.layout.visible(Widget::Live));
		const Rect b = r.in.layout.rect(Widget::Live);
		const Rgba fill = fillOf(r.ch.statics(), b);
		const DrawOp* t = textIn(r.ch.statics(), b);
		REQUIRE(t != nullptr);
		CHECK_EQ(t->text, "LIVE");
		int platesOnIt = 0;   // nothing is drawn over the badge: one plate, then the word (and the dot)
		for (const DrawOp& o : r.ch.statics())
			if (o.kind == DrawOp::Kind::Rect && o.box == b) ++platesOnIt;
		CHECK_EQ(platesOnIt, 1);
		const auto inside = opsInside(r.ch.statics(), b);
		const int dots = countKind(inside, DrawOp::Kind::Dot);
		if (st == LiveState::Following) {
			CHECK(reddish(fill));
			CHECK(luminance(t->fill) > 700);   // white on red
			CHECK_EQ(dots, 0);
		} else if (st == LiveState::CatchingUp) {
			CHECK(amberish(fill));
			CHECK(luminance(t->fill) < 200);   // dark on amber
			CHECK_EQ(dots, 0);
		} else {
			CHECK(fill == plainFill);   // not lit: it looks like the buttons around it ...
			CHECK(t->fill == plainText->fill);
			REQUIRE_EQ(dots, 1);   // ... with the red dot that says what it does
			for (const DrawOp* o : inside) {
				if (o->kind != DrawOp::Kind::Dot) continue;
				CHECK(reddish(o->fill));
				CHECK(o->p[0].x + o->radius <= t->box.x0 + kEps);   // the dot is left of the word, not under it
				CHECK(std::fabs(o->p[0].y - b.center().y) < kEps);  // and in the middle of the button
			}
		}
	}
}

TEST(the_live_badge_lights_up_under_the_pointer_and_is_dim_when_nothing_is_open) {
	for (const LiveState st : {LiveState::Following, LiveState::CatchingUp, LiveState::Detached}) {
		Rig r;
		r.live(st);
		r.update();
		const Rect b = r.in.layout.rect(Widget::Live);
		const Rgba normal = fillOf(r.ch.statics(), b);
		r.in.hover = Widget::Live;
		r.update();
		const Rgba hover = fillOf(r.ch.statics(), b);
		r.in.pressed = Widget::Live;
		r.update();
		const Rgba pressed = fillOf(r.ch.statics(), b);
		CHECK(!(normal == hover));
		CHECK(!(hover == pressed));
		CHECK(!(normal == pressed));
		if (st == LiveState::Following) CHECK(reddish(normal) && reddish(hover) && reddish(pressed));   // lit or not, red stays red
		if (st == LiveState::CatchingUp) CHECK(amberish(normal) && amberish(hover) && amberish(pressed));
		// nothing open: nothing to follow, and the pointer does not wake it
		r.in.hover = Widget::None;
		r.in.pressed = Widget::None;
		r.in.hasSession = false;
		r.update();
		const Rgba off = fillOf(r.ch.statics(), b);
		CHECK(!reddish(off) && !amberish(off));
		CHECK(luminance(off) < luminance(normal) || st == LiveState::Detached);
		r.in.hover = Widget::Live;
		r.update();
		CHECK(fillOf(r.ch.statics(), b) == off);
		// ... and it looks like every other button that has nothing to do: their fill and ink, and no dot that says what it would do
		const Rect speed = r.in.layout.rect(Widget::Speed);
		REQUIRE(r.in.layout.visible(Widget::Speed));
		CHECK(off == fillOf(r.ch.statics(), speed));
		const DrawOp* liveText = textIn(r.ch.statics(), b);
		const DrawOp* speedText = textIn(r.ch.statics(), speed);
		REQUIRE(liveText != nullptr);
		REQUIRE(speedText != nullptr);
		CHECK(liveText->fill == speedText->fill);
		CHECK_EQ(countKind(opsInside(r.ch.statics(), b), DrawOp::Kind::Dot), 0);
	}
}

TEST(a_recording_that_is_not_being_written_has_no_live_badge_and_keeps_fit_and_reload) {
	Rig r;
	r.update();
	CHECK(!r.in.layout.visible(Widget::Live));
	CHECK(findText(r.ch.statics(), "LIVE") == nullptr);
	CHECK(findText(r.ch.statics(), "fit") != nullptr);
	Rig l;
	l.live(LiveState::Following);
	l.update();
	CHECK(findText(l.ch.statics(), "LIVE") != nullptr);
	CHECK(findText(l.ch.statics(), "fit") == nullptr);
	CHECK_EQ(countKind(opsInside(l.ch.statics(), l.in.layout.frame), DrawOp::Kind::Dot), 0);   // no red dot while it is red all over
	// every button of a live panel has a face, and nothing of it spills out of the button
	for (const LiveState st : kLiveStates) {
		if (st == LiveState::Off) continue;
		for (const Mode mode : {Mode::Pip, Mode::Fullscreen, Mode::Window}) {
			for (const double sw : {200.0, 320.0, 569.0, 1280.0}) {
				Rig q(mode, false, Size{sw, 360});
				q.live(st, 4000);
				q.update();
				const DrawList& L = q.ch.statics();
				for (const Widget w : kLiveButtons) {
					if (!q.in.layout.visible(w)) continue;
					const Rect box = q.in.layout.rect(w);
					CHECK(!opsInside(L, box).empty());
					for (const DrawOp& o : L) {
						if (o.kind == DrawOp::Kind::Rect && o.box == box) continue;
						if (!touches(o, box) || containedIn(o, box)) continue;
						const bool surface = o.kind == DrawOp::Kind::Rect && o.box.width() > box.width() && o.box.height() >= box.height();
						CHECK(surface);
					}
				}
			}
		}
	}
}

TEST(the_play_button_carries_a_thin_blue_line_below_its_icon_while_the_loop_is_on) {
	for (const bool playing : {false, true}) {
		Rig r;
		r.in.transport.playing = playing;
		r.update();
		const Rect play = r.in.layout.rect(Widget::Play);
		auto lines = [&](Rig& x) {
			std::vector<const DrawOp*> v;
			for (const DrawOp* o : opsInside(x.ch.statics(), play))
				if (o->kind == DrawOp::Kind::Line) v.push_back(o);
			return v;
		};
		CHECK(lines(r).empty());
		r.in.transport.loop = true;
		CHECK(r.update().statics);
		const auto on = lines(r);
		REQUIRE_EQ(on.size(), 1u);
		const DrawOp& ln = *on[0];
		CHECK_EQ(ln.width, 1.5);
		CHECK(bluish(ln.fill));
		CHECK_EQ(ln.p[0].y, ln.p[1].y);   // level
		CHECK(ln.p[0].x > play.x0 && ln.p[1].x < play.x1);
		CHECK(ln.p[0].y < play.center().y);
		// under the icon, not through it and not touching it: everything else in the button is above the line, with a gap
		const double top = ln.p[0].y + ln.width * 0.5;
		CHECK(ln.p[0].y - ln.width * 0.5 >= play.y0 + 0.5);   // and the line is inside the button with room to spare
		for (const DrawOp* o : opsInside(r.ch.statics(), play)) {
			if (o == &ln) continue;
			if (o->kind == DrawOp::Kind::Poly)
				for (std::uint8_t i = 0; i < o->n; ++i) CHECK(o->p[i].y >= top + 0.5);
			if (o->kind == DrawOp::Kind::Rect) CHECK(o->box.y0 >= top + 0.5 - kEps);
		}
		r.in.transport.loop = false;
		CHECK(r.update().statics);
		CHECK(lines(r).empty());
	}
}

TEST(the_live_and_play_tooltips_follow_the_state) {
	Rig r;
	r.live(LiveState::Following, 1500);
	CHECK_EQ(widgetTip(Widget::Live, r.in), "Live: following the recording as it is made");
	r.in.transport.live = LiveState::CatchingUp;
	r.in.transport.liveBehindMs = 65'000;
	CHECK_EQ(widgetTip(Widget::Live, r.in), "Catching up with the recording: 1:05 behind");
	r.in.transport.live = LiveState::Detached;
	r.in.transport.liveBehindMs = 3427;
	CHECK_EQ(widgetTip(Widget::Live, r.in), "Go live (0:03 behind)");
	r.in.transport.liveBehindMs = 3'700'000;
	CHECK_EQ(widgetTip(Widget::Live, r.in), "Go live (1:01:40 behind)");
	r.in.transport.live = LiveState::Off;
	CHECK(widgetTip(Widget::Live, r.in).empty());   // nothing to say about a button that is not there
	r.in.transport.loop = true;
	CHECK_EQ(widgetTip(Widget::Play, r.in), "Play (looping)");
	r.in.transport.playing = true;
	CHECK_EQ(widgetTip(Widget::Play, r.in), "Pause (looping)");
	r.in.transport.loop = false;
	CHECK_EQ(widgetTip(Widget::Play, r.in), "Pause");
}

TEST(the_live_state_the_loop_and_the_live_button_redraw_the_static_part_and_the_distance_alone_redraws_nothing) {
	struct Change {
		const char* what;
		void (*apply)(ChromeInput&);
	};
	static const Change changes[] = {
		{"the live state", [](ChromeInput& in) { in.transport.live = LiveState::CatchingUp; }},
		{"the live state going away", [](ChromeInput& in) { in.transport.live = LiveState::Off; }},
		{"the loop", [](ChromeInput& in) { in.transport.loop = true; }},
		{"the LIVE button being there", [](ChromeInput& in) { in.layout.items[static_cast<int>(Widget::Live)].visible = false; }},
	};
	for (const Change& c : changes) {
		Rig r;
		r.live(LiveState::Following, 2000);
		r.update();
		ChromeInput next = r.in;
		c.apply(next);
		const std::uint64_t s0 = r.ch.staticRevision();
		const Chrome::Changed got = r.ch.update(next);
		if (!got.statics) th::report(__FILE__, __LINE__, std::string("a change in ") + c.what + " did not redraw the static part");
		if (r.ch.staticRevision() == s0) th::report(__FILE__, __LINE__, std::string("a change in ") + c.what + " did not move the static revision");
		const Chrome::Changed again = r.ch.update(next);
		if (again.statics || again.dynamics) th::report(__FILE__, __LINE__, std::string("an unchanged input after a change in ") + c.what + " redrew something");
	}
	// how far behind it is only shows in the tip, and the tip is a text of its own
	Rig r;
	r.live(LiveState::Detached, 2000);
	r.update();
	ChromeInput next = r.in;
	next.transport.liveBehindMs = 9000;
	const Chrome::Changed none = r.ch.update(next);
	CHECK(!none.statics && !none.dynamics);
	next.tooltip = widgetTip(Widget::Live, next);
	next.tooltipAt = r.in.layout.rect(Widget::Live).center();
	const Chrome::Changed tip = r.ch.update(next);
	CHECK(tip.dynamics);
	CHECK(!tip.statics);
	CHECK(findText(r.ch.dynamics(), "Go live (0:09 behind)") != nullptr);
}

TEST(the_time_text_keeps_clear_of_the_live_button_and_every_other_button) {
	int shown = 0;
	for (const LiveState st : {LiveState::Following, LiveState::Detached}) {
		for (const Mode mode : {Mode::Pip, Mode::Fullscreen, Mode::Window}) {
			for (const double sw : {200.0, 240.0, 320.0, 569.0, 1280.0}) {
				Rig r(mode, false, Size{sw, 360});
				r.live(st);
				r.update();
				for (const DrawOp& o : r.ch.dynamics()) {
					if (o.kind != DrawOp::Kind::Text || o.text.find(':') == std::string::npos || o.text.find("REC") != std::string::npos) continue;
					++shown;
					for (const Widget w : kLiveButtons)
						if (r.in.layout.visible(w)) CHECK(!o.box.intersects(r.in.layout.rect(w)));
				}
			}
		}
	}
	CHECK(shown > 10);   // the check above is not about nothing
}

TEST(skip_afk_looks_switched_on_even_while_the_pointer_is_over_it) {
	PanelModel p;
	p.setScreen(Size{1200, 800});
	p.setMode(Mode::Fullscreen);
	Rig r(p);
	LayoutOptions opt;
	opt.mode = p.mode();
	opt.skipAfkButton = true;
	r.in.layout = computeLayout(p.frame(), r.cfg, opt);
	REQUIRE(r.in.layout.visible(Widget::SkipAfk));
	const Rect button = r.in.layout.rect(Widget::SkipAfk);
	r.in.hover = Widget::SkipAfk;  // where the pointer is right after a click

	const auto look = [&](bool on) {
		r.in.transport.skipIdle = on;
		Chrome c;
		c.update(r.in);
		std::vector<DrawOp> ops;
		for (const DrawList* list : {&c.statics(), &c.dynamics()})
			for (const DrawOp& op : *list) {
				const Rect at = op.kind == DrawOp::Kind::Line ? Rect{op.p[0].x, op.p[0].y, op.p[1].x, op.p[1].y} : op.box;
				if ((op.kind == DrawOp::Kind::Rect || op.kind == DrawOp::Kind::Line) && within(at, button)) ops.push_back(op);
			}
		return ops;
	};
	const std::vector<DrawOp> on = look(true), off = look(false);
	REQUIRE(!on.empty());
	REQUIRE(!off.empty());
	CHECK(!(on.front().fill == off.front().fill));  // another fill, hovered or not
	CHECK(on.size() == off.size() + 1);             // and the mark under the word
}
