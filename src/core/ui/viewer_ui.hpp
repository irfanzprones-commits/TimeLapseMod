// Pure logic: the viewer panel's pointer handling. No GD headers.
//
// It owns the PanelModel and the layout, and turns pointer presses, moves, releases and the scroll wheel into
//   * changes of the panel (moving the title bar, dragging a resize grip: done here, the panel stays on the screen)
//   * Commands (a button was released on, the time line is scrubbed, the picture is panned or zoomed, a double click on the title
//     collapses the panel)
//   * a verdict "consumed": the panel took the event, the game must not see it. A press outside the panel is not consumed, so the
//     editor underneath keeps working; once a press started on the panel, everything up to its release is the panel's.
//
// What a press does, by what is under it:
//   resize grip   resizes (PiP, expanded)         title / REC dot   moves (PiP); a double click collapses / expands
//   button        acts when released on it        time line         scrubs: the clock pauses, ScrubTo while the pointer moves,
//   picture       pans after a 3 pt dead zone                                ScrubEnd on release (or on cancel)
//   scroll wheel over the picture zooms about the pointer
//
// All times are one monotonic clock in ms (the host's). No allocation happens per event except the command list growing.
#pragma once
#include "core/ui/commands.hpp"
#include "core/ui/hotkeys.hpp"
#include "core/ui/export_tab.hpp"
#include "core/ui/layout.hpp"
#include "core/ui/panel.hpp"

namespace ltl::ui {

struct UiConfig {
	PanelConfig panel;
	bool windowButton = true;
	bool exportButton = false;        // a button that exports the recording as a video
	bool skipAfkButton = false;       // a button that skips the stretches without edits
	bool settingsButton = false;      // a button that opens the mod's settings
	double dragDeadZonePt = 3.0;      // a press on the title or the picture that moves less than this is a click
	double doubleClickMs = 350.0;
	double doubleClickDistPt = 8.0;
	double zoomPerNotch = 1.1;        // scroll: zoom factor per unit of wheel movement (a notch is 1)
	double maxNotchesPerEvent = 8.0;  // a single wheel event is cut to this
};

class ViewerUi {
public:
	explicit ViewerUi(UiConfig cfg = {});

	const UiConfig& config() const { return cfg_; }
	PanelModel& panel() { return panel_; }
	const PanelModel& panel() const { return panel_; }
	const Layout& layout() const;
	void setWindowButton(bool on);
	void setExportButton(bool on);
	void setSkipAfkButton(bool on);
	void setSettingsButton(bool on);
	void setLive(bool on);  // the recording is being written: the layout has the LIVE button

	// ---- the FFmpeg / Export tab
	// Shows the tab (or the replay again). A collapsed panel opens; a small floating panel is drawn at least as big as the tab needs
	// while the tab is shown (its own size is kept for the replay).
	void setExportTab(bool on);
	bool exportTab() const { return exportTab_; }
	// Which controls there are (ExportView::supported / running).
	void setExportState(bool supported, bool running) { exportSupported_ = supported; exportRunning_ = running; }
	std::vector<ExportItem> exportItems() const;  // empty unless the tab is shown
	ExportControl exportHover() const { return exportHover_; }
	ExportControl exportPressed() const { return gesture_ == Gesture::Export && pressedInside_ ? exportControl_ : ExportControl::None; }

	// ---- pointer (screen points, y up). Each returns whether the panel took the event.
	bool pointerDown(Vec2 p, double nowMs);
	bool pointerMove(Vec2 p, double nowMs);
	bool pointerUp(Vec2 p, double nowMs);
	// The gesture in progress ends without an effect of its own, and everything about the pointer is forgotten, what the game is
	// doing with it too (the window lost the pointer, the editor closed). A scrub in progress ends where it is, so the clock does
	// not stay paused.
	void pointerCancel();
	// The same, for a change that comes from inside (the panel's mode changed, the recording behind it was replaced): the gesture
	// ends, a scrub ends where it is, but the press is still down, so it stays the panel's until its release (the game never saw
	// it), and a drag that the game began stays the game's.
	void cancelGesture();
	bool pressHeld() const { return pressConsumed_; }   // a press that the panel took is still down
	// A press, a scrub, a pan or a button is going on: what a change of the recording behind the panel has to end. Moving or resizing
	// the panel itself is not one of them.
	bool sessionGestureActive() const { return gesture_ == Gesture::Button || gesture_ == Gesture::Scrub || gesture_ == Gesture::Pan; }
	// A mouse button other than the panel's went down or up (the game's own use of it: panning the editor, ...). While one is held,
	// like while a press that began outside the panel is, moves over the panel are not taken: the game is in the middle of a drag.
	void otherButton(bool down);
	bool scroll(Vec2 p, double notches);
	// A hotkey or the like. Returns whether the action is one the panel knows (TogglePanel is the Viewer's).
	bool action(Action a);

	Commands takeCommands();
	bool hasCommands() const { return !cmds_.empty(); }

	// ---- what the drawing needs
	Widget hover() const { return gesture_ == Gesture::None || gesture_ == Gesture::Button ? hover_ : Widget::None; }
	Widget pressed() const { return gesture_ == Gesture::Button && pressedInside_ ? widget_ : Widget::None; }
	Grip hoverGrip() const { return gesture_ == Gesture::Resize ? grip_ : hoverGrip_; }
	bool pointerOnPanel() const { return onPanel_; }
	Vec2 pointer() const { return pointer_; }
	bool scrubbing() const { return gesture_ == Gesture::Scrub; }
	bool gestureActive() const { return gesture_ != Gesture::None; }
	// Where the time line is hovered or scrubbed: points from the left end of the track; negative when it is not.
	double scrubberX() const;

private:
	enum class Gesture : std::uint8_t { None, Button, Title, Resize, Scrub, Pan, Export };

	void emit(Cmd c, double value = 0.0, Vec2 a = {});
	void beginPanelGesture();
	void endPanelGesture();
	void hoverAt(Vec2 p);
	double fractionAt(Vec2 p) const;
	static bool isButton(Widget w);
	static Cmd commandOf(Widget w);

	UiConfig cfg_;
	PanelModel panel_;
	mutable Layout layout_;
	mutable bool layoutValid_ = false;
	mutable Rect layoutFrame_;
	mutable LayoutOptions layoutOpt_;
	bool live_ = false;
	bool exportTab_ = false, exportSupported_ = true, exportRunning_ = false;
	ExportControl exportControl_ = ExportControl::None, exportHover_ = ExportControl::None;

	Commands cmds_;

	Gesture gesture_ = Gesture::None;
	Widget widget_ = Widget::None;
	Grip grip_ = Grip::None;
	Vec2 start_, last_;
	bool moved_ = false;
	bool pressedInside_ = false;
	bool pressConsumed_ = false;      // the last press was the panel's, so its release is too
	bool foreignPrimary_ = false;     // a press that began outside the panel is still down
	int foreignOther_ = 0;            // buttons that are not the panel's, held
	bool panelGestureOpen_ = false;   // panel_.beginGesture() was called and endGesture() was not
	double scrubFraction_ = 0.0;

	Widget hover_ = Widget::None;
	Grip hoverGrip_ = Grip::None;
	Vec2 pointer_;
	bool onPanel_ = false;

	double lastClickMs_ = -1.0;
	Vec2 lastClick_;
};

} // namespace ltl::ui
