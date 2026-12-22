// Phase 6 tests: the viewer's transport (ViewerSession) on a real replay engine and a view on a fake scene port.
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>
#include "core/replay/source.hpp"
#include "core/ui/session.hpp"
#include "harness.hpp"
#include "rng.hpp"
#include "ui_rig.hpp"

using namespace ltl;
using namespace ltl::ui;
using ut::FlakyRig;
using ut::FlakySession;

namespace {

bool near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) <= eps; }

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

// Frames until the scene has caught up with the replay (the oracle only judges an idle scene).
bool settle(ut::Playback& p, int limit = 400) {
	for (int i = 0; i < limit; ++i) {
		p.frame();
		if (p.last.idle) return true;
	}
	return false;
}

// A script of one session whose n-th bookmark sits in the middle of an idle stretch of `gapMs`: everything after it is later by that much.
sim::Script withLongIdleAroundBookmark(sim::Script sc, std::size_t nth, std::uint64_t gapMs) {
	std::size_t seen = 0;
	for (std::size_t i = 0; i < sc.steps.size(); ++i) {
		sim::Step& s = sc.steps[i];
		if (s.isKeyframe || !std::holds_alternative<gdtl::Bookmark>(s.event.payload)) continue;
		if (seen++ != nth) continue;
		s.event.t += gapMs / 2;
		for (std::size_t k = i + 1; k < sc.steps.size(); ++k) {
			if (sc.steps[k].isKeyframe) sc.steps[k].t += gapMs;
			else sc.steps[k].event.t += gapMs;
		}
		break;
	}
	return sc;
}

} // namespace

// ---- play, speed, fit ----

TEST(play_and_pause_drive_the_clock_and_the_playhead_follows) {
	ut::Playback p(ut::smallScript(1));
	ViewerSession& s = p.makeSession();
	CHECK(!s.transport().playing);
	s.togglePlay();
	CHECK(s.transport().playing);
	CHECK(p.engine->clock().playing());
	p.frames_(30);
	const double after = p.fraction();
	CHECK(after > 0.0);
	CHECK(near(s.transport().fraction, after));
	s.togglePlay();
	CHECK(!s.transport().playing);
	p.frames_(10);
	CHECK_EQ(p.fraction(), after);  // paused: it does not move
	CHECK(settle(p));
	CHECK_EQ(p.check(), "");
}

TEST(the_speed_buttons_walk_the_ladder_and_reset_goes_back_to_normal) {
	ut::Playback p(ut::smallScript(2));
	ViewerSession& s = p.makeSession();
	CHECK_EQ(s.transport().speed, 1.0);
	s.speedUp();
	CHECK_EQ(s.transport().speed, 2.0);
	s.speedUp();
	CHECK_EQ(s.transport().speed, 4.0);
	s.slowDown();
	CHECK_EQ(s.transport().speed, 2.0);
	s.resetSpeed();
	CHECK_EQ(s.transport().speed, 1.0);
	for (int i = 0; i < 20; ++i) s.slowDown();
	CHECK_EQ(s.transport().speed, 0.25);
	for (int i = 0; i < 20; ++i) s.speedUp();
	CHECK_EQ(s.transport().speed, 64.0);
}

TEST(fit_plays_the_whole_recording_in_the_wanted_time_and_a_speed_change_leaves_it) {
	ut::Playback p(ut::smallScript(3));
	const double total = p.total();
	REQUIRE(total > 4000.0);
	SessionConfig cfg;
	cfg.fitTargetMs = static_cast<std::uint64_t>(total / 4.0);
	ViewerSession& s = p.makeSession(cfg);
	CHECK(!s.transport().fitting);
	s.toggleFit();
	TransportInfo t = s.transport();
	CHECK(t.fitting);
	CHECK(!t.fitSaturated);
	CHECK(near(t.speed, 4.0, 1e-2));
	CHECK_EQ(t.fitTargetMs, cfg.fitTargetMs);
	s.toggleFit();
	CHECK(!s.transport().fitting);
	s.toggleFit();
	CHECK(s.transport().fitting);
	s.speedUp();  // choosing a speed by hand leaves fit mode
	CHECK(!s.transport().fitting);
	// a target the speed range cannot reach says so
	SessionConfig tight;
	tight.fitTargetMs = 1;
	s.setConfig(tight);
	s.toggleFit();
	t = s.transport();
	CHECK(t.fitting);
	CHECK(t.fitSaturated);
	CHECK_EQ(t.speed, 64.0);
}

