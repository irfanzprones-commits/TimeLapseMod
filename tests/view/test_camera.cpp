// Phase 5 tests: the camera modes (src/core/view/camera.*).
#include <cmath>
#include <limits>
#include <optional>
#include "harness.hpp"
#include "rng.hpp"
#include "core/view/camera.hpp"
#include "view_rig.hpp"

using namespace ltl::view;

namespace {

struct CamRig {
	CameraConfig cfg;
	CameraController cam;
	Size vp{400, 300};
	double now = 1000.0;
	std::optional<ltl::gdtl::CameraState> recorded;
	Rect bounds = Rect::nothing();
	bool haveBounds = false;

	explicit CamRig(CameraConfig c = {}) : cfg(c), cam(c) {}

	const Camera& step(double dt = 16.0) {
		now += dt;
		CameraController::Inputs in;
		in.nowMs = now;
		in.dtMs = dt;
		in.viewport = vp;
		in.recorded = &recorded;
		in.levelBounds = haveBounds ? &bounds : nullptr;
		return cam.update(in);
	}
	void run(double ms, double dt = 16.0) {
		for (double t = 0; t < ms; t += dt) step(dt);
	}
	void setBounds(const Rect& r) {
		bounds = r;
		haveBounds = true;
	}
	void activity(const Rect& r) { cam.noteActivity(now, r); }
};

double screenX(const Camera& c, double levelX, double vpW) { return (levelX - c.center.x) * c.zoom + vpW / 2.0; }

bool near(double a, double b, double eps = 1e-9) { return std::fabs(a - b) <= eps * (1.0 + std::fabs(a) + std::fabs(b)); }

} // namespace

TEST(with_nothing_to_aim_at_the_camera_stays_where_it_is) {
	CamRig r;
	const Camera c = r.step();
	CHECK(c.center.x == 0.0 && c.center.y == 0.0 && c.zoom == 1.0);
	CHECK(r.cam.needsBounds(false));
	CHECK(!r.cam.usingFallback());
}

TEST(the_first_frame_with_bounds_shows_the_whole_level_at_once) {
	CamRig r;
	r.setBounds(Rect{0, 0, 3000, 300});
	const Camera c = r.step();
	const Camera want = fitCamera(r.bounds, r.vp, 0.05, r.cfg.minZoom, r.cfg.maxZoom);
	CHECK(near(c.center.x, want.center.x) && near(c.center.y, want.center.y) && near(c.zoom, want.zoom));
	CHECK(near(c.center.x, 1500.0));
	CHECK(c.zoom < 0.2);
	CHECK(r.cam.needsBounds(false));  // still no edit to follow: it keeps asking for the level (it grows)
	// the level grows: the next frame glides towards the new whole
	r.bounds = Rect{0, 0, 6000, 300};
	const Camera c2 = r.step();
	CHECK(c2.center.x > 1500.0 && c2.center.x < 3000.0);
}

TEST(the_camera_glides_to_the_edits_with_the_time_constant_of_the_mode) {
	CamRig r;
	r.setBounds(Rect{0, 0, 600, 300});
	r.step();  // placed on the level
	const Camera from = r.cam.camera();
	r.activity(Rect{5000, 0, 5100, 100});
	const Camera c = r.step(16.0);
	const Camera target = fitCamera(Rect{5000, 0, 5100, 100}, r.vp, r.cfg.marginFraction, r.cfg.minZoom, r.cfg.maxZoom);
	const double a = 1.0 - std::exp(-16.0 / r.cfg.smoothingMs);
	CHECK(near(c.center.x, from.center.x + (target.center.x - from.center.x) * a));
	CHECK(near(c.center.y, from.center.y + (target.center.y - from.center.y) * a));
	CHECK(near(std::log(c.zoom), std::log(from.zoom) + (std::log(target.zoom) - std::log(from.zoom)) * a, 1e-9));
	// 12 time constants later it is there
	r.run(12.0 * r.cfg.smoothingMs);
	CHECK(near(r.cam.camera().center.x, target.center.x, 1e-4));
	CHECK(near(r.cam.camera().zoom, target.zoom, 1e-4));
	// and the distance only ever got smaller on the way
	CamRig q;
	q.setBounds(Rect{0, 0, 600, 300});
	q.step();
	q.activity(Rect{5000, 0, 5100, 100});
	double last = 1e18;
	bool monotone = true;
	for (int i = 0; i < 300; ++i) {
		const double d = std::fabs(q.step().center.x - target.center.x);
		if (d > last + 1e-9) monotone = false;
		last = d;
	}
	CHECK(monotone);
}

