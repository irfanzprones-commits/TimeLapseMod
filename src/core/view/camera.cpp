#include "core/view/camera.hpp"

#include <algorithm>
#include <cmath>

namespace ltl::view {

CameraController::CameraController(const CameraConfig& cfg) : cfg_(cfg) {}

void CameraController::setConfig(const CameraConfig& cfg) {
	const CameraMode before = cfg_.mode;
	cfg_ = cfg;
	if (before != cfg_.mode) hasTarget_ = false;  // the same as setMode: a target from the mode before is not the new mode's
}

void CameraController::setMode(CameraMode m) {
	if (m == cfg_.mode) return;
	cfg_.mode = m;
	hasTarget_ = false;  // a stale target from before is not where the new mode wants to be
}

void CameraController::noteActivity(double nowMs, const Rect& area) {
	if (area.isEmpty() || !std::isfinite(area.x0) || !std::isfinite(area.y0) || !std::isfinite(area.x1) || !std::isfinite(area.y1)) return;
	samples_.push_back({nowMs, area});
	while (samples_.size() > 4096) samples_.pop_front();
}

void CameraController::onSeek() {
	samples_.clear();
	hasTarget_ = false;
	snap_ = true;
}

void CameraController::panBy(Vec2 d) {
	cfg_.mode = CameraMode::Free;
	initialized_ = true;  // from now on the camera is the user's, even before any frame has placed it
	if (!std::isfinite(d.x) || !std::isfinite(d.y)) return;
	cam_.center.x += d.x;
	cam_.center.y += d.y;
}

void CameraController::zoomBy(double factor, Vec2 anchor) {
	cfg_.mode = CameraMode::Free;
	initialized_ = true;
	if (!(factor > 0.0) || !std::isfinite(factor) || !std::isfinite(anchor.x) || !std::isfinite(anchor.y)) return;
	const double z = clampZoom(cam_.zoom * factor, cfg_.minZoom, cfg_.maxZoom);
	if (z == cam_.zoom) return;
	// the anchor keeps its distance from the centre in viewport points, so its level position moves by the zoom ratio
	cam_.center.x = anchor.x - (anchor.x - cam_.center.x) * (cam_.zoom / z);
	cam_.center.y = anchor.y - (anchor.y - cam_.center.y) * (cam_.zoom / z);
	cam_.zoom = z;
}

void CameraController::setCamera(const Camera& c) {
	cfg_.mode = CameraMode::Free;
	if (!std::isfinite(c.center.x) || !std::isfinite(c.center.y)) {
		initialized_ = true;
		return;
	}
	cam_.center = c.center;
	cam_.zoom = clampZoom(c.zoom, cfg_.minZoom, cfg_.maxZoom);
	initialized_ = true;
}

bool CameraController::needsBounds(bool haveRecordedCamera) const {
	switch (cfg_.mode) {
		case CameraMode::FitLevel: return true;
		case CameraMode::FollowEdits: return !hasTarget_;
		case CameraMode::FollowEditor: return !haveRecordedCamera && !hasTarget_;  // without a recorded camera it follows edits
		case CameraMode::Free: return !initialized_;
	}
	return false;
}

// FollowEdits: frame the recent edits; with none yet, the whole level. Returns false when there is nothing to aim at.
bool CameraController::followEditsTarget(const Inputs& in, Camera& out) {
	while (!samples_.empty() && in.nowMs - samples_.front().t > cfg_.followWindowMs) samples_.pop_front();
	if (!samples_.empty()) {
		Rect focus = Rect::nothing();
		for (const Sample& s : samples_) focus.include(s.area);
		Camera t = fitCamera(focus, in.viewport, cfg_.marginFraction, cfg_.minZoom, cfg_.maxZoom);
		if (hasTarget_ && std::fabs(std::log(t.zoom / lastTarget_.zoom)) < std::log1p(cfg_.zoomHysteresis)) t.zoom = lastTarget_.zoom;
		lastTarget_ = t;
		hasTarget_ = true;
	}
	if (hasTarget_) {
		out = lastTarget_;
		return true;
	}
	if (in.levelBounds != nullptr && !in.levelBounds->isEmpty()) {
		out = fitCamera(*in.levelBounds, in.viewport, 0.05, cfg_.minZoom, cfg_.maxZoom);
		return true;
	}
	return false;
}

const Camera& CameraController::update(const Inputs& in) {
	if (!(in.viewport.w > 0.0 && in.viewport.h > 0.0)) return cam_;
	fallback_ = false;
	if (cfg_.mode == CameraMode::Free && initialized_) snap_ = false;  // a jump has nothing to move in a camera the user holds
	Camera target;
	bool have = false;
	double tau = cfg_.smoothingMs;
	switch (cfg_.mode) {
		case CameraMode::Free:
			if (!initialized_ && in.levelBounds != nullptr && !in.levelBounds->isEmpty()) {  // nothing has placed the camera yet
				target = fitCamera(*in.levelBounds, in.viewport, 0.05, cfg_.minZoom, cfg_.maxZoom);
				have = true;
				snap_ = true;
			}
			break;
		case CameraMode::FitLevel:
			if (in.levelBounds != nullptr && !in.levelBounds->isEmpty()) {
				target = fitCamera(*in.levelBounds, in.viewport, 0.05, cfg_.minZoom, cfg_.maxZoom);
				have = true;
			}
			break;
		case CameraMode::FollowEditor:
			if (in.recorded != nullptr && in.recorded->has_value()) {
				const gdtl::CameraState& c = **in.recorded;
				target.center = Vec2{static_cast<double>(c.x), static_cast<double>(c.y)};
				const double fit = (std::min)(in.viewport.w / cfg_.editorViewW, in.viewport.h / cfg_.editorViewH);
				target.zoom = clampZoom(static_cast<double>(c.zoom) * fit, cfg_.minZoom, cfg_.maxZoom);
				if (std::isfinite(target.center.x) && std::isfinite(target.center.y)) have = true;
				tau = cfg_.editorSmoothingMs;
			} else {
				fallback_ = true;
				have = followEditsTarget(in, target);
			}
			break;
		case CameraMode::FollowEdits:
			have = followEditsTarget(in, target);
			break;
	}
	if (!have) return cam_;
	if (snap_ || !initialized_) {
		cam_ = target;
		initialized_ = true;
		snap_ = false;
		return cam_;
	}
	const double a = tau > 0.0 ? 1.0 - std::exp(-(in.dtMs > 0.0 ? in.dtMs : 0.0) / tau) : 1.0;
	cam_.center.x += (target.center.x - cam_.center.x) * a;
	cam_.center.y += (target.center.y - cam_.center.y) * a;
	const double lz = std::log(cam_.zoom), tz = std::log(target.zoom);
	cam_.zoom = clampZoom(std::exp(lz + (tz - lz) * a), cfg_.minZoom, cfg_.maxZoom);
	return cam_;
}

} // namespace ltl::view