TEST(play_at_the_end_of_a_finished_recording_starts_again_from_the_start) {
	ut::Playback p(ut::smallScript(4));
	ViewerSession& s = p.makeSession();
	REQUIRE_OK(p.view->seekFraction(1.0));
	CHECK(settle(p));
	CHECK(p.engine->position().atEnd);
	CHECK(!s.transport().playing);
	CHECK(s.transport().atEnd);
	s.togglePlay();
	CHECK(s.transport().playing);
	CHECK(p.fraction() < 0.01);  // at the start again, at once
	CHECK(!s.transport().atEnd);
	p.frames_(20);
	CHECK(p.fraction() > 0.0);
	CHECK(settle(p));
	CHECK_EQ(p.check(), "");     // and the picture followed the jump
}

// ---- dragging the time line ----

TEST(a_drag_pauses_the_clock_seeks_while_it_goes_and_resumes_where_it_ends) {
	ut::Playback p(ut::smallScript(5));
	ViewerSession& s = p.makeSession();
	s.togglePlay();
	p.frames_(5);
	s.scrubBegin();
	CHECK(s.scrubbing());
	CHECK(!p.engine->clock().playing());
	CHECK(s.transport().playing);      // the button keeps saying "playing"
	CHECK(s.transport().scrubbing);
	s.scrubTo(0.5);
	CHECK(near(s.transport().fraction, 0.5));  // the wish shows at once, before any seek
	CHECK(s.seekPending());
	p.frame();
	CHECK(near(p.fraction(), 0.5));
	CHECK(!s.seekPending());
	s.scrubTo(0.25);
	s.scrubTo(0.3);
	p.frame();
	CHECK(near(p.fraction(), 0.3));
	CHECK(!p.engine->clock().playing());  // still dragging: still paused
	s.scrubEnd(0.7);
	CHECK(!s.scrubbing());
	CHECK(s.transport().playing);         // until the final seek is done
	p.frame();
	const double tol = 40.0 / p.total();  // the frame after the seek plays a little
	CHECK(std::fabs(p.fraction() - 0.7) < tol);
	CHECK(p.engine->clock().playing());
	CHECK(s.transport().playing);
	CHECK(settle(p));
	CHECK_EQ(p.check(), "");
}

TEST(a_drag_that_ends_at_the_end_does_not_start_the_recording_again) {
	ut::Playback p(ut::smallScript(6));
	ViewerSession& s = p.makeSession();
	s.togglePlay();
	p.frames_(3);
	s.scrubBegin();
	s.scrubTo(1.0);
	p.frame();
	s.scrubEnd(1.0);
	p.frames_(4);
	CHECK(!p.engine->clock().playing());
	CHECK(!s.transport().playing);
	CHECK(near(p.fraction(), 1.0));
	CHECK(s.transport().atEnd);
}

TEST(a_drag_that_began_while_paused_leaves_the_clock_paused) {
	ut::Playback p(ut::smallScript(7));
	ViewerSession& s = p.makeSession();
	s.scrubBegin();
	CHECK(!s.transport().playing);
	s.scrubTo(0.4);
	p.frame();
	s.scrubEnd(0.6);
	p.frames_(3);
	CHECK(!p.engine->clock().playing());
	CHECK(!s.transport().playing);
	CHECK(near(p.fraction(), 0.6));
}

TEST(the_play_button_is_ignored_during_a_drag_and_means_pause_between_its_end_and_the_final_seek) {
	ut::Playback p(ut::smallScript(8));
	ViewerSession& s = p.makeSession();
	s.togglePlay();
	s.scrubBegin();
	s.togglePlay();
	CHECK(s.scrubbing());
	CHECK(s.transport().playing);  // the press did nothing
	s.scrubTo(0.4);
	s.scrubEnd(0.4);
	CHECK(s.transport().playing);  // the final seek is still to come
	s.togglePlay();                // "pause"
	CHECK(!s.transport().playing);
	p.frames_(3);
	CHECK(!p.engine->clock().playing());  // it stayed paused
	CHECK(near(p.fraction(), 0.4));       // but the final seek was made
}