TEST(the_very_first_target_is_taken_at_once_not_glided_to_from_the_origin) {
	CamRig r;
	r.activity(Rect{8000, 400, 8100, 500});
	const Camera c = r.step();
	CHECK(c.center.x > 8000.0 && c.center.x < 8100.0);
}

TEST(the_camera_frames_everything_that_changed_inside_the_follow_window) {
	CameraConfig cfg;
	cfg.followWindowMs = 20000.0;  // long enough for the camera to arrive while both edits are still in it
	CamRig r(cfg);
	r.activity(Rect{1000, 0, 1100, 100});
	r.step();
	r.activity(Rect{1900, 200, 2000, 300});
	r.run(8000.0);
	const Camera want = fitCamera(Rect{1000, 0, 2000, 300}, r.vp, r.cfg.marginFraction, r.cfg.minZoom, r.cfg.maxZoom);
	CHECK(near(r.cam.camera().center.x, want.center.x, 1e-3));
	CHECK(near(r.cam.camera().center.y, want.center.y, 1e-3));
	CHECK(near(r.cam.camera().zoom, want.zoom, 1e-3));
}

TEST(edits_older_than_the_follow_window_stop_steering_and_the_camera_stays_put) {
	CamRig r;
	r.activity(Rect{1000, 0, 1100, 100});
	r.run(5000.0);
	const Camera at = r.cam.camera();
	// a later edit elsewhere: only that one is framed now, the first has left the window
	r.activity(Rect{9000, 0, 9100, 100});
	r.run(12000.0);
	CHECK(near(r.cam.camera().center.x, 9050.0, 1e-3));
	// with no edits at all the camera stays where it was
	const Camera held = r.cam.camera();
	r.run(10000.0);
	CHECK(near(r.cam.camera().center.x, held.center.x) && near(r.cam.camera().zoom, held.zoom));
	CHECK(!(near(at.center.x, 9050.0, 1e-3)));
}

TEST(a_small_change_in_the_size_of_what_is_framed_does_not_change_the_zoom) {
	CamRig r;
	r.activity(Rect{0, 0, 200, 100});
	r.run(3000.0);
	const double zoom = r.cam.camera().zoom;
	r.activity(Rect{0, 0, 220, 100});  // 10 % wider: the target zoom is within the 20 % band
	r.run(3000.0);
	CHECK(near(r.cam.camera().zoom, zoom, 1e-6));
	r.activity(Rect{0, 0, 330, 100});  // 65 % wider: the zoom follows
	r.run(3000.0);
	CHECK(r.cam.camera().zoom < zoom * 0.9);
}

TEST(a_seek_puts_the_camera_on_the_target_at_once_and_forgets_the_old_edits) {
	CamRig r;
	r.activity(Rect{1000, 0, 1100, 100});
	r.run(3000.0);
	r.cam.onSeek();
	r.setBounds(Rect{20000, 0, 24000, 300});
	const Camera c = r.step();
	const Camera want = fitCamera(r.bounds, r.vp, 0.05, r.cfg.minZoom, r.cfg.maxZoom);
	CHECK(near(c.center.x, want.center.x) && near(c.zoom, want.zoom));  // the old edit at x = 1000 is not part of it
	// the next frame glides again
	r.bounds = Rect{20000, 0, 28000, 300};
	CHECK(r.step().center.x < 26000.0);
}

TEST(fit_level_shows_the_whole_level_and_ignores_edits) {
	CameraConfig cfg;
	cfg.mode = CameraMode::FitLevel;
	CamRig r(cfg);
	CHECK(r.cam.needsBounds(true));
	r.setBounds(Rect{0, 0, 3000, 300});
	r.activity(Rect{100, 0, 150, 50});
	r.run(6000.0);
	const Camera want = fitCamera(r.bounds, r.vp, 0.05, cfg.minZoom, cfg.maxZoom);
	CHECK(near(r.cam.camera().center.x, want.center.x, 1e-4) && near(r.cam.camera().zoom, want.zoom, 1e-4));
	r.bounds = Rect{0, 0, 9000, 300};  // grows: follows the growth
	r.run(6000.0);
	CHECK(near(r.cam.camera().center.x, 4500.0, 1e-3));
}

