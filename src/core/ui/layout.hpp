// Pure logic: the rectangles of the viewer's chrome (title bar, picture, time line, buttons) and which of them is under a point.
// No GD headers. Points are screen points, y up (see panel.hpp).
//
//   +---------------------------------------------------+
//   | title ................ REC 12:34  [-][win][full][x] |  title bar: drag handle, state, window buttons
//   +---------------------------------------------------+
//   |                                                   |
//   |                  the picture                      |  content: the replay layer is drawn here
//   |                                                   |
//   +---------------------------------------------------+
//   | ====o======|===== time line with markers =======  |  scrubber
//   +---------------------------------------------------+
//   | [>] [<] 1x [>>] [fit]            [cam][bkm][rel] |  controls (a recording that is being written: [LIVE] in the place of
//                                                          [fit], and no [rel]: it follows by itself)
//   +---------------------------------------------------+
//
// The panel's minimum size (panel.hpp) is chosen so that every button fits; a narrower panel (a tiny screen, a changed
// configuration) drops the least important buttons first and never lets two overlap.
#pragma once
#include <cstdint>
#include "core/ui/panel.hpp"

namespace ltl::ui {

enum class Widget : std::uint8_t {
	None,
	Title,       // the whole title bar (the drag handle; buttons are on top of it)
	Rec,         // the recording indicator
	Collapse, Fullscreen, Window, Close,
	Play, Slower, Speed, Faster, Fit, Live,
	Camera, Bookmark, Reload, Export,
	SkipAfk, Settings,
	TabViewer, TabExport,  // in the title bar: the replay, or the FFmpeg / Export tab
	Scrubber,
	Content,
	Count
};
inline constexpr int kWidgetCount = static_cast<int>(Widget::Count);

struct LayoutOptions {
	Mode mode = Mode::Pip;
	bool collapsed = false;     // only the title bar
	bool windowButton = true;   // the viewer can be moved into a window of its own (or back)
	bool live = false;          // the recording is being written: the LIVE button takes the place of fit and reload
	bool exportButton = false;  // the viewer can export a video
	bool skipAfkButton = false; // the viewer can skip the stretches without edits (AFK)
	bool settingsButton = false;  // the viewer can open the mod's settings
	bool exportTab = false;       // the FFmpeg / Export tab is shown instead of the replay (needs exportButton)
};

struct Layout {
	struct Item {
		Rect rect = Rect::nothing();
		bool visible = false;
	};

	Rect frame = Rect::nothing();
	Rect titleText = Rect::nothing();  // where the title's text goes (inside the title bar, left of the indicator)
	Rect track = Rect::nothing();      // the bar of the time line (inside the scrubber's rectangle)
	Item items[kWidgetCount];
	bool collapsed = false;
	bool resizable = false;
	bool recCompact = false;           // the indicator is only its dot

	const Item& at(Widget w) const { return items[static_cast<int>(w)]; }
	bool visible(Widget w) const { return at(w).visible; }
	Rect rect(Widget w) const { return at(w).rect; }
	Rect gripRect(Grip g) const;       // the hit areas of the resize grips (inside the frame)
};

Layout computeLayout(const Rect& frame, const PanelConfig& cfg, const LayoutOptions& opt);

struct Hit {
	bool inside = false;       // the point is on the panel at all (anything else lets the click through to the game)
	Widget widget = Widget::None;
	Grip grip = Grip::None;
};

// Resize grips win over widgets (they are thin and the widgets keep clear of the edge), widgets over the scrubber, content and title.
Hit hitTest(const Layout& layout, Vec2 p);

} // namespace ltl::ui
