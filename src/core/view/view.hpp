// Pure logic: the replay view = replay engine + scene controller + camera + highlights, one frame at a time. No GD headers.
//
//   frame():  engine.tick(dt) -> engine.takeChanges() -> scene.ingest / highlights.note / camera.noteActivity
//             -> camera.update -> scene.update (time budgeted) -> port: highlights, view
//
// The view reads the engine's state and never writes it; it calls nothing but the IScenePort it was given. This is the whole
// of what the Phase 5 brief calls "the replay layer" on the logic side; src/gd/replay_layer.cpp is the port that draws it.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "core/replay/engine.hpp"
#include "core/view/camera.hpp"
#include "core/view/highlights.hpp"
#include "core/view/scene.hpp"

namespace ltl::view {

struct ViewConfig {
	SceneConfig scene;
	CameraConfig camera;
	HighlightConfig highlights;
	std::size_t activityScan = 512;  // changed objects looked at per frame to find where the edits are
	ColorEnvironment colorEnv;       // the watching player's colours and the game's HSV code
};

struct FrameInput {
	double dtMs = 0.0;   // real time since the last frame
	double nowMs = 0.0;  // a monotonic real-time clock (drives highlights and the camera's memory of recent edits)
	Size viewport;       // the viewport the replay is drawn in, in points
};

struct FrameReport {
	double engineMs = 0.0;   // engine.tick (not budgeted: an event is applied whole)
	double sceneMs = 0.0;    // everything after it
	std::size_t ops = 0;     // scene operations this frame
	std::size_t backlog = 0; // scene work still waiting
	std::size_t items = 0, nodes = 0, cellQuads = 0, highlights = 0;
	Lod lod = Lod::Full;
	CameraMode mode = CameraMode::FollowEdits;
	bool cameraFallback = false;
	Camera camera;
	bool idle = false;
	bool engineFailed = false;
	std::string error;       // why the engine stopped (the picture stays at the last good state)
};

class ReplayView {
public:
	// `engine`, `port` and `metrics` must outlive the view. `now` is a monotonic clock in ms (the frame budget uses it).
	ReplayView(replay::ReplayEngine& engine, IScenePort& port, const IObjectMetrics& metrics, const ViewConfig& cfg, FrameBudget::NowFn now);

	FrameReport frame(const FrameInput& in);

	// The engine's seeks, plus the knowledge that the picture jumped: no highlights for what the jump changed, and the camera
	// goes to its target at once.
	Result<void> seekFraction(double fraction);
	Result<void> seekRecording(std::uint64_t rt);
	Result<void> seekWarped(double warped);

	void setConfig(const ViewConfig& cfg);
	const ViewConfig& config() const { return cfg_; }
	CameraController& camera() { return camera_; }
	const CameraController& camera() const { return camera_; }
	SceneController& scene() { return scene_; }
	const SceneController& scene() const { return scene_; }
	HighlightTracker& highlights() { return highlights_; }
	replay::ReplayEngine& engine() { return engine_; }

	// Destroys every node (the port is about to go away).
	void releaseAll();

private:
	void onSeek();

	replay::ReplayEngine& engine_;
	IScenePort& port_;
	const IObjectMetrics& metrics_;
	ViewConfig cfg_;
	FrameBudget::NowFn now_;
	SceneController scene_;
	CameraController camera_;
	HighlightTracker highlights_;

	std::vector<HighlightQuad> quads_;
	bool highlightsSent_ = false;
	bool seeked_ = false;
	bool colorsRead_ = false;
	Rgb background_;
	bool backgroundSent_ = false;
	LevelStyle style_;
	bool styleSent_ = false;
	bool viewSent_ = false;
	Camera lastCamera_;
	Size lastViewport_;
	bool failed_ = false;
	std::string error_;
};

} // namespace ltl::view