TEST(follow_editor_uses_the_recorded_camera_scaled_to_the_viewport) {
	CameraConfig cfg;
	cfg.mode = CameraMode::FollowEditor;
	CamRig r(cfg);
	r.vp = Size{1138, 640};  // twice the editor's view (569 x 320)
	r.recorded = ltl::gdtl::CameraState{1200.0f, 300.0f, 0.5f};
	CHECK(!r.cam.needsBounds(true));
	const Camera c = r.step();
	CHECK(near(c.center.x, 1200.0) && near(c.center.y, 300.0));
	CHECK(near(c.zoom, 1.0));  // 0.5 (the editor's) x 2 (the viewport is twice as big)
	CHECK(!r.cam.usingFallback());
	// the recorded camera moves: followed with the short time constant
	r.recorded = ltl::gdtl::CameraState{1500.0f, 300.0f, 0.5f};
	const Camera c2 = r.step(16.0);
	CHECK(near(c2.center.x, 1200.0 + 300.0 * (1.0 - std::exp(-16.0 / cfg.editorSmoothingMs))));
	r.run(2000.0);
	CHECK(near(r.cam.camera().center.x, 1500.0, 1e-4));
	// an impossible recorded zoom is limited, an impossible position ignored
	r.recorded = ltl::gdtl::CameraState{1500.0f, 300.0f, 0.0f};
	r.run(4000.0);
	CHECK(near(r.cam.camera().zoom, cfg.minZoom, 1e-3));
	r.recorded = ltl::gdtl::CameraState{std::numeric_limits<float>::quiet_NaN(), 0.0f, 1.0f};
	const Camera before = r.cam.camera();
	r.step();
	CHECK(near(r.cam.camera().center.x, before.center.x) && near(r.cam.camera().zoom, before.zoom));
}

TEST(follow_editor_without_a_recorded_camera_follows_the_edits_and_says_so) {
	CameraConfig cfg;
	cfg.mode = CameraMode::FollowEditor;
	CamRig r(cfg);
	CHECK(r.cam.needsBounds(false));  // it may need the level for lack of a camera
	r.activity(Rect{500, 0, 600, 100});
	r.run(2000.0);
	CHECK(r.cam.usingFallback());
	CHECK(near(r.cam.camera().center.x, 550.0, 1e-3));
	r.recorded = ltl::gdtl::CameraState{9000.0f, 0.0f, 1.0f};
	r.run(3000.0);
	CHECK(!r.cam.usingFallback());
	CHECK(near(r.cam.camera().center.x, 9000.0, 1e-3));
}

TEST(panning_moves_the_camera_exactly_and_takes_it_from_the_mode) {
	CamRig r;
	r.setBounds(Rect{0, 0, 3000, 300});
	r.step();
	const Camera at = r.cam.camera();
	r.cam.panBy(Vec2{120, -40});
	CHECK(r.cam.mode() == CameraMode::Free);
	CHECK(near(r.cam.camera().center.x, at.center.x + 120.0) && near(r.cam.camera().center.y, at.center.y - 40.0));
	// edits, a changing level and a seek do not move a camera the user holds
	r.activity(Rect{9000, 0, 9100, 100});
	r.bounds = Rect{0, 0, 90000, 300};
	r.cam.onSeek();
	const Camera held = r.cam.camera();
	r.run(3000.0);
	CHECK(near(r.cam.camera().center.x, held.center.x) && near(r.cam.camera().zoom, held.zoom));
}

TEST(a_pan_before_the_first_frame_is_not_replaced_by_the_level) {
	CamRig r;
	r.cam.panBy(Vec2{700, 50});
	r.setBounds(Rect{0, 0, 3000, 300});
	r.step();
	CHECK(near(r.cam.camera().center.x, 700.0) && near(r.cam.camera().center.y, 50.0));
}

