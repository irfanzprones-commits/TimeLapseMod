// Phase 6 test: a bookmark made while recording, all the way to the viewer's bookmark keys. The fake editor drives the REAL recorder
// (the one that handles the "add a bookmark" hotkey in the game), the recorder writes a real .gdtl (in memory), the replay engine
// opens that file, and the viewer's keys jump to the marks. What the picture then shows must be the level as the editor had it.
#include <string>
#include <vector>

#include "core/ui/viewer.hpp"
#include "fake_editor.hpp"
#include "harness.hpp"
#include "ui_rig.hpp"

using namespace ltl;
using namespace ltl::ui;

namespace {

struct Session {
	ut::FakeHost host;
	ut::Playback p;
	Viewer v;
	double now = 50000.0;
	double seekClock = 0.0;

	explicit Session(std::unique_ptr<replay::ReplayEngine> e) : p(ut::smallScript(1)), v(host, ViewerConfig{}) {
		p.useEngine(std::move(e));
		v.setScreen(Size{569.0, 320.0});
		v.open();
		v.attach(*p.view, [this] { return seekClock; });
	}
	void frame(double dt = 16.0) {
		now += dt;
		v.beforeFrame(now);
		p.last = p.view->frame(view::FrameInput{dt, now, p.vp});
		v.afterFrame(p.last);
		(void)v.chrome(now);   // the host draws the viewer every frame; that is when the time-line model is brought up to date
	}
	// Frames until the picture has caught up with the engine.
	bool settle(int limit = 600) {
		for (int i = 0; i < limit; ++i) {
			frame();
			if (p.last.idle && !(v.session() && v.session()->seekPending())) return true;
		}
		return false;
	}
	std::vector<std::string> shownObjects() const { return fake::canonicalObjects(p.engine->state()); }
};

TEST(a_bookmark_made_while_recording_is_found_by_the_bookmark_keys_and_shows_the_level_as_it_was_then) {
	fake::Rig rig;
	rig.fill(12);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.advance(1000);
	rig.ed.placeOne(fake::makeObject(1, 105, 105));
	rig.ed.advance(1500);
	rig.ed.select({rig.ed.order.back()});
	rig.ed.drag(60, 0);
	rig.ed.advance(2000);
	rig.recorder->bookmark("before the boss");
	const std::vector<std::string> atFirst = rig.ed.canonicalObjects();

	rig.ed.advance(3 * 60 * 60 * 1000);   // away from the editor for three hours: a very long quiet stretch right after the mark
	rig.ed.placeOne(fake::makeObject(2, 300, 105));
	rig.ed.advance(1200);
	rig.ed.select({rig.ed.order[0]});
	rig.ed.deleteSelected();
	rig.ed.advance(1000);
	rig.recorder->bookmark("after the boss");
	const std::vector<std::string> atSecond = rig.ed.canonicalObjects();
	rig.ed.advance(1500);
	rig.recorder->endSession(gdtl::SessionEndReason::SavedAndExited);
	REQUIRE(atFirst != atSecond);

	auto opened = replay::ReplayEngine::createFromFile(rp::readerOf(rig.file), {});
	REQUIRE_OK(opened);
	Session s(std::move(*opened));
	const auto& marks = s.p.engine->timeline().bookmarks;
	REQUIRE_EQ(marks.size(), 2u);
	CHECK_EQ(marks[0].label, "before the boss");
	CHECK_EQ(marks[1].label, "after the boss");
	REQUIRE(marks[1].rt > marks[0].rt + 3 * 60 * 60 * 1000);

	// the viewer's time line has a mark for each, in order, and the three hours take very little room
	s.frame();
	const ScrubberModel& m = s.v.scrubber();
	REQUIRE_EQ(m.bookmarks.size(), 2u);
	CHECK(m.bookmarks[0].x < m.bookmarks[1].x);

	auto landsOn = [&](std::size_t which, const std::vector<std::string>& level) {
		const std::uint64_t at = s.p.engine->position().recording;
		CHECK(at >= marks[which].rt);
		CHECK(at <= marks[which].rt + 500);   // not somewhere in the middle of the quiet stretch
		CHECK(s.settle());
		CHECK_EQ(s.p.check(), "");
		CHECK(s.shownObjects() == level);
	};

	CHECK(s.v.action(Action::NextBookmark));
	s.frame();
	landsOn(0, atFirst);
	CHECK(s.v.action(Action::NextBookmark));
	s.frame();
	landsOn(1, atSecond);
	CHECK(s.v.action(Action::PreviousBookmark));   // from just past the second mark: the second mark itself is "here", so this goes to the first
	s.frame();
	landsOn(0, atFirst);
	CHECK(s.v.action(Action::NextBookmark));
	s.frame();
	landsOn(1, atSecond);

	// and a click on the mark's tick on the time line (the pointer path) lands where the mark is too
	const Vec2 tick{s.v.ui().layout().track.x0 + m.bookmarks[0].x, s.v.ui().layout().track.center().y};
	s.now += 1000;
	CHECK(s.v.pointerDown(tick, s.now));
	CHECK(s.v.pointerUp(tick, s.now));
	CHECK(s.settle());
	const std::uint64_t clicked = s.p.engine->position().recording;
	CHECK(clicked + 1500 >= marks[0].rt);
	CHECK(clicked <= marks[0].rt + 1500);
	CHECK_EQ(s.p.check(), "");
}

TEST(a_recording_with_no_bookmark_has_nothing_for_the_bookmark_keys_to_find) {
	fake::Rig rig;
	rig.fill(6);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.advance(1000);
	rig.ed.placeOne(fake::makeObject(1, 105, 105));
	rig.ed.advance(1500);
	rig.recorder->endSession(gdtl::SessionEndReason::SavedAndExited);
	auto opened = replay::ReplayEngine::createFromFile(rp::readerOf(rig.file), {});
	REQUIRE_OK(opened);
	Session s(std::move(*opened));
	CHECK(s.p.engine->timeline().bookmarks.empty());
	s.frame();
	CHECK(s.v.scrubber().bookmarks.empty());
	const std::uint64_t before = s.p.engine->position().recording;
	CHECK(s.v.action(Action::NextBookmark));
	CHECK(s.v.action(Action::PreviousBookmark));
	s.frame();
	CHECK_EQ(s.p.engine->position().recording, before);
	CHECK(s.settle());
	CHECK_EQ(s.p.check(), "");
}

} // namespace
