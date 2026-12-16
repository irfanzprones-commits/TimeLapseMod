// Pure logic: the camera of the replay view and its four modes (design sec. 6.7). No GD headers.
//
//   FollowEdits   the camera goes to where edits are happening: it frames everything that changed in the last
//                 followWindowMs and glides there. With nothing changed yet it shows the whole level.
//   FollowEditor  the camera does what the editor's camera did when the level was recorded (a cosmetic channel: it is only in
//                 the recording if camera recording was on; otherwise this mode FOLLOWS EDITS instead and says so)
//   FitLevel      the whole level, always (a few stray objects far away are ignored, see SceneConfig::outlierFraction)
//   Free          the camera stays where it is; the user moves it (panBy / zoomBy / setCamera)
//
// The camera only ever moves smoothly towards its target (exponential smoothing with a time constant per mode); a jump in the
// recording (snap) puts it on the target at once. Zoom is limited to [minZoom, maxZoom] and a change of the target's zoom
// smaller than zoomHysteresis is ignored, so the picture does not breathe.
#pragma once
#include <cstdint>
#include <deque>
#include <optional>
#include "core/gdtl/model.hpp"
#include "core/view/geometry.hpp"

namespace ltl::view {

enum class CameraMode : std::uint8_t { FollowEdits, FollowEditor, FitLevel, Free };

struct CameraConfig {
	CameraMode mode = CameraMode::FollowEdits;
	double smoothingMs = 450.0;        // time constant of the glide (FollowEdits, FitLevel)
	double editorSmoothingMs = 150.0;  // ... of FollowEditor (the recorded camera is sampled, so it is followed closely)
	double followWindowMs = 1800.0;    // FollowEdits frames the edits of the last this-many (real) ms
	double marginFraction = 0.35;      // room around what is followed, as a fraction of its size on each side
	double minZoom = 0.02;
	double maxZoom = 2.0;
	double zoomHysteresis = 0.2;       // a target zoom within this fraction of the current target zoom is ignored
	double editorViewW = 569.0;        // the editor's visible area at zoom 1 (a recording does not keep the window size)
	double editorViewH = 320.0;
};

class CameraController {
public:
	explicit CameraController(const CameraConfig& cfg = CameraConfig{});

	void setConfig(const CameraConfig& cfg);  // the camera keeps its place
	const CameraConfig& config() const { return cfg_; }
	CameraMode mode() const { return cfg_.mode; }
	void setMode(CameraMode m);               // the camera keeps its place; the new mode steers it from there

	// Where edits happened this frame (level units).
	void noteActivity(double nowMs, const Rect& area);
	// The recording jumped (a seek, a new session): forget the recent edits and go to the target at once.
	void onSeek();

	// The user takes the camera (all three switch to Free).
	void panBy(Vec2 deltaLevelUnits);
	void zoomBy(double factor, Vec2 anchorLevel);  // factor > 1 zooms in; the anchor stays where it is on screen
	void setCamera(const Camera& c);

	struct Inputs {
		double nowMs = 0, dtMs = 0;
		Size viewport;
		const std::optional<gdtl::CameraState>* recorded = nullptr;  // the replay state's camera, if one was recorded
		const Rect* levelBounds = nullptr;                           // only needed when needsBounds()
	};
	// Does the mode (or the lack of a target yet) want the level bounds? `haveRecordedCamera`: the replay state has a camera.
	bool needsBounds(bool haveRecordedCamera) const;
	const Camera& update(const Inputs& in);

	const Camera& camera() const { return cam_; }
	bool usingFallback() const { return fallback_; }  // FollowEditor without a recorded camera: it follows edits instead

private:
	bool followEditsTarget(const Inputs& in, Camera& out);

	CameraConfig cfg_;
	Camera cam_;
	bool initialized_ = false;
	bool snap_ = false;
	bool fallback_ = false;

	struct Sample {
		double t;
		Rect area;
	};
	std::deque<Sample> samples_;
	bool hasTarget_ = false;  // FollowEdits has framed something
	Camera lastTarget_;
};

} // namespace ltl::view