TEST(zooming_keeps_the_point_under_the_pointer_where_it_is_and_stays_within_the_limits) {
	CamRig r;
	r.cam.setCamera(Camera{Vec2{1000, 200}, 0.5});
	r.step();
	const Vec2 anchor{1300, 260};
	const double before = screenX(r.cam.camera(), anchor.x, r.vp.w);
	r.cam.zoomBy(1.6, anchor);
	CHECK(near(r.cam.camera().zoom, 0.8));
	CHECK(near(screenX(r.cam.camera(), anchor.x, r.vp.w), before));
	r.cam.zoomBy(0.25, anchor);
	CHECK(near(screenX(r.cam.camera(), anchor.x, r.vp.w), before));
	r.cam.zoomBy(1000.0, anchor);  // limited to maxZoom
	CHECK(near(r.cam.camera().zoom, r.cfg.maxZoom));
	r.cam.zoomBy(1e-9, anchor);  // limited to minZoom
	CHECK(near(r.cam.camera().zoom, r.cfg.minZoom));
	const Camera held = r.cam.camera();
	r.cam.zoomBy(std::numeric_limits<double>::quiet_NaN(), anchor);
	r.cam.zoomBy(-3.0, anchor);
	r.cam.zoomBy(0.0, anchor);
	CHECK(near(r.cam.camera().zoom, held.zoom) && near(r.cam.camera().center.x, held.center.x));
	r.cam.setCamera(Camera{Vec2{5, 5}, 99.0});
	CHECK(near(r.cam.camera().zoom, r.cfg.maxZoom));
	r.cam.setCamera(Camera{Vec2{5, 5}, std::numeric_limits<double>::quiet_NaN()});
	CHECK(near(r.cam.camera().zoom, r.cfg.minZoom));
}

TEST(switching_the_mode_keeps_the_camera_and_forgets_the_old_target) {
	CamRig r;
	r.activity(Rect{1000, 0, 1100, 100});
	r.run(3000.0);
	const Camera at = r.cam.camera();
	r.cam.setMode(CameraMode::FitLevel);
	r.setBounds(Rect{0, 0, 9000, 300});
	CHECK(near(r.cam.camera().center.x, at.center.x));  // not moved by the switch itself
	r.run(6000.0);
	CHECK(near(r.cam.camera().center.x, 4500.0, 1e-3));
	r.cam.setMode(CameraMode::FollowEdits);
	CHECK(r.cam.needsBounds(false));  // no edit to follow: the old target (x = 1050) is not remembered
	r.run(6000.0);
	CHECK(near(r.cam.camera().center.x, 4500.0, 1e-3));  // so it stays on the whole level, and does not go back to x = 1050
}

TEST(a_mode_changed_through_the_configuration_forgets_the_old_target_just_the_same) {
	CamRig r;
	r.activity(Rect{1000, 0, 1100, 100});
	r.run(3000.0);
	CameraConfig cfg = r.cam.config();
	cfg.mode = CameraMode::FitLevel;
	r.cam.setConfig(cfg);
	r.setBounds(Rect{0, 0, 9000, 300});
	r.run(6000.0);
	cfg.mode = CameraMode::FollowEdits;
	r.cam.setConfig(cfg);
	CHECK(r.cam.needsBounds(false));
	r.run(6000.0);
	CHECK(near(r.cam.camera().center.x, 4500.0, 1e-3));
}

TEST(a_changed_configuration_keeps_the_camera_where_it_is) {
	CamRig r;
	r.setBounds(Rect{0, 0, 3000, 300});
	r.step();
	const Camera at = r.cam.camera();
	CameraConfig cfg = r.cam.config();
	cfg.smoothingMs = 5000.0;
	cfg.maxZoom = 1.0;
	r.cam.setConfig(cfg);
	CHECK(near(r.cam.camera().center.x, at.center.x) && near(r.cam.camera().zoom, at.zoom));
	CHECK(r.cam.config().smoothingMs == 5000.0);
}

TEST(no_time_passing_moves_nothing_and_a_long_pause_arrives) {
	CamRig r;
	r.setBounds(Rect{0, 0, 600, 300});
	r.step();
	r.activity(Rect{9000, 0, 9100, 100});
	const Camera at = r.cam.camera();
	const Camera same = r.step(0.0);
	CHECK(near(same.center.x, at.center.x) && near(same.zoom, at.zoom));
	const Camera there = r.step(60000.0);  // a minute in one frame (the window was hidden)
	CHECK(there.center.x > 9000.0 && there.center.x < 9100.0);
}

