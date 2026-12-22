#include "core/view/view.hpp"

#include <cmath>

namespace ltl::view {

namespace {

// Where the changed objects are (their centres), looking at no more than `maxScan` of them.
Rect activityRect(const replay::ChangeSet& cs, const gdtl::State& st, std::size_t maxScan) {
	Rect r = Rect::nothing();
	std::size_t n = 0;
	auto add = [&](const gdtl::ObjectRecord& rec) {
		if (!std::isfinite(rec.x) || !std::isfinite(rec.y)) return;
		r.include(Rect{static_cast<double>(rec.x), static_cast<double>(rec.y), static_cast<double>(rec.x), static_cast<double>(rec.y)});
	};
	for (const replay::ObjectChange& c : cs.changed) {
		if (n++ >= maxScan) return r;
		const auto it = st.objects.find(c.rid);
		if (it != st.objects.end()) add(it->second);
	}
	for (const gdtl::ObjectRecord& rec : cs.removed) {
		if (n++ >= maxScan) return r;
		add(rec);
	}
	return r;
}

} // namespace

ReplayView::ReplayView(replay::ReplayEngine& engine, IScenePort& port, const IObjectMetrics& metrics, const ViewConfig& cfg, FrameBudget::NowFn now)
	: engine_(engine), port_(port), metrics_(metrics), cfg_(cfg), now_(now), scene_(port, metrics, cfg.scene, now), camera_(cfg.camera), highlights_(cfg.highlights) {
	scene_.requestRebuild();  // the engine starts with a loaded state that nobody has reported as a change
}

void ReplayView::setConfig(const ViewConfig& cfg) {
	cfg_ = cfg;
	scene_.setConfig(cfg.scene);
	camera_.setConfig(cfg.camera);
	highlights_.setConfig(cfg.highlights);
}

void ReplayView::releaseAll() {
	scene_.clear();
	if (highlightsSent_) port_.setHighlights(nullptr, 0);
	highlightsSent_ = false;
	quads_.clear();
	highlights_.clear();
}

void ReplayView::onSeek() {
	seeked_ = true;
	scene_.noteJump();
	highlights_.clear();
	camera_.onSeek();
}

Result<void> ReplayView::seekFraction(double fraction) {
	auto r = engine_.seekFraction(fraction);
	onSeek();
	return r;
}
Result<void> ReplayView::seekRecording(std::uint64_t rt) {
	auto r = engine_.seekRecording(rt);
	onSeek();
	return r;
}
Result<void> ReplayView::seekWarped(double warped) {
	auto r = engine_.seekWarped(warped);
	onSeek();
	return r;
}

FrameReport ReplayView::frame(const FrameInput& in) {
	FrameReport rep;
	const double t0 = now_ ? now_() : 0.0;

	// 1. the engine moves
	if (!failed_) {
		const auto dt = static_cast<std::uint64_t>(std::llround((std::max)(0.0, in.dtMs)));
		const auto r = engine_.tick(dt);
		if (!r) {
			failed_ = true;
			error_ = describe(r.error());
		}
	}
	const double t1 = now_ ? now_() : 0.0;
	rep.engineMs = t1 - t0;

	// 2. what changed
	const gdtl::State& st = engine_.state();
	replay::ChangeSet cs = engine_.takeChanges();
	if (cs.settingsChanged || !colorsRead_) {
		ColorTable table;
		table.load(st.settings, cfg_.colorEnv);
		scene_.setColors(table);
		colorsRead_ = true;
		if (!backgroundSent_ || !(table.background() == background_)) {
			background_ = table.background();
			port_.setBackground(background_);
			backgroundSent_ = true;
		}
		LevelStyle style;
		style.background = table.background();
		style.ground = table.resolve(1001);
		style.line = table.resolve(1002);
		style.lineBlend = table.channel(1002).blending;
		style.art = levelArt(st.settings);
		if (!styleSent_ || !(style == style_)) {
			style_ = style;
			port_.setLevelStyle(style_);
			styleSent_ = true;
		}
	}
	if (!cs.empty()) {
		scene_.ingest(cs);
		const bool jumped = cs.rebuild || seeked_;
		if (jumped) {
			highlights_.clear();
		} else {
			const Camera& c = camera_.camera();
			const Rect around = visibleRect(c, in.viewport).grown(in.viewport.w / (2.0 * (c.zoom > 0.0 ? c.zoom : 1.0)) * 0.25, in.viewport.h / (2.0 * (c.zoom > 0.0 ? c.zoom : 1.0)) * 0.25);
			highlights_.note(cs, st, metrics_, in.nowMs, around, c.center);
			const Rect a = activityRect(cs, st, cfg_.activityScan);
			if (!a.isEmpty()) camera_.noteActivity(in.nowMs, a);
		}
		if (cs.rebuild) camera_.onSeek();  // a jump across a session: the old edits are not where the new ones are
	}
	seeked_ = false;

	// 3. the camera
	CameraController::Inputs ci;
	ci.nowMs = in.nowMs;
	ci.dtMs = in.dtMs;
	ci.viewport = in.viewport;
	ci.recorded = &st.camera;
	Rect bounds = Rect::nothing();
	if (camera_.needsBounds(st.camera.has_value())) {
		bounds = scene_.levelBounds(in.nowMs, st);
		ci.levelBounds = &bounds;
	}
	const Camera cam = camera_.update(ci);

	// 4. the scene (time budgeted)
	const SceneFrame sf = scene_.update(st, cam, in.viewport);

	// 5. highlights and the view transform
	highlights_.emit(in.nowMs, cam.zoom, quads_);
	if (!quads_.empty() || highlightsSent_) {
		port_.setHighlights(quads_.data(), quads_.size());
		highlightsSent_ = !quads_.empty();
	}
	if (!viewSent_ || cam.center.x != lastCamera_.center.x || cam.center.y != lastCamera_.center.y || cam.zoom != lastCamera_.zoom ||
	    in.viewport.w != lastViewport_.w || in.viewport.h != lastViewport_.h) {
		port_.setView(cam, in.viewport);
		lastCamera_ = cam;
		lastViewport_ = in.viewport;
		viewSent_ = true;
	}

	const double t2 = now_ ? now_() : 0.0;
	rep.sceneMs = t2 - t1;
	rep.ops = sf.ops;
	rep.backlog = sf.backlog;
	rep.idle = sf.idle;
	rep.items = scene_.itemCount();
	rep.nodes = scene_.nodeCount();
	rep.cellQuads = scene_.cellQuadCount();
	rep.highlights = quads_.size();
	rep.lod = scene_.lod();
	rep.mode = camera_.mode();
	rep.cameraFallback = camera_.usingFallback();
	rep.camera = cam;
	rep.engineFailed = failed_;
	rep.error = error_;
	return rep;
}

} // namespace ltl::view
