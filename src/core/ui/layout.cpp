#include "core/ui/layout.hpp"

#include <algorithm>

namespace ltl::ui {

namespace {

constexpr double kEdge = 3.0;      // width of an edge grip
constexpr double kCorner = 7.0;    // size of a corner grip
constexpr double kPad = 4.0;       // between the frame and the first button
constexpr double kGap = 2.0;
constexpr double kSpeedW = 34.0;   // "0.25x" in the small font
constexpr double kLiveW = 34.0;    // the dot and "LIVE" in the small font
constexpr double kSkipAfkW = 22.0; // "afk" in the small font
constexpr double kRecFullW = 46.0;
constexpr double kRecDotW = 12.0;
constexpr double kTabViewerW = 34.0;  // "Viewer" in the small font
constexpr double kTabExportW = 62.0;  // "FFmpeg / Export"
constexpr double kTrackPad = 4.0;  // horizontal inset of the time line's bar inside its rectangle
constexpr double kTrackVPad = 3.0;

void set(Layout& l, Widget w, const Rect& r) {
	auto& it = l.items[static_cast<int>(w)];
	it.rect = r;
	it.visible = !r.isEmpty() && r.width() > 0.0 && r.height() > 0.0;
}

} // namespace

Rect Layout::gripRect(Grip g) const {
	const double c = (std::min)(kCorner, (std::min)(frame.width(), frame.height()) * 0.5);
	const double e = (std::min)(kEdge, c);
	switch (g) {
		case Grip::N: return {frame.x0 + c, frame.y1 - e, frame.x1 - c, frame.y1};
		case Grip::S: return {frame.x0 + c, frame.y0, frame.x1 - c, frame.y0 + e};
		case Grip::W: return {frame.x0, frame.y0 + c, frame.x0 + e, frame.y1 - c};
		case Grip::E: return {frame.x1 - e, frame.y0 + c, frame.x1, frame.y1 - c};
		case Grip::NE: return {frame.x1 - c, frame.y1 - c, frame.x1, frame.y1};
		case Grip::NW: return {frame.x0, frame.y1 - c, frame.x0 + c, frame.y1};
		case Grip::SE: return {frame.x1 - c, frame.y0, frame.x1, frame.y0 + c};
		case Grip::SW: return {frame.x0, frame.y0, frame.x0 + c, frame.y0 + c};
		case Grip::None: break;
	}
	return Rect::nothing();
}

Layout computeLayout(const Rect& f, const PanelConfig& cfg, const LayoutOptions& opt) {
	Layout L;
	if (f.isEmpty() || opt.mode == Mode::Hidden) return L;
	L.frame = f;
	L.collapsed = opt.collapsed && opt.mode == Mode::Pip;
	L.resizable = opt.mode == Mode::Pip && !L.collapsed && !opt.exportTab;

	const double th = (std::min)(cfg.titleH, f.height());
	const Rect title{f.x0, f.y1 - th, f.x1, f.y1};
	set(L, Widget::Title, title);

	// ---- the title bar: buttons from the right, then the indicator; what is left is the title's text
	const double bh = (std::max)(0.0, th - 2.0);
	const double by0 = title.y0 + 1.0;
	double right = f.x1 - kPad;
	double left = f.x0 + kPad;
	auto fromRight = [&](Widget w, double width) {
		if (right - width < left) return;
		set(L, w, {right - width, by0, right, by0 + bh});
		right -= width + kGap;
	};
	fromRight(Widget::Close, bh);
	switch (opt.mode) {
		case Mode::Pip:
			if (opt.windowButton) fromRight(Widget::Window, bh);
			fromRight(Widget::Fullscreen, bh);
			fromRight(Widget::Collapse, bh);
			break;
		case Mode::Fullscreen: fromRight(Widget::Fullscreen, bh); break;  // leaves fullscreen
		case Mode::Window: if (opt.windowButton) fromRight(Widget::Window, bh); break;  // puts the viewer back into the game
		case Mode::Hidden: break;
	}
	// the two tabs on the left of the title bar, when there is room for them beside the window buttons
	if (opt.exportButton && right - left >= kTabViewerW + kTabExportW + kGap + kRecDotW) {
		set(L, Widget::TabViewer, {left, by0, left + kTabViewerW, by0 + bh});
		left += kTabViewerW + kGap;
		set(L, Widget::TabExport, {left, by0, left + kTabExportW, by0 + bh});
		left += kTabExportW + kGap;
	}
	L.recCompact = (right - left) < 90.0;
	fromRight(Widget::Rec, L.recCompact ? kRecDotW : kRecFullW);
	L.titleText = right - left >= 8.0 ? Rect{left, title.y0, right, title.y1} : Rect::nothing();
	if (L.collapsed) return L;
	if (opt.exportTab) {  // the whole body is the tab: no time line, no transport buttons
		set(L, Widget::Content, {f.x0, f.y0, f.x1, title.y0});
		return L;
	}

	// ---- picture, time line, controls
	const double ch = cfg.controlsH, sh = cfg.scrubberH;
	const Rect controls{f.x0, f.y0, f.x1, f.y0 + ch};
	if (controls.y1 > title.y0) return L;  // too short for anything but the title bar: no row of buttons that runs into it
	const Rect scrub{f.x0, controls.y1, f.x1, controls.y1 + sh};
	const Rect content{f.x0, scrub.y1, f.x1, title.y0};
	if (scrub.y1 <= title.y0) {
		set(L, Widget::Scrubber, scrub);
		set(L, Widget::Content, content);
		L.track = {scrub.x0 + kTrackPad, scrub.y0 + kTrackVPad, scrub.x1 - kTrackPad, scrub.y1 - kTrackVPad};
		if (!(L.track.width() > 0.0 && L.track.height() > 0.0)) L.track = Rect::nothing();  // no bar without area
	}

	const double bh2 = (std::max)(0.0, ch - 2.0);
	const double cy0 = controls.y0 + 1.0;
	struct Slot { Widget w; double width; bool right; bool keep; };
	// in placement order: the left cluster from the left, the right cluster from the right
	Slot slots[] = {
		{Widget::Play, bh2, false, true},     {Widget::Slower, bh2, false, true}, {Widget::Speed, kSpeedW, false, true},
		{Widget::Faster, bh2, false, true},   {Widget::Fit, bh2, false, !opt.live}, {Widget::Live, kLiveW, false, opt.live},
		{Widget::SkipAfk, kSkipAfkW, false, opt.skipAfkButton},
		{Widget::Settings, bh2, true, opt.settingsButton},
		{Widget::Camera, bh2, true, true},    {Widget::Bookmark, bh2, true, true}, {Widget::Reload, bh2, true, !opt.live}, {Widget::Export, bh2, true, opt.exportButton},
	};
	// the least important first (the two newest buttons go before the ones a narrow panel always had)
	const Widget dropOrder[] = {Widget::SkipAfk, Widget::Settings, Widget::Reload, Widget::Export, Widget::Fit, Widget::Camera, Widget::Faster, Widget::Slower, Widget::Bookmark, Widget::Speed};
	const double avail = f.width() - 2.0 * kPad;
	auto total = [&] {
		double sum = 0.0;
		int n = 0;
		for (const Slot& s : slots) {
			if (!s.keep) continue;
			sum += s.width;
			++n;
		}
		return n > 0 ? sum + (n - 1) * kGap + kGap : 0.0;
	};
	for (const Widget d : dropOrder) {
		if (total() <= avail) break;
		for (Slot& s : slots) {
			if (s.w == d) s.keep = false;
		}
	}
	double lx = f.x0 + kPad, rx = f.x1 - kPad;
	for (const Slot& s : slots) {
		if (!s.keep) continue;
		if (s.right) {
			if (rx - s.width < lx) continue;
			set(L, s.w, {rx - s.width, cy0, rx, cy0 + bh2});
			rx -= s.width + kGap;
		} else {
			if (lx + s.width > rx) continue;
			set(L, s.w, {lx, cy0, lx + s.width, cy0 + bh2});
			lx += s.width + kGap;
		}
	}
	return L;
}

Hit hitTest(const Layout& L, Vec2 p) {
	Hit h;
	if (L.frame.isEmpty() || !L.frame.contains(p)) return h;
	h.inside = true;
	if (L.resizable) {
		for (const Grip g : {Grip::NE, Grip::NW, Grip::SE, Grip::SW, Grip::N, Grip::S, Grip::E, Grip::W}) {
			if (L.gripRect(g).contains(p)) {
				h.grip = g;
				return h;
			}
		}
	}
	static const Widget order[] = {Widget::Close, Widget::Window, Widget::Fullscreen, Widget::Collapse, Widget::TabViewer, Widget::TabExport, Widget::Rec, Widget::Play, Widget::Slower,
		Widget::Speed, Widget::Faster, Widget::Fit, Widget::Live, Widget::SkipAfk, Widget::Settings, Widget::Camera, Widget::Bookmark, Widget::Reload, Widget::Export, Widget::Scrubber, Widget::Content,
		Widget::Title};
	for (const Widget w : order) {
		if (L.visible(w) && L.rect(w).contains(p)) {
			h.widget = w;
			return h;
		}
	}
	return h;
}

} // namespace ltl::ui
