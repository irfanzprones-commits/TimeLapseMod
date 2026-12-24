// Pure logic: what the viewer's input turns into. No GD headers.
//
// The pointer, the scroll wheel and the hotkeys all end up as Commands. The panel (ViewerUi) makes them, the Viewer routes them:
// playback ones to the ViewerSession, mode ones to the panel, the rest to the host (the code that owns the game's objects).
#pragma once
#include <cstdint>
#include <vector>
#include "core/ui/panel.hpp"

namespace ltl::ui {

enum class Cmd : std::uint8_t {
	// ---- playback (the ViewerSession)
	TogglePlay,
	SpeedUp,
	SlowDown,
	ResetSpeed,      // back to 1x
	ToggleFit,       // fit-to-duration on / off
	JumpBack,        // by a few seconds of the playing time line
	JumpForward,
	GoToStart,
	GoToEnd,
	GoLive,          // a recording that is being written: catch up with its end and follow it
	ToggleLoop,
	PreviousBookmark,
	NextBookmark,
	CameraNext,
	ScrubBegin,      // the time line was pressed: the clock pauses until ScrubEnd
	ScrubTo,         // value = 0..1 of the time line
	ScrubEnd,        // value = the final position
	Pan,             // a = how far the pointer moved, in screen points (the picture follows the pointer)
	Zoom,            // value = factor (> 1 zooms in), a = the point (screen points) that stays where it is
	// ---- the panel itself (the Viewer)
	ToggleCollapse,
	ToggleFullscreen,
	ToggleWindow,
	Close,
	// ---- the host
	AddBookmark,
	Reload,
	ExportVideo,
	OpenSettings,    // the mod's settings window
	ToggleSkipAfk,   // play the stretches without edits (AFK) in a moment / at their real length
	// ---- the tabs (ExportVideo shows the FFmpeg / Export tab)
	ShowReplay,      // back to the replay
	ExportPress,     // a control of the export tab: value = the ExportControl
};

struct Command {
	Cmd cmd = Cmd::TogglePlay;
	double value = 0.0;
	Vec2 a;
};

using Commands = std::vector<Command>;

} // namespace ltl::ui
