// Pure logic: the look of the viewer's chrome as a list of drawing operations. No GD headers.
//
// The game side (src/gd) only has to draw five kinds of thing: a rectangle, a convex polygon, a line, a dot and a text.
// Everything else (what a button looks like in each state, the icons, the activity profile, the bookmark marks, the playhead,
// the REC dot, the tooltip) is decided here, where it is tested. Two lists:
//   statics()   changes when the layout, a hover, a button state, the title, the transport (speed, camera, ...) or the time line's
//               contents change; the host redraws it only when staticRevision() moved
//   dynamics()  the playhead, the REC indicator, the time text and the tooltip: small, rebuilt when one of them changes
// Both are drawn in the same coordinates as the panel: screen points, y up.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "core/ui/export_tab.hpp"
#include "core/ui/layout.hpp"
#include "core/ui/rec_indicator.hpp"
#include "core/ui/scrubber.hpp"
#include "core/ui/transport.hpp"

namespace ltl::ui {

struct Rgba {
	std::uint8_t r = 0, g = 0, b = 0, a = 255;
	bool operator==(const Rgba&) const = default;
};

enum class TextAlign : std::uint8_t { Left, Center, Right };

struct DrawOp {
	enum class Kind : std::uint8_t { Rect, Poly, Line, Dot, Text };
	Kind kind = Kind::Rect;
	Rgba fill{0, 0, 0, 0};    // interior of Rect / Poly / Dot, the colour of a Line and of a Text
	Rgba stroke{0, 0, 0, 0};  // outline of Rect / Poly (alpha 0: none)
	double width = 0.0;       // outline width of Rect / Poly, thickness of a Line
	Rect box;                 // Rect; Text: the box the text has to fit in (it is aligned inside it and scaled down if it does not fit)
	Vec2 p[8];                // Poly: vertices (convex, counter-clockwise); Line: p[0] to p[1]; Dot: centre p[0]
	std::uint8_t n = 0;       // number of vertices used
	double radius = 0.0;      // Dot
	std::string text;
	TextAlign align = TextAlign::Left;
	double size = 8.0;        // Text: the height of a line in points
	bool operator==(const DrawOp&) const = default;
};

using DrawList = std::vector<DrawOp>;

struct Overlay {
	enum class Kind : std::uint8_t { None, Loading, Empty, Error };
	Kind kind = Kind::None;
	std::string text;         // what to say (Loading: what is being done)
	double progress = -1.0;   // Loading: 0..1, negative when not known
	bool operator==(const Overlay&) const = default;
};

struct ChromeInput {
	Layout layout;
	Mode mode = Mode::Hidden;
	bool collapsed = false;
	std::string title;
	RecView rec;
	bool hasSession = false;        // a recording is open: the transport buttons work
	bool canBookmark = false;       // a recording is being made, so the bookmark button works
	TransportInfo transport;
	Overlay overlay;
	Widget hover = Widget::None;
	Widget pressed = Widget::None;
	Grip grip = Grip::None;         // the resize grip under the pointer (or being dragged)
	const ScrubberModel* scrubber = nullptr;
	std::uint64_t scrubberRevision = 0;  // changes when the model's contents do
	double scrubberX = -1.0;        // the pointer on the time line, in points from the track's left end; negative: not there
	std::string tooltip;            // empty: none
	Vec2 tooltipAt;                 // the pointer
	bool exportTab = false;         // the FFmpeg / Export tab is shown: the rest of these describe it
	ExportView exportView;
	std::vector<ExportItem> exportItems;
	ExportControl exportHover = ExportControl::None;
	ExportControl exportPressed = ExportControl::None;
};

class Chrome {
public:
	struct Changed {
		bool statics = false, dynamics = false;
	};

	// Brings both lists up to date with `in`.
	Changed update(const ChromeInput& in);
	void clear();

	const DrawList& statics() const { return static_; }
	const DrawList& dynamics() const { return dynamic_; }
	std::uint64_t staticRevision() const { return staticRev_; }
	std::uint64_t dynamicRevision() const { return dynamicRev_; }

private:
	void buildStatic(const ChromeInput& in);
	void buildDynamic(const ChromeInput& in);

	ChromeInput prev_;
	bool have_ = false;
	DrawList static_, dynamic_;
	std::uint64_t staticRev_ = 0, dynamicRev_ = 0;
};

// The name of a button for the tooltip ("Play / pause", "Camera: follow edits", ...). Empty for widgets without one.
std::string widgetTip(Widget w, const ChromeInput& in);
// A rough width of a text in points (the game measures the real one and scales a text that does not fit its box).
double approxTextWidth(const std::string& text, double size);

} // namespace ltl::ui
