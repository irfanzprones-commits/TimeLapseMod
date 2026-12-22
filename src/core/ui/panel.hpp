// Pure logic: where the viewer panel is and how it may be changed (design: PiP panel that is movable, resizable and
// collapsible; the same viewer also runs fullscreen and in a window of its own). No GD headers.
//
// Coordinates are SCREEN POINTS, origin at the bottom left, y up (cocos2d's). The whole of the panel is always inside the
// screen, so it cannot be lost: moving stops at the edges, a resize stops at the edges and at the smallest size, a window that
// gets smaller or wider keeps a panel that sat at the right / top edge at that edge.
//
// In Pip mode the panel is `pipRect()` (collapsed: only its title bar, hanging from the same top edge). In Fullscreen and
// Window mode the panel IS the screen (for Window mode the screen is the window's client area; the host says so with setScreen).
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include "core/view/geometry.hpp"

namespace ltl::ui {

using view::Rect;
using view::Size;
using view::Vec2;

enum class Mode : std::uint8_t { Hidden, Pip, Fullscreen, Window };

enum class Grip : std::uint8_t { None, N, S, E, W, NE, NW, SE, SW };

struct PanelConfig {
	double titleH = 14.0;       // the title bar
	double scrubberH = 12.0;    // the time line
	double controlsH = 16.0;    // the buttons
	Size minPanel{176.0, 112.0};
	double maxScreenFraction = 0.9;  // a PiP panel is at most this much of the screen in each direction
	double margin = 6.0;             // the default place's distance from the screen's edge
	Size defaultSize{264.0, 170.0};  // wide enough for every button and the full "position / total" time
};

class PanelModel {
public:
	explicit PanelModel(PanelConfig cfg = {});

	const PanelConfig& config() const { return cfg_; }
	void setScreen(Size screen);  // a screen smaller than 1 point in either direction is ignored
	Size screen() const { return screen_; }

	Mode mode() const { return mode_; }
	void setMode(Mode m);
	bool visible() const { return mode_ != Mode::Hidden; }
	bool collapsed() const { return mode_ == Mode::Pip && collapsed_; }
	void setCollapsed(bool c);
	void toggleCollapsed() { setCollapsed(!collapsed_); }

	// What the panel occupies now: the PiP rectangle (collapsed: its title bar), or the whole screen, or nothing when hidden.
	Rect frame() const;
	// The expanded PiP rectangle, whatever the mode is.
	Rect pipRect() const { return pip_; }
	void placeDefault();
	void setPipRect(const Rect& r);  // size and place are corrected to the rules above

	// ---- gestures (Pip mode, expanded for resizing). Every call is relative to the state at beginGesture(), so a pointer that
	// goes beyond a limit and comes back finds the panel under it again.
	void beginGesture();
	void moveGesture(double dx, double dy);
	void resizeGesture(Grip g, double dx, double dy);
	void endGesture();  // remembers the anchors used when the screen changes

	// "pip=x0,y0,x1,y1;c=0": for the mod's saved values. restore() returns false (and changes nothing) for anything else.
	std::string serialize() const;
	bool restore(std::string_view text);

	Size minSize() const;  // the smallest expanded size on this screen
	Size maxSize() const;

private:
	Rect collapsedFrame() const {
		const double h = (std::min)(cfg_.titleH, screen_.h);  // a screen shorter than the bar still holds it
		return {pip_.x0, pip_.y1 - h, pip_.x1, pip_.y1};
	}
	void clampPlace();  // translation only
	void rememberAnchors();
	void rebase();

	PanelConfig cfg_;
	Size screen_{569.0, 320.0};
	Mode mode_ = Mode::Pip;
	bool collapsed_ = false;
	Rect pip_;
	Rect gestureStart_;
	Size gestureScreen_{569.0, 320.0};
	double marginRight_ = 0.0, marginTop_ = 0.0;
	bool anchorRight_ = true, anchorTop_ = true;
};

} // namespace ltl::ui