TEST(a_second_begin_does_not_forget_that_the_clock_was_playing_and_stray_drag_calls_do_nothing) {
	ut::Playback p(ut::smallScript(9));
	ViewerSession& s = p.makeSession();
	// stray calls without a drag
	s.scrubTo(0.5);
	s.scrubEnd(0.5);
	CHECK(!s.seekPending());
	CHECK(!s.scrubbing());
	p.frames_(3);
	CHECK_EQ(s.seeks(), 0u);
	CHECK_EQ(p.fraction(), 0.0);
	// a begin on a begin
	s.togglePlay();
	s.scrubBegin();
	s.scrubBegin();
	s.scrubTo(kNaN);   // nonsense is ignored
	CHECK(!s.seekPending());
	s.scrubTo(0.2);
	s.scrubEnd(kNaN);  // the end without a position ends where the last one went
	p.frames_(2);
	CHECK(p.engine->clock().playing());
	CHECK(std::fabs(p.fraction() - 0.2) < 80.0 / p.total());
}

TEST(a_new_governor_ends_the_drag_and_forgets_the_wish) {
	ut::Playback p(ut::smallScript(10));
	ViewerSession& s = p.makeSession();
	s.scrubBegin();
	s.scrubTo(0.5);
	CHECK(s.seekPending());
	SessionConfig c;
	c.governor.costFactor = 3.0;  // the governor starts over: what it knew is gone
	s.setConfig(c);
	CHECK(!s.scrubbing());
	CHECK(!s.seekPending());
	p.frames_(3);
	CHECK_EQ(s.seeks(), 0u);
	CHECK_EQ(p.fraction(), 0.0);
}

