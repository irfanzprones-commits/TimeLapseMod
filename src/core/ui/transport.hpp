// Pure logic: what the viewer's transport shows. A plain value the session fills in and the drawing reads. No GD headers.
#pragma once
#include <cstddef>
#include <cstdint>
#include "core/view/camera.hpp"

namespace ltl::ui {

// Whether the recording is being written, and what the viewer does about it (live_follow.hpp has the rules).
enum class LiveState : std::uint8_t {
	Off,         // not live: a finished recording
	Following,   // at the live edge, a little behind it (the LIVE badge)
	CatchingUp,  // playing fast towards the live edge
	Detached,    // live, but the viewer is somewhere else (paused, scrubbed back, slow): the LIVE button goes back
};

struct TransportInfo {
	bool playing = false;
	double speed = 1.0;
	bool fitting = false;            // fit-to-duration is on: the speed follows the length of the recording
	bool fitSaturated = false;       // ... and the wanted speed is outside the allowed range
	std::uint64_t fitTargetMs = 30'000;
	double fraction = 0.0;           // the playhead on the time line, 0..1 (while scrubbing: where the pointer is)
	std::uint64_t positionMs = 0;    // recording time at the playhead
	std::uint64_t totalMs = 0;       // recording time of the whole recording
	std::uint64_t skippedMs = 0;     // idle time the playback skips
	std::size_t bookmarks = 0;
	view::CameraMode camera = view::CameraMode::FollowEdits;
	bool cameraFallback = false;     // "follow editor camera" without a recorded camera follows edits instead
	bool scrubbing = false;
	bool atEnd = false;
	LiveState live = LiveState::Off;
	std::uint64_t liveBehindMs = 0;  // while live: how far the playhead is behind the end of the recording (recording time)
	bool loop = false;               // a finished recording starts again from the beginning when it has played to its end
	bool skipIdle = false;           // "Skip AFK" is on: a long stretch without edits is played in a moment (idle compression)
};

} // namespace ltl::ui