TEST(unusable_inputs_change_nothing_and_never_poison_the_camera) {
	CamRig r;
	r.setBounds(Rect{0, 0, 3000, 300});
	r.step();
	const Camera at = r.cam.camera();
	const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
	r.activity(Rect{nan, 0, 1, 1});
	r.activity(Rect{-inf, -inf, inf, inf});
	r.activity(Rect{5, 5, 1, 1});  // x0 > x1: empty
	r.vp = Size{0, 0};
	r.step();
	r.vp = Size{-5, 300};
	r.step();
	CHECK(near(r.cam.camera().center.x, at.center.x) && near(r.cam.camera().zoom, at.zoom));
	r.vp = Size{400, 300};
	r.run(2000.0);
	CHECK(std::isfinite(r.cam.camera().center.x) && std::isfinite(r.cam.camera().center.y) && std::isfinite(r.cam.camera().zoom));
	CHECK(r.cam.camera().zoom >= r.cfg.minZoom && r.cam.camera().zoom <= r.cfg.maxZoom);
	// bounds that are empty or not numbers are not aimed at
	CameraConfig cfg;
	cfg.mode = CameraMode::FitLevel;
	CamRig q(cfg);
	q.setBounds(Rect::nothing());
	q.step();
	CHECK(q.cam.camera().center.x == 0.0 && q.cam.camera().zoom == 1.0);
	q.setBounds(Rect{nan, 0, 1, 1});
	q.step();
	CHECK(q.cam.camera().center.x == 0.0 && q.cam.camera().zoom == 1.0);
}

TEST(the_camera_stays_finite_and_within_the_zoom_limits_whatever_happens) {
	for (int seed = 1; seed <= vt::runs(30); ++seed) {
		Rng rng(static_cast<std::uint64_t>(seed) * 104729);
		CameraConfig cfg;
		cfg.mode = static_cast<CameraMode>(rng.below(4));
		CamRig r(cfg);
		r.vp = Size{static_cast<double>(rng.range(100, 1400)), static_cast<double>(rng.range(80, 900))};
		bool bad = false;
		for (int i = 0; i < 400 && !bad; ++i) {
			const auto roll = rng.below(100);
			const double x = (static_cast<double>(rng.below(20001)) / 10000.0 - 1.0) * 40000.0;
			const double y = (static_cast<double>(rng.below(20001)) / 10000.0 - 1.0) * 6000.0;
			if (roll < 20) r.activity(Rect{x, y, x + static_cast<double>(rng.below(3000)), y + static_cast<double>(rng.below(900))});
			else if (roll < 26) r.cam.onSeek();
			else if (roll < 32) r.cam.setMode(static_cast<CameraMode>(rng.below(4)));
			else if (roll < 36) r.cam.panBy(Vec2{x * 0.01, y * 0.01});
			else if (roll < 40) r.cam.zoomBy(0.2 + static_cast<double>(rng.below(1000)) / 200.0, Vec2{x, y});
			else if (roll < 44) r.setBounds(Rect{x, y, x + static_cast<double>(rng.below(60000)), y + static_cast<double>(rng.below(3000))});
			else if (roll < 48) r.recorded = ltl::gdtl::CameraState{static_cast<float>(x), static_cast<float>(y), static_cast<float>(rng.below(400)) / 100.0f};
			else if (roll < 50) r.recorded.reset();
			else if (roll < 52) r.vp = Size{static_cast<double>(rng.range(100, 1400)), static_cast<double>(rng.range(80, 900))};
			const Camera& c = r.step(static_cast<double>(rng.below(120)));
			if (!(std::isfinite(c.center.x) && std::isfinite(c.center.y) && std::isfinite(c.zoom))) bad = true;
			if (c.zoom < cfg.minZoom * 0.999999 || c.zoom > cfg.maxZoom * 1.000001) bad = true;
			(void)r.cam.needsBounds(r.recorded.has_value());
		}
		CHECK(!bad);
	}
}