TEST(new_settings_do_not_disturb_a_drag_or_a_seek_on_its_way) {
	ut::Playback p(ut::smallScript(10));
	ViewerSession& s = p.makeSession();
	s.togglePlay();
	s.scrubBegin();
	s.scrubTo(0.5);
	CHECK(s.seekPending());
	SessionConfig c;
	c.fitTargetMs = 12'000;
	c.jumpMs = 9'000.0;
	c.live.lagMs = 2000.0;
	s.setConfig(c);  // the numbers are read when they are used; the drag goes on
	CHECK(s.scrubbing());
	CHECK(s.seekPending());
	CHECK_EQ(s.config().fitTargetMs, std::uint64_t{12'000});
	s.scrubEnd(0.5);
	p.frames_(4);
	CHECK(!s.scrubbing());
	CHECK(p.engine->clock().playing());  // the clock was resumed when the drag ended
	CHECK(std::fabs(p.fraction() - 0.5) < 200.0 / p.total());
}

// ---- the governor in the session ----

TEST(at_most_one_seek_per_frame_however_many_wishes_arrive) {
	ut::Playback p(ut::smallScript(11));
	ViewerSession& s = p.makeSession();
	Rng rng(11);
	s.scrubBegin();
	for (int frame = 0; frame < 60; ++frame) {
		for (int k = 0; k < 20; ++k) s.scrubTo(static_cast<double>(rng.below(1001)) / 1000.0);
		const std::uint64_t before = s.seeks();
		p.frame();
		CHECK(s.seeks() - before <= 1);
	}
	s.scrubEnd(0.123456);  // (not a position the random wishes can have been)
	const std::uint64_t before = s.seeks();
	p.frame();
	CHECK_EQ(s.seeks() - before, 1u);
	CHECK(near(p.fraction(), 0.123456));
}

TEST(a_slow_seek_makes_the_next_one_wait_and_the_end_of_a_drag_does_not_wait) {
	ut::Playback p(ut::smallScript(12));
	ViewerSession& s = p.makeSession();
	p.seekCostMs = 20.0;  // every seek appears to take 20 ms: the next one waits 2 x 20 ms
	s.scrubBegin();
	for (int frame = 0; frame < 100; ++frame) {
		s.scrubTo(static_cast<double>((frame * 37) % 1000) / 1000.0);
		p.frame(16.0);
	}
	// one seek per 20 + 40 ms of the 16 ms frames: every fourth frame
	CHECK(s.seeks() >= 24 && s.seeks() <= 26);
	CHECK(near(s.lastSeekMs(), 20.0));
	// the end of the drag seeks at the very next frame, though a seek was just made
	s.scrubTo(0.9);
	p.frame(1.0);
	const std::uint64_t before = s.seeks();
	s.scrubEnd(0.123);
	p.frame(1.0);
	CHECK_EQ(s.seeks(), before + 1);
	CHECK(near(p.fraction(), 0.123));
	CHECK(!s.seekPending());
}

// ---- jumps and bookmarks ----

TEST(jumps_add_up_between_frames_and_land_in_one_seek) {
	ut::Playback p(ut::smallScript(13));
	ViewerSession& s = p.makeSession();
	const double total = p.total();
	REQUIRE(total > 20'000.0);
	s.jump(5000);
	s.jump(5000);
	s.jump(5000);
	CHECK(near(s.transport().fraction, 15'000.0 / total));  // the wish shows at once
	std::uint64_t before = s.seeks();
	p.frame();
	CHECK_EQ(s.seeks() - before, 1u);
	CHECK(near(p.fraction(), 15'000.0 / total));
	s.jump(-5000);
	s.jump(-5000);
	p.frame();
	CHECK(near(p.fraction(), 5000.0 / total));
	// both ends stop a jump
	s.jump(-1e12);
	p.frame();
	CHECK_EQ(p.fraction(), 0.0);
	s.jump(1e12);
	p.frame();
	CHECK_EQ(p.fraction(), 1.0);
	// nonsense is ignored
	before = s.seeks();
	s.jump(kNaN);
	s.jump(kInf);
	s.jump(-kInf);
	p.frames_(2);
	CHECK_EQ(s.seeks(), before);
	CHECK(!s.seekPending());
	// a jump while dragging is ignored: the drag decides
	s.scrubBegin();
	s.jump(5000);
	s.goToStart();
	s.nextBookmark();
	CHECK(!s.seekPending());
	s.scrubEnd(kNaN);
}

TEST(go_to_start_and_go_to_end_work_while_playing_too) {
	ut::Playback p(ut::smallScript(14));
	ViewerSession& s = p.makeSession();
	s.togglePlay();
	p.frames_(10);
	s.goToEnd();
	p.frame();
	CHECK(p.engine->position().atEnd);
	CHECK(s.transport().atEnd);
	s.goToStart();
	p.frame();
	CHECK(p.fraction() < 40.0 / p.total());
	CHECK(!s.transport().atEnd);
	CHECK(settle(p));
	CHECK_EQ(p.check(), "");
}

TEST(next_and_previous_bookmark_visit_every_bookmark_once_in_order) {
	int ran = 0;
	for (std::uint64_t seed = 1; seed < 60 && ran < 3; ++seed) {
		ut::Playback p(ut::withBookmarks(ut::smallScript(seed), 4));
		const auto& marks = p.engine->timeline().bookmarks;
		if (marks.size() != 4) continue;
		bool apart = true;
		for (std::size_t i = 0; i + 1 < marks.size(); ++i) apart = apart && marks[i + 1].rt > marks[i].rt + 1500;
		if (!apart) continue;
		++ran;
		ViewerSession& s = p.makeSession();
		std::vector<std::uint64_t> rts;
		for (const auto& m : marks) rts.push_back(m.rt);
		CHECK_EQ(s.transport().bookmarks, 4u);
		// forwards: each press lands just past the next bookmark
		for (std::size_t i = 0; i < rts.size(); ++i) {
			s.nextBookmark();
			p.frame();
			const std::uint64_t at = p.engine->position().recording;
			CHECK(at >= rts[i]);
			if (i + 1 < rts.size()) CHECK(at < rts[i + 1]);
			CHECK(at < rts[i] + 1000);
		}
		// after the last one there is nothing more
		const std::uint64_t seeks = s.seeks();
		s.nextBookmark();
		p.frames_(2);
		CHECK_EQ(s.seeks(), seeks);
		CHECK(!s.seekPending());
		// backwards: the press right after arriving goes on to the one before, not back to the same
		for (std::size_t i = rts.size() - 1; i-- > 0;) {
			s.previousBookmark();
			p.frame();
			const std::uint64_t at = p.engine->position().recording;
			CHECK(at >= rts[i]);
			CHECK(at < rts[i + 1]);
		}
		const std::uint64_t seeks2 = s.seeks();
		s.previousBookmark();
		p.frames_(2);
		CHECK_EQ(s.seeks(), seeks2);
		CHECK(settle(p));
		CHECK_EQ(p.check(), "");
	}
	CHECK(ran >= 1);
}

TEST(bookmark_keys_pressed_between_frames_move_on_instead_of_waiting_for_each_seek) {
	int ran = 0;
	for (std::uint64_t seed = 1; seed < 60 && ran < 2; ++seed) {
		ut::Playback p(ut::withBookmarks(ut::smallScript(seed), 4));
		const auto& marks = p.engine->timeline().bookmarks;
		if (marks.size() != 4) continue;
		bool apart = true;
		for (std::size_t i = 0; i + 1 < marks.size(); ++i) apart = apart && marks[i + 1].rt > marks[i].rt + 1500;
		if (!apart) continue;
		++ran;
		ViewerSession& s = p.makeSession();
		s.nextBookmark();
		s.nextBookmark();
		s.nextBookmark();  // three presses before the first seek: the third bookmark
		const std::uint64_t before = s.seeks();
		p.frame();
		CHECK_EQ(s.seeks() - before, 1u);
		const std::uint64_t at = p.engine->position().recording;
		CHECK(at >= marks[2].rt);
		CHECK(at < marks[3].rt);
		s.previousBookmark();
		s.previousBookmark();  // two presses: the first bookmark
		p.frame();
		const std::uint64_t back = p.engine->position().recording;
		CHECK(back >= marks[0].rt);
		CHECK(back < marks[1].rt);
	}
	CHECK(ran >= 1);
}

TEST(a_bookmark_in_a_very_long_idle_stretch_is_still_one_step) {
	// Half a warped millisecond is many seconds of recording time inside a stretch of idle time that is played in half a second:
	// landing "just past" a bookmark there must not end further from it than the previous-bookmark rule counts as being at it.
	int ran = 0;
	for (std::uint64_t seed = 1; seed < 80 && ran < 2; ++seed) {
		ut::Playback probe(ut::withBookmarks(ut::smallScript(seed, 1, 150), 3));
		const auto& pm = probe.engine->timeline().bookmarks;
		if (pm.size() != 3 || !(pm[1].rt > pm[0].rt + 1500) || !(pm[2].rt > pm[1].rt + 1500)) continue;
		ut::Playback p(withLongIdleAroundBookmark(ut::withBookmarks(ut::smallScript(seed, 1, 150), 3), 1, 1'800'000));
		const auto& marks = p.engine->timeline().bookmarks;
		REQUIRE_EQ(marks.size(), 3u);
		REQUIRE(marks[1].rt > marks[0].rt + 800'000);  // the stretch is in the recording
		REQUIRE(p.engine->warp().skippedMs() > 1'000'000);
		++ran;
		ViewerSession& s = p.makeSession();
		for (std::size_t i = 0; i < 3; ++i) {
			s.nextBookmark();
			p.frame();
			const std::uint64_t at = p.engine->position().recording;
			CHECK(at >= marks[i].rt);
			CHECK(at < marks[i].rt + 1000);
		}
		for (std::size_t i = 2; i-- > 0;) {
			s.previousBookmark();
			p.frame();
			const std::uint64_t at = p.engine->position().recording;
			CHECK(at >= marks[i].rt);
			CHECK(at < marks[i].rt + 1000);
		}
	}
	CHECK(ran >= 1);
}

// ---- the camera ----

TEST(the_camera_button_cycles_through_the_four_modes_and_back) {
	ut::Playback p(ut::smallScript(15));
	ViewerSession& s = p.makeSession();
	using view::CameraMode;
	CHECK(s.transport().camera == CameraMode::FollowEdits);
	s.cameraNext();
	CHECK(s.transport().camera == CameraMode::FollowEditor);
	s.cameraNext();
	CHECK(s.transport().camera == CameraMode::FitLevel);
	s.cameraNext();
	CHECK(s.transport().camera == CameraMode::Free);
	s.cameraNext();
	CHECK(s.transport().camera == CameraMode::FollowEdits);
	p.frames_(3);
	CHECK(s.transport().camera == CameraMode::FollowEdits);  // the replay does not change the user's choice of mode
}

TEST(a_pan_moves_the_picture_with_the_pointer_and_leaves_the_camera_free) {
	ut::Playback p(ut::smallScript(16));
	ViewerSession& s = p.makeSession();
	s.togglePlay();
	p.frames_(40);
	s.togglePlay();
	const view::Camera before = p.view->camera().camera();
	REQUIRE(before.zoom > 0.0);
	s.pan(view::Vec2{30.0, -12.0});
	const view::Camera after = p.view->camera().camera();
	CHECK(p.view->camera().mode() == view::CameraMode::Free);
	CHECK(near(after.center.x, before.center.x - 30.0 / before.zoom));  // the picture went right, so the camera went left
	CHECK(near(after.center.y, before.center.y + 12.0 / before.zoom));  // ... and the picture went down, so the camera went up
	CHECK_EQ(after.zoom, before.zoom);
	// the camera stays where the user left it, whatever the replay does
	p.frames_(30);
	CHECK(p.view->camera().mode() == view::CameraMode::Free);
	// nonsense moves nothing and does not switch the mode
	s.cameraNext();  // -> follow edits
	const view::Camera c0 = p.view->camera().camera();
	s.pan(view::Vec2{kNaN, 1.0});
	s.pan(view::Vec2{1.0, kInf});
	CHECK(p.view->camera().mode() == view::CameraMode::FollowEdits);
	CHECK(p.view->camera().camera().center == c0.center);
}

TEST(a_zoom_keeps_the_point_under_the_pointer_where_it_is) {
	ut::Playback p(ut::smallScript(17));
	ViewerSession& s = p.makeSession();
	s.togglePlay();
	p.frames_(40);
	s.togglePlay();
	const view::Rect content{100.0, 50.0, 500.0, 350.0};
	const view::Vec2 anchor{420.0, 120.0};
	const view::Vec2 mid = content.center();
	p.view->camera().setCamera(view::Camera{view::Vec2{300.0, 200.0}, 0.5});  // a zoom that is not at either limit
	const view::Camera c = p.view->camera().camera();
	REQUIRE(c.zoom > 0.0 && c.zoom < 1.5);
	const view::Vec2 levelBefore{c.center.x + (anchor.x - mid.x) / c.zoom, c.center.y + (anchor.y - mid.y) / c.zoom};
	s.zoom(1.25, anchor, content);
	const view::Camera z = p.view->camera().camera();
	CHECK(p.view->camera().mode() == view::CameraMode::Free);
	CHECK(near(z.zoom, c.zoom * 1.25));
	const view::Vec2 levelAfter{z.center.x + (anchor.x - mid.x) / z.zoom, z.center.y + (anchor.y - mid.y) / z.zoom};
	CHECK(near(levelBefore.x, levelAfter.x, 1e-6 * (1.0 + std::fabs(levelBefore.x))));
	CHECK(near(levelBefore.y, levelAfter.y, 1e-6 * (1.0 + std::fabs(levelBefore.y))));
	// zooming out the same way gets the camera back
	s.zoom(1.0 / 1.25, anchor, content);
	const view::Camera back = p.view->camera().camera();
	CHECK(near(back.zoom, c.zoom));
	CHECK(near(back.center.x, c.center.x, 1e-6 * (1.0 + std::fabs(c.center.x))));
	CHECK(near(back.center.y, c.center.y, 1e-6 * (1.0 + std::fabs(c.center.y))));
	// nonsense changes nothing
	s.cameraNext();  // -> follow edits
	const view::Camera c0 = p.view->camera().camera();
	s.zoom(0.0, anchor, content);
	s.zoom(-2.0, anchor, content);
	s.zoom(kNaN, anchor, content);
	s.zoom(kInf, anchor, content);
	s.zoom(1.5, anchor, view::Rect::nothing());
	CHECK(p.view->camera().mode() == view::CameraMode::FollowEdits);
	CHECK(p.view->camera().camera().zoom == c0.zoom);
	CHECK(p.view->camera().camera().center == c0.center);
}

// ---- what the controls show ----

TEST(the_transport_reports_what_the_engine_has) {
	ut::Playback p(ut::withBookmarks(ut::smallScript(18), 3));
	ViewerSession& s = p.makeSession();
	const replay::ReplayEngine& e = *p.engine;
	TransportInfo t = s.transport();
	CHECK_EQ(t.totalMs, e.timeline().total());
	CHECK_EQ(t.skippedMs, e.warp().skippedMs());
	CHECK_EQ(t.bookmarks, 3u);
	CHECK_EQ(t.positionMs, 0u);
	CHECK_EQ(t.fraction, 0.0);
	CHECK(!t.atEnd);
	CHECK(!t.scrubbing);
	CHECK(!t.fitting);
	CHECK_EQ(t.fitTargetMs, 30'000u);
	s.goToEnd();
	p.frame();
	t = s.transport();
	CHECK(t.atEnd);
	CHECK_EQ(t.positionMs, t.totalMs);
	CHECK(near(t.fraction, 1.0));
}

// ---- failures ----

TEST(a_replay_that_stopped_is_reported_for_good) {
	ut::Playback p(ut::smallScript(19));
	ViewerSession& s = p.makeSession();
	CHECK(!s.failed());
	CHECK(s.failure().empty());
	view::FrameReport ok;
	s.noteFrame(ok);
	CHECK(!s.failed());
	view::FrameReport bad;
	bad.engineFailed = true;
	bad.error = "the disk said no";
	s.noteFrame(bad);
	CHECK(s.failed());
	CHECK_EQ(s.failure(), "the disk said no");
	s.noteFrame(ok);  // the view latches the failure: so does the session
	CHECK(s.failed());
	ViewerSession s2(*p.view, [] { return 0.0; });
	view::FrameReport nameless;
	nameless.engineFailed = true;
	s2.noteFrame(nameless);
	CHECK(s2.failed());
	CHECK(!s2.failure().empty());
}

TEST(a_seek_that_fails_is_told_and_the_next_one_that_works_clears_the_notice) {
	FlakyRig r(ut::smallScript(20, 2, 200));
	ViewerSession& s = r.p.makeSession();
	r.failing(true);
	s.goToEnd();
	r.frame(false);  // the seek fails; the disk is back for the tick
	CHECK_EQ(s.seeks(), 1u);
	CHECK(!s.failed());  // the replay is not over
	CHECK(!s.seekFailure().empty());
	CHECK(s.seekFailure().find("injected") != std::string::npos);
	CHECK(!s.seekPending());  // the wish was used up
	// the same wish again, the disk fine: done, and the notice is gone
	s.goToEnd();
	r.p.frame();
	CHECK(s.seekFailure().empty());
	CHECK(near(r.p.fraction(), 1.0));
	CHECK(settle(r.p));
	CHECK_EQ(r.p.check(), "");
	CHECK(!s.failed());
	// the restart of a finished recording by the play button is a seek like any other
	r.failing(true);
	s.togglePlay();  // at the end: restarts from 0, which needs a read
	CHECK(!s.failed());
	CHECK(!s.seekFailure().empty());
	r.failing(false);
	s.goToStart();
	r.p.frame();
	CHECK(s.seekFailure().empty());
}

TEST(a_disk_that_stays_bad_stops_the_replay_for_good_as_the_view_does) {
	FlakyRig r(ut::smallScript(21, 2, 200));
	ViewerSession& s = r.p.makeSession();
	r.failing(true);
	s.goToEnd();
	r.frame(true);  // the seek fails and so does the tick: the view latches the error
	CHECK(s.failed());
	CHECK(!s.failure().empty());
	CHECK(!s.seekFailure().empty());
	r.failing(false);
	s.goToStart();
	r.p.frames_(2);
	CHECK(s.failed());                // the view stays at the last good picture: reopening is what brings the replay back
	CHECK(s.seekFailure().empty());   // (the seek itself worked this time)
}

// ---- the whole chain ----

TEST(random_commands_and_frames_keep_the_replay_right_and_the_governor_honest) {
	const int runs = vt::runs(24);
	for (int run = 0; run < runs; ++run) {
		if (vt::onlySeed() >= 0 && vt::onlySeed() != run) continue;
		Rng rng(1000 + static_cast<std::uint64_t>(run));
		ut::Playback p(ut::withBookmarks(ut::smallScript(500 + static_cast<std::uint64_t>(run), static_cast<std::uint32_t>(1 + rng.below(3)), static_cast<std::uint32_t>(40 + rng.below(160))),
			static_cast<std::size_t>(rng.below(5))));
		p.seekCostMs = rng.chance(0.5) ? 0.0 : static_cast<double>(rng.range(1, 40));
		SessionConfig cfg;
		cfg.fitTargetMs = static_cast<std::uint64_t>(rng.range(1000, 60'000));
		ViewerSession& s = p.makeSession(cfg);
		const view::Rect content{0.0, 0.0, 400.0, 300.0};
		bool dragging = false;
		std::string log;
		const auto note = [&](const char* what) {
			if (log.size() < 900) log += std::string(what) + " ";
		};
		bool bad = false;
		const auto complain = [&](const std::string& why) {
			bad = true;
			th::report(__FILE__, __LINE__, "run " + std::to_string(run) + ": " + why + "\n      commands: " + log);
		};
		for (int i = 0; i < 300 && !bad; ++i) {
			switch (rng.range(0, 15)) {
				case 0: s.togglePlay(); note("play"); break;
				case 1: s.speedUp(); note("faster"); break;
				case 2: s.slowDown(); note("slower"); break;
				case 3: s.resetSpeed(); note("1x"); break;
				case 4: s.toggleFit(); note("fit"); break;
				case 5: s.jump(rng.chance(0.5) ? 5000.0 : -5000.0); note("jump"); break;
				case 6: if (rng.chance(0.5)) s.goToStart(); else s.goToEnd(); note("start/end"); break;
				case 7: s.previousBookmark(); note("prev"); break;
				case 8: s.nextBookmark(); note("next"); break;
				case 9: s.cameraNext(); note("camera"); break;
				case 10: if (!dragging) { s.scrubBegin(); dragging = true; note("begin"); } break;
				case 11: s.scrubTo(static_cast<double>(rng.below(1001)) / 1000.0); note("scrubTo"); break;
				case 12: if (dragging) { s.scrubEnd(static_cast<double>(rng.below(1001)) / 1000.0); dragging = false; note("end"); } break;
				case 13: s.pan(view::Vec2{static_cast<double>(rng.range(-50, 50)), static_cast<double>(rng.range(-50, 50))}); note("pan"); break;
				case 14: s.zoom(rng.chance(0.5) ? 1.1 : 0.9, view::Vec2{static_cast<double>(rng.range(0, 400)), static_cast<double>(rng.range(0, 300))}, content); note("zoom"); break;
				default: break;
			}
			static const double kDt[] = {0.0, 4.0, 16.0, 33.0, 100.0, 250.0};
			const std::uint64_t before = s.seeks();
			p.frame(kDt[rng.below(6)]);
			note("frame");
			if (s.seeks() - before > 1) complain("more than one seek in one frame");
			const TransportInfo t = s.transport();
			if (!(t.fraction >= 0.0 && t.fraction <= 1.0)) complain("the playhead is outside the time line: " + std::to_string(t.fraction));
			if (t.positionMs > t.totalMs) complain("the position is past the end of the recording");
			if (!(t.speed >= 0.25 && t.speed <= 64.0)) complain("the speed is outside its range");
			if (t.scrubbing != s.scrubbing() || t.scrubbing != dragging) complain("the drag state differs");
			if (s.failed()) complain("the replay failed: " + s.failure());
			if (!s.seekFailure().empty()) complain("a seek failed: " + s.seekFailure());
			if (!s.scrubbing() && !s.seekPending() && !near(t.fraction, p.fraction())) complain("nothing is pending, yet the playhead is not where the replay is");
		}
		if (dragging) s.scrubEnd(0.5);
		// whatever is still wished gets done, and the picture is right
		for (int k = 0; k < 80 && (s.seekPending() || s.scrubbing()); ++k) p.frame(16.0);
		if (s.seekPending()) complain("a wish was never carried out");
		if (!settle(p)) complain("the scene never caught up");
		const std::string why = p.check();
		if (!why.empty()) complain("scene: " + why);
		++th::checks();
	}
}

// ---- Skip AFK ----

TEST(skip_afk_turns_idle_compression_off_and_on_and_the_playhead_keeps_its_place_in_the_recording) {
	ut::Playback p(withLongIdleAroundBookmark(ut::withBookmarks(ut::smallScript(7, 1, 150), 3), 1, 1'800'000));
	REQUIRE(p.engine->warp().skippedMs() > 1'000'000);  // the stretch is in the recording and is skipped by default
	ViewerSession& s = p.makeSession();
	CHECK(s.skipIdle());
	CHECK(s.transport().skipIdle);
	const double compressed = p.engine->warp().totalWarped();
	s.nextBookmark();
	p.frame();
	const std::uint64_t at = p.engine->position().recording;
	s.toggleSkipIdle();
	CHECK(!s.skipIdle());
	CHECK(!s.transport().skipIdle);
	CHECK_EQ(p.engine->warp().skippedMs(), 0u);                       // nothing is skipped now
	CHECK(p.engine->warp().totalWarped() > compressed + 1'000'000);   // the stretch plays at its real length
	const std::uint64_t after = p.engine->position().recording;
	CHECK(after + 1000 >= at && after <= at + 1000);                 // the playhead stayed where it was in the recording
	s.toggleSkipIdle();
	CHECK(s.skipIdle());
	CHECK(s.transport().skipIdle);
	CHECK(near(p.engine->warp().totalWarped(), compressed, 1e-3));    // and back to the compressed time line
	CHECK(p.engine->warp().skippedMs() > 1'000'000);
}
