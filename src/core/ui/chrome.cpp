#include "core/ui/chrome.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>

#include "core/ui/format.hpp"

namespace ltl::ui {

namespace {

constexpr Rgba kBar{28, 32, 46, 240};
constexpr Rgba kBorder{96, 108, 142, 255};
constexpr Rgba kBtn{54, 60, 84, 255};
constexpr Rgba kBtnHover{80, 92, 130, 255};
constexpr Rgba kBtnDown{114, 130, 182, 255};
constexpr Rgba kBtnOn{58, 104, 190, 255};
constexpr Rgba kBtnOnHover{76, 124, 212, 255};  // a switched-on button under the pointer still has to look switched on
constexpr Rgba kBtnOnDown{96, 146, 232, 255};
constexpr Rgba kBtnOff{36, 40, 54, 255};
constexpr Rgba kInk{234, 238, 248, 255};
constexpr Rgba kInkDim{118, 124, 144, 255};
constexpr Rgba kTrack{10, 12, 18, 255};
constexpr Rgba kActivity{84, 168, 138, 230};
constexpr Rgba kPlayed{70, 120, 220, 110};
constexpr Rgba kPlayhead{255, 255, 255, 255};
constexpr Rgba kMark{255, 196, 58, 255};
constexpr Rgba kSessionTick{150, 156, 210, 255};
constexpr Rgba kHoverLine{255, 255, 255, 120};
constexpr Rgba kGrip{120, 160, 255, 170};
constexpr Rgba kRecRed{236, 62, 62, 255};
constexpr Rgba kRecAmber{242, 182, 62, 255};
constexpr Rgba kRecProblem{255, 120, 56, 255};
constexpr Rgba kRecOff{120, 124, 140, 255};
constexpr Rgba kLiveOn{214, 44, 44, 255};   // the LIVE badge while following
constexpr Rgba kWhite{255, 255, 255, 255};
constexpr Rgba kDarkInk{28, 32, 46, 255};
constexpr Rgba kLoopOn{120, 170, 255, 255};  // the mark under the play button while the loop is on
constexpr Rgba kShade{8, 10, 16, 205};
constexpr Rgba kTipFill{18, 20, 30, 245};
constexpr Rgba kNone{0, 0, 0, 0};
// the FFmpeg / Export tab
constexpr Rgba kTabBack{22, 26, 40, 246};
constexpr Rgba kGo{52, 148, 72, 255};
constexpr Rgba kGoHover{68, 178, 92, 255};
constexpr Rgba kGoDown{92, 204, 116, 255};
constexpr Rgba kGood{116, 214, 128, 255};

constexpr double kTextW = 0.55;  // an average character is this wide, as a fraction of the text's size

DrawOp mkRect(const Rect& r, Rgba fill, Rgba stroke = kNone, double w = 0.0) {
	DrawOp o;
	o.kind = DrawOp::Kind::Rect;
	o.box = r;
	o.fill = fill;
	o.stroke = stroke;
	o.width = w;
	return o;
}

DrawOp mkPoly(std::initializer_list<Vec2> pts, Rgba fill) {
	DrawOp o;
	o.kind = DrawOp::Kind::Poly;
	o.fill = fill;
	for (const Vec2& v : pts) {
		if (o.n < 8) o.p[o.n++] = v;
	}
	return o;
}

DrawOp mkLine(Vec2 a, Vec2 b, double w, Rgba c) {
	DrawOp o;
	o.kind = DrawOp::Kind::Line;
	o.p[0] = a;
	o.p[1] = b;
	o.n = 2;
	o.width = w;
	o.fill = c;
	return o;
}

DrawOp mkDot(Vec2 c, double radius, Rgba col) {
	DrawOp o;
	o.kind = DrawOp::Kind::Dot;
	o.p[0] = c;
	o.n = 1;
	o.radius = radius;
	o.fill = col;
	return o;
}

DrawOp mkText(std::string s, const Rect& box, TextAlign a, double size, Rgba c) {
	DrawOp o;
	o.kind = DrawOp::Kind::Text;
	o.box = box;
	o.text = std::move(s);
	o.align = a;
	o.size = size;
	o.fill = c;
	return o;
}

Rect shrink(const Rect& r, double m) { return {r.x0 + m, r.y0 + m, r.x1 - m, r.y1 - m}; }

// A lighter (d > 0) or darker (d < 0) colour, for a hovered or pressed button whose own colour is not the grey one.
Rgba shade(Rgba c, int d) {
	auto ch = [d](std::uint8_t v) { return static_cast<std::uint8_t>((std::min)(255, (std::max)(0, static_cast<int>(v) + d))); };
	return {ch(c.r), ch(c.g), ch(c.b), c.a};
}

// The square (side s) in the middle of r.
Rect squareIn(const Rect& r, double fraction) {
	const double s = (std::min)(r.width(), r.height()) * fraction;
	const Vec2 c = r.center();
	return {c.x - s * 0.5, c.y - s * 0.5, c.x + s * 0.5, c.y + s * 0.5};
}

// ---- icons: all of them in the square `b`
void iconPlay(DrawList& L, const Rect& b, Rgba c) {
	L.push_back(mkPoly({{b.x0 + b.width() * 0.15, b.y0}, {b.x1, b.center().y}, {b.x0 + b.width() * 0.15, b.y1}}, c));
}

void iconPause(DrawList& L, const Rect& b, Rgba c) {
	const double w = b.width() * 0.3;
	L.push_back(mkRect({b.x0 + b.width() * 0.1, b.y0, b.x0 + b.width() * 0.1 + w, b.y1}, c));
	L.push_back(mkRect({b.x1 - b.width() * 0.1 - w, b.y0, b.x1 - b.width() * 0.1, b.y1}, c));
}

void iconSkip(DrawList& L, const Rect& b, Rgba c, bool forward) {
	const double h = b.width() * 0.5;
	for (int i = 0; i < 2; ++i) {
		const double x0 = b.x0 + h * static_cast<double>(i);
		if (forward) L.push_back(mkPoly({{x0, b.y0}, {x0 + h, b.center().y}, {x0, b.y1}}, c));
		else L.push_back(mkPoly({{x0 + h, b.y0}, {x0 + h, b.y1}, {x0, b.center().y}}, c));
	}
}

void iconCollapse(DrawList& L, const Rect& b, Rgba c, bool collapsed) {
	const double h = b.height() * 0.6;
	const double y0 = b.center().y - h * 0.5;
	if (collapsed) L.push_back(mkPoly({{b.x0, y0 + h}, {b.x1, y0 + h}, {b.center().x, y0}}, c));  // points down: expand
	else L.push_back(mkPoly({{b.x0, y0}, {b.x1, y0}, {b.center().x, y0 + h}}, c));                // points up: collapse
}

void iconFullscreen(DrawList& L, const Rect& b, Rgba c, bool leave) {
	L.push_back(mkRect(b, kNone, c, 1.0));
	if (leave) L.push_back(mkRect(shrink(b, b.width() * 0.28), kNone, c, 1.0));
}

void iconWindow(DrawList& L, const Rect& b, Rgba c) {
	const double d = b.width() * 0.35;
	L.push_back(mkRect({b.x0, b.y0, b.x1 - d, b.y1 - d}, kNone, c, 1.0));
	L.push_back(mkRect({b.x0 + d, b.y0 + d, b.x1, b.y1}, kNone, c, 1.0));
}

void iconClose(DrawList& L, const Rect& b, Rgba c) {
	L.push_back(mkLine({b.x0, b.y0}, {b.x1, b.y1}, 1.4, c));
	L.push_back(mkLine({b.x0, b.y1}, {b.x1, b.y0}, 1.4, c));
}

void iconBookmark(DrawList& L, const Rect& b, Rgba c) {
	L.push_back(mkLine({b.x0 + 0.5, b.y0}, {b.x0 + 0.5, b.y1}, 1.2, c));
	const double mid = b.y0 + b.height() * 0.45;
	L.push_back(mkPoly({{b.x0 + 1.0, mid}, {b.x1, b.y1 - b.height() * 0.275}, {b.x0 + 1.0, b.y1}}, c));
}

// a film strip: a frame with a play triangle in it
void iconExport(DrawList& L, const Rect& b, Rgba c) {
	const double w = b.width() * 0.5, h = b.height() * 0.36;
	const Vec2 m = b.center();
	const Rect box{m.x - w, m.y - h, m.x + w, m.y + h};
	L.push_back(mkLine({box.x0, box.y0}, {box.x1, box.y0}, 1.2, c));
	L.push_back(mkLine({box.x1, box.y0}, {box.x1, box.y1}, 1.2, c));
	L.push_back(mkLine({box.x1, box.y1}, {box.x0, box.y1}, 1.2, c));
	L.push_back(mkLine({box.x0, box.y1}, {box.x0, box.y0}, 1.2, c));
	const double t = h * 0.8;
	L.push_back(mkPoly({{m.x - t * 0.5, m.y - t}, {m.x + t, m.y}, {m.x - t * 0.5, m.y + t}}, c));
}

void iconReload(DrawList& L, const Rect& b, Rgba c) {
	const Vec2 m = b.center();
	const double r = (std::min)(b.width(), b.height()) * 0.42;
	const double pi = 3.14159265358979323846;
	const double a0 = pi * 0.25, a1 = pi * 1.75;
	Vec2 prev{m.x + r * std::cos(a0), m.y + r * std::sin(a0)};
	constexpr int kSeg = 7;
	for (int i = 1; i <= kSeg; ++i) {
		const double a = a0 + (a1 - a0) * static_cast<double>(i) / kSeg;
		const Vec2 next{m.x + r * std::cos(a), m.y + r * std::sin(a)};
		L.push_back(mkLine(prev, next, 1.2, c));
		prev = next;
	}
	// the arrow head at the start of the arc, pointing along it
	const Vec2 tip{m.x + r * std::cos(a0), m.y + r * std::sin(a0)};
	const double e = r * 0.9;
	L.push_back(mkPoly({{tip.x + e * 0.2, tip.y + e * 0.9}, {tip.x - e * 0.7, tip.y - e * 0.1}, {tip.x + e * 0.9, tip.y - e * 0.3}}, c));
}

// a cog: a ring with eight teeth and a hub
void iconSettings(DrawList& L, const Rect& b, Rgba c) {
	const Vec2 m = b.center();
	const double r = (std::min)(b.width(), b.height()) * 0.32;
	const double pi = 3.14159265358979323846;
	constexpr int kSeg = 12, kTeeth = 8;
	Vec2 prev{m.x + r, m.y};
	for (int i = 1; i <= kSeg; ++i) {
		const double a = 2.0 * pi * static_cast<double>(i) / kSeg;
		const Vec2 next{m.x + r * std::cos(a), m.y + r * std::sin(a)};
		L.push_back(mkLine(prev, next, 1.2, c));
		prev = next;
	}
	for (int i = 0; i < kTeeth; ++i) {
		const double a = 2.0 * pi * static_cast<double>(i) / kTeeth;
		L.push_back(mkLine({m.x + r * 1.25 * std::cos(a), m.y + r * 1.25 * std::sin(a)}, {m.x + r * 1.8 * std::cos(a), m.y + r * 1.8 * std::sin(a)}, 1.6, c));
	}
	L.push_back(mkDot(m, r * 0.3, c));
}

double textSize(const Rect& r, double cap) { return (std::min)(cap, (std::max)(4.0, r.height() * 0.55)); }

const char* cameraWord(view::CameraMode m) {
	switch (m) {
		case view::CameraMode::FollowEdits: return "Edit";
		case view::CameraMode::FollowEditor: return "Cam";
		case view::CameraMode::FitLevel: return "All";
		case view::CameraMode::Free: return "Free";
	}
	return "?";
}

const char* cameraName(view::CameraMode m) {
	switch (m) {
		case view::CameraMode::FollowEdits: return "follow edits";
		case view::CameraMode::FollowEditor: return "follow the editor's camera";
		case view::CameraMode::FitLevel: return "whole level";
		case view::CameraMode::Free: return "free";
	}
	return "?";
}

bool enabledFor(Widget w, const ChromeInput& in) {
	switch (w) {
		case Widget::Play: case Widget::Slower: case Widget::Speed: case Widget::Faster: case Widget::Fit: case Widget::Live: case Widget::Camera:
		case Widget::SkipAfk:
			return in.hasSession;
		case Widget::Bookmark: return in.canBookmark;
		default: return true;
	}
}

// The LIVE badge: red while the viewer follows the recording, amber while it catches up, a plain button with a red dot when it is
// somewhere else (the button goes live).
void drawLive(DrawList& L, const ChromeInput& in, const Rect& r) {
	const bool enabled = enabledFor(Widget::Live, in);
	const bool hover = in.hover == Widget::Live, down = in.pressed == Widget::Live;
	Rgba fill = kBtn, ink = kInk;
	bool dot = false;
	if (!enabled) {
		fill = kBtnOff;
		ink = kInkDim;
	} else {
		switch (in.transport.live) {
			case LiveState::Following: fill = down ? shade(kLiveOn, -40) : hover ? shade(kLiveOn, 30) : kLiveOn; ink = kWhite; break;
			case LiveState::CatchingUp: fill = down ? shade(kRecAmber, -40) : hover ? shade(kRecAmber, 20) : kRecAmber; ink = kDarkInk; break;
			case LiveState::Detached:
			case LiveState::Off: fill = down ? kBtnDown : hover ? kBtnHover : kBtn; dot = true; break;
		}
	}
	L.push_back(mkRect(r, fill));
	Rect box = r;
	if (dot) {
		const double rad = (std::min)(2.5, r.height() * 0.15);
		L.push_back(mkDot({r.x0 + rad + 4.0, r.center().y}, rad, kRecRed));  // (only an enabled badge has a dot)
		box.x0 += rad * 2.0 + 6.0;
	}
	L.push_back(mkText("LIVE", box, TextAlign::Center, textSize(r, 6.5), ink));
}

void drawButton(DrawList& L, const ChromeInput& in, Widget w) {
	if (!in.layout.visible(w)) return;
	const Rect r = in.layout.rect(w);
	if (w == Widget::Live) {
		drawLive(L, in, r);
		return;
	}
	const bool enabled = enabledFor(w, in);
	const bool active = (w == Widget::Fit && in.transport.fitting) || (w == Widget::SkipAfk && in.transport.skipIdle) ||
		(w == Widget::TabViewer && !in.exportTab) || (w == Widget::TabExport && in.exportTab);
	Rgba fill = kBtn;
	if (!enabled) fill = kBtnOff;
	else if (active) fill = in.pressed == w ? kBtnOnDown : in.hover == w ? kBtnOnHover : kBtnOn;
	else if (in.pressed == w) fill = kBtnDown;
	else if (in.hover == w) fill = kBtnHover;
	L.push_back(mkRect(r, fill));
	const Rgba ink = enabled ? kInk : kInkDim;
	const Rect b = squareIn(r, 0.55);
	switch (w) {
		case Widget::Play:
			if (in.transport.playing) iconPause(L, b, ink);
			else iconPlay(L, b, ink);
			if (in.transport.loop) L.push_back(mkLine({r.x0 + 4.0, r.y0 + 1.5}, {r.x1 - 4.0, r.y0 + 1.5}, 1.5, kLoopOn));  // the loop is on
			break;
		case Widget::TabViewer:
		case Widget::TabExport: {
			const bool viewer = w == Widget::TabViewer;
			L.push_back(mkText(viewer ? "Viewer" : "FFmpeg / Export", shrink(r, 1.0), TextAlign::Center, textSize(r, 6.5), ink));
			if (active) L.push_back(mkLine({r.x0 + 2.0, r.y0 + 0.75}, {r.x1 - 2.0, r.y0 + 0.75}, 1.5, kLoopOn));  // the open tab
			break;
		}
		case Widget::Slower: iconSkip(L, b, ink, false); break;
		case Widget::Faster: iconSkip(L, b, ink, true); break;
		case Widget::Speed: L.push_back(mkText(formatSpeed(in.transport.speed), r, TextAlign::Center, textSize(r, 7.5), ink)); break;
		case Widget::Fit: L.push_back(mkText("fit", r, TextAlign::Center, textSize(r, 6.5), ink)); break;
		case Widget::Camera: L.push_back(mkText(cameraWord(in.transport.camera), r, TextAlign::Center, textSize(r, 6.5), ink)); break;
		case Widget::Bookmark: iconBookmark(L, b, ink); break;
		case Widget::Reload: iconReload(L, b, ink); break;
		case Widget::Export: iconExport(L, b, ink); break;
		case Widget::SkipAfk:
			L.push_back(mkText("afk", r, TextAlign::Center, textSize(r, 6.5), ink));
			if (active) L.push_back(mkLine({r.x0 + 4.0, r.y0 + 1.5}, {r.x1 - 4.0, r.y0 + 1.5}, 1.5, kLoopOn));  // skipping is on
			break;
		case Widget::Settings: iconSettings(L, b, ink); break;
		case Widget::Collapse: iconCollapse(L, b, ink, in.collapsed); break;
		case Widget::Fullscreen: iconFullscreen(L, b, ink, in.mode == Mode::Fullscreen); break;
		case Widget::Window: iconWindow(L, b, ink); break;
		case Widget::Close: iconClose(L, b, ink); break;
		default: break;
	}
}

// The part of the controls row between the two clusters of buttons.
// The END of a long text, with dots in front: what matters in a path or in a tool's error message.
std::string keepEnd(const std::string& s, std::size_t maxChars) {
	std::size_t i = s.size(), count = 0;
	const auto continuation = [&](std::size_t at) { return (static_cast<unsigned char>(s[at]) & 0xC0) == 0x80; };
	while (i > 0 && count < maxChars) {
		--i;
		while (i > 0 && continuation(i)) --i;
		++count;
	}
	if (i == 0) return s;
	for (int k = 0; k < 3 && i < s.size(); ++k) {  // room for the dots
		++i;
		while (i < s.size() && continuation(i)) ++i;
	}
	return "..." + s.substr(i);
}

std::string exportText(const ExportItem& it, const ExportView& v) {
	switch (it.slot) {
		case ExportSlot::RowLabel: return exportRowLabel(it.index);
		case ExportSlot::RowValue: return it.index >= 0 && it.index < kExportRows ? v.values[static_cast<std::size_t>(it.index)] : std::string();
		case ExportSlot::AreaLabel: return "Area";
		case ExportSlot::AreaValue: return v.area;
		case ExportSlot::KeepLabel: return "Keep";
		case ExportSlot::KeepValue: return v.keep;
		case ExportSlot::FolderLabel: return "Save to";
		case ExportSlot::FolderValue: return v.folder;
		case ExportSlot::FfmpegStatus: return v.ffmpegStatus;
		case ExportSlot::FfmpegPath: return v.ffmpegPath;
		case ExportSlot::FfmpegDetail: return v.ffmpegDetail;
		case ExportSlot::Summary: return v.summary;
		case ExportSlot::RunStatus: return v.runStatus;
		case ExportSlot::RunDetail: return v.runDetail;
		case ExportSlot::Notice:
			return it.index == 0   ? "Video export is only available on Windows."
				: it.index == 1 ? "Recording and the replay viewer work on this device."
								: "Export the recording from a Windows PC.";
		case ExportSlot::None:
		case ExportSlot::ProgressBar: break;
	}
	return {};
}

void drawExportTab(DrawList& L, const ChromeInput& in) {
	const ExportView& v = in.exportView;
	if (!in.layout.visible(Widget::Content)) return;
	L.push_back(mkRect(in.layout.rect(Widget::Content), kTabBack));
	for (const ExportItem& it : in.exportItems) {
		const Rect& r = it.rect;
		const double size = (std::min)(12.0, (std::max)(4.0, r.height() * 0.55));
		const std::size_t fit = static_cast<std::size_t>((std::max)(1.0, r.width() / (size * kTextW)));
		switch (it.kind) {
			case ExportItem::Kind::Label: L.push_back(mkText(exportText(it, v), r, TextAlign::Left, size, kInk)); break;
			case ExportItem::Kind::Field: {
				L.push_back(mkRect(r, kTrack));
				const bool path = it.slot == ExportSlot::FolderValue;
				const std::string s = exportText(it, v);
				L.push_back(mkText(path ? keepEnd(s, fit) : ellipsize(s, fit), shrink(r, (std::min)(1.5, r.height() * 0.1)), TextAlign::Center, size, kInk));
				break;
			}
			case ExportItem::Kind::Button: {
				const bool enabled = exportControlEnabled(it.control, v);
				const bool go = it.control == ExportControl::Export;
				Rgba fill = go ? kGo : kBtn;
				if (!enabled) fill = kBtnOff;
				else if (in.exportPressed == it.control) fill = go ? kGoDown : kBtnDown;
				else if (in.exportHover == it.control) fill = go ? kGoHover : kBtnHover;
				L.push_back(mkRect(r, fill, kBorder, 0.5));
				L.push_back(mkText(exportButtonText(it.control), r, TextAlign::Center, size, enabled ? kInk : kInkDim));
				break;
			}
			case ExportItem::Kind::Bar: {
				if (v.progress < 0.0) break;
				L.push_back(mkRect(r, kTrack));
				const double p = (std::min)(v.progress, 1.0);
				if (p > 0.0) L.push_back(mkRect({r.x0, r.y0, r.x0 + r.width() * p, r.y1}, kGo));
				break;
			}
			case ExportItem::Kind::Text: {
				const std::string s = exportText(it, v);
				if (s.empty()) break;
				Rgba ink = kInk;
				TextAlign align = TextAlign::Left;
				std::string shown = ellipsize(s, fit);
				if (it.slot == ExportSlot::FfmpegStatus) {
					ink = v.tool == ExportView::Tool::Ready ? kGood : v.tool == ExportView::Tool::Broken ? kRecProblem : kRecAmber;
				} else if (it.slot == ExportSlot::FfmpegPath || it.slot == ExportSlot::FfmpegDetail) {
					ink = kInkDim;
					shown = keepEnd(s, fit);
				} else if (it.slot == ExportSlot::Summary) {
					ink = v.summaryOk ? kInk : kRecAmber;
					align = TextAlign::Center;
				} else if (it.slot == ExportSlot::RunDetail) {
					align = TextAlign::Right;
					shown = keepEnd(s, fit);
				} else if (it.slot == ExportSlot::Notice) {
					align = TextAlign::Center;
				}
				L.push_back(mkText(shown, r, align, size, ink));
				break;
			}
		}
	}
}

bool controlsGap(const Layout& L, Rect& out) {
	double left = -1.0, right = -1.0, y0 = 0.0, y1 = 0.0;
	bool any = false;
	for (const Widget w : {Widget::Play, Widget::Slower, Widget::Speed, Widget::Faster, Widget::Fit, Widget::Live, Widget::SkipAfk}) {
		if (!L.visible(w)) continue;
		const Rect r = L.rect(w);
		left = (std::max)(left, r.x1);
		y0 = r.y0;
		y1 = r.y1;
		any = true;
	}
	for (const Widget w : {Widget::Settings, Widget::Camera, Widget::Bookmark, Widget::Reload, Widget::Export}) {
		if (!L.visible(w)) continue;
		const Rect r = L.rect(w);
		right = right < 0.0 ? r.x0 : (std::min)(right, r.x0);
		y0 = r.y0;
		y1 = r.y1;
		any = true;
	}
	if (!any) return false;
	if (left < 0.0) left = L.frame.x0 + 4.0;
	if (right < 0.0) right = L.frame.x1 - 4.0;
	out = {left + 3.0, y0, right - 3.0, y1};
	return out.width() > 6.0;
}

double playheadX(const ChromeInput& in) {
	const Rect& t = in.layout.track;
	if (t.isEmpty()) return 0.0;
	const double f = std::isfinite(in.transport.fraction) ? (std::min)((std::max)(in.transport.fraction, 0.0), 1.0) : 0.0;
	return t.x0 + f * t.width();
}

long long quant(double v, double step) { return std::isfinite(v) ? std::llround(v / step) : 0; }

bool staticDiffers(const ChromeInput& a, const ChromeInput& b) {
	return !(a.layout.frame == b.layout.frame) || !(a.layout.track == b.layout.track) || a.mode != b.mode || a.collapsed != b.collapsed ||
		a.layout.visible(Widget::Window) != b.layout.visible(Widget::Window) || a.layout.recCompact != b.layout.recCompact ||
		a.layout.visible(Widget::Faster) != b.layout.visible(Widget::Faster) || a.layout.visible(Widget::Reload) != b.layout.visible(Widget::Reload) || a.layout.visible(Widget::Export) != b.layout.visible(Widget::Export) ||
		a.layout.visible(Widget::SkipAfk) != b.layout.visible(Widget::SkipAfk) || a.layout.visible(Widget::Settings) != b.layout.visible(Widget::Settings) || a.transport.skipIdle != b.transport.skipIdle ||
		a.layout.visible(Widget::Camera) != b.layout.visible(Widget::Camera) || a.layout.visible(Widget::Fit) != b.layout.visible(Widget::Fit) ||
		a.layout.visible(Widget::Live) != b.layout.visible(Widget::Live) || a.transport.live != b.transport.live || a.transport.loop != b.transport.loop ||
		a.title != b.title || a.hasSession != b.hasSession || a.canBookmark != b.canBookmark || a.transport.playing != b.transport.playing ||
		a.transport.speed != b.transport.speed || a.transport.fitting != b.transport.fitting || a.transport.fitSaturated != b.transport.fitSaturated ||
		a.transport.camera != b.transport.camera || a.transport.cameraFallback != b.transport.cameraFallback || a.overlay.kind != b.overlay.kind ||
		a.overlay.text != b.overlay.text || quant(a.overlay.progress, 0.01) != quant(b.overlay.progress, 0.01) || a.hover != b.hover ||
		a.pressed != b.pressed || a.grip != b.grip || a.scrubberRevision != b.scrubberRevision || (a.scrubber == nullptr) != (b.scrubber == nullptr) ||
		a.exportTab != b.exportTab ||
		(a.exportTab && (!(a.exportView == b.exportView) || a.exportHover != b.exportHover || a.exportPressed != b.exportPressed ||
			a.exportItems.size() != b.exportItems.size() || !(a.layout.rect(Widget::Content) == b.layout.rect(Widget::Content))));
}

bool dynamicDiffers(const ChromeInput& a, const ChromeInput& b) {
	return quant(playheadX(a), 0.25) != quant(playheadX(b), 0.25) || a.transport.scrubbing != b.transport.scrubbing || a.rec.kind != b.rec.kind ||
		a.rec.dotOn != b.rec.dotOn || a.rec.text != b.rec.text || a.transport.positionMs / 1000 != b.transport.positionMs / 1000 ||
		a.transport.totalMs / 1000 != b.transport.totalMs / 1000 || a.tooltip != b.tooltip || quant(a.scrubberX, 0.5) != quant(b.scrubberX, 0.5) ||
		(!a.tooltip.empty() && (quant(a.tooltipAt.x, 1.0) != quant(b.tooltipAt.x, 1.0) || quant(a.tooltipAt.y, 1.0) != quant(b.tooltipAt.y, 1.0)));
}

} // namespace

double approxTextWidth(const std::string& text, double size) { return static_cast<double>(codePoints(text)) * size * kTextW; }

std::string widgetTip(Widget w, const ChromeInput& in) {
	switch (w) {
		case Widget::Collapse: return in.collapsed ? "Expand the panel" : "Collapse to the title bar";
		case Widget::Fullscreen: return in.mode == Mode::Fullscreen ? "Leave fullscreen" : "Fullscreen";
		case Widget::Window: return in.mode == Mode::Window ? "Put the viewer back into the game" : "Open the viewer in a window of its own";
		case Widget::Close: return "Close the viewer";
		case Widget::TabViewer: return "The replay";
		case Widget::TabExport: return "Set up FFmpeg and export a video";
		case Widget::Play: {
			std::string s = in.transport.playing ? "Pause" : "Play";
			if (in.transport.loop) s += " (looping)";
			return s;
		}
		case Widget::Slower: return "Slower";
		case Widget::Speed: return "Back to normal speed (1x)";
		case Widget::Faster: return "Faster";
		case Widget::Fit: {
			if (in.transport.fitting) return "Stop fitting the recording to a fixed time";
			const std::string f = formatFit(in.transport.fitTargetMs);  // "fit 30s"
			return "Play the whole recording in " + (f.size() > 4 ? f.substr(4) : f);
		}
		case Widget::Live: {
			const std::string behind = formatClock(in.transport.liveBehindMs);
			switch (in.transport.live) {
				case LiveState::Following: return "Live: following the recording as it is made";
				case LiveState::CatchingUp: return "Catching up with the recording: " + behind + " behind";
				case LiveState::Detached: return "Go live (" + behind + " behind)";
				case LiveState::Off: break;
			}
			return {};
		}
		case Widget::Camera: {
			std::string s = std::string("Camera: ") + cameraName(in.transport.camera);
			if (in.transport.cameraFallback) s += " (no camera was recorded: following edits)";
			return s;
		}
		case Widget::Bookmark: return in.canBookmark ? "Add a bookmark here" : "No recording is being made: nothing to bookmark";
		case Widget::Reload: return "Open the recording again, with everything recorded so far";
		case Widget::Export: return "Export this recording as a video file (FFmpeg)";
		case Widget::SkipAfk: {
			if (!in.transport.skipIdle) return "Skip AFK is off: click to play the stretches without edits in a moment";
			std::string s = "Skip AFK is on: stretches without edits play in a moment";
			if (in.transport.skippedMs > 0) s += " (" + formatClock(in.transport.skippedMs) + " skipped)";
			return s + ". Click to play everything at its real length";
		}
		case Widget::Settings: return "Open the settings of Level Timelapse";
		case Widget::Rec: return in.rec.tooltip;
		default: return {};
	}
}

void Chrome::clear() {
	if (!have_ && static_.empty() && dynamic_.empty()) return;  // already empty: nothing for the host to redraw
	static_.clear();
	dynamic_.clear();
	have_ = false;
	++staticRev_;
	++dynamicRev_;
}

Chrome::Changed Chrome::update(const ChromeInput& in) {
	Changed c;
	if (!have_ || staticDiffers(prev_, in)) {
		buildStatic(in);
		++staticRev_;
		c.statics = true;
	}
	if (c.statics || dynamicDiffers(prev_, in)) {
		buildDynamic(in);
		++dynamicRev_;
		c.dynamics = true;
	}
	if (!have_ || c.statics || c.dynamics) prev_ = in;
	have_ = true;
	return c;
}

void Chrome::buildStatic(const ChromeInput& in) {
	DrawList& L = static_;
	L.clear();
	const Layout& lay = in.layout;
	if (lay.frame.isEmpty() || in.mode == Mode::Hidden) return;

	// ---- the title bar
	L.push_back(mkRect(lay.rect(Widget::Title), kBar));
	if (!lay.titleText.isEmpty() && !in.title.empty()) {
		const double size = textSize(lay.rect(Widget::Title), 8.0);
		const std::size_t fit = static_cast<std::size_t>((std::max)(0.0, lay.titleText.width() / (size * kTextW)));
		L.push_back(mkText(ellipsize(in.title, fit), lay.titleText, TextAlign::Left, size, kInk));
	}
	for (const Widget w : {Widget::Collapse, Widget::Fullscreen, Widget::Window, Widget::Close, Widget::TabViewer, Widget::TabExport}) drawButton(L, in, w);

	if (!lay.collapsed && in.exportTab) drawExportTab(L, in);
	if (!lay.collapsed && !in.exportTab) {
		// ---- the time line
		const Rect scrub = lay.rect(Widget::Scrubber);
		if (lay.visible(Widget::Scrubber)) L.push_back(mkRect(scrub, kBar));
		const Rect& t = lay.track;
		if (!t.isEmpty()) {
			L.push_back(mkRect(t, kTrack));
			if (in.scrubber != nullptr && !in.scrubber->empty()) {
				const ScrubberModel& m = *in.scrubber;
				for (std::size_t i = 0; i < m.activity.size(); ++i) {
					const std::uint8_t a = m.activity[i];
					if (a == 0) continue;
					const double x0 = t.x0 + static_cast<double>(i) * m.columnWidth;
					const double x1 = (std::min)(x0 + m.columnWidth, t.x1);
					if (x1 <= x0) continue;
					const double h = (std::max)(1.0, t.height() * static_cast<double>(a) / 255.0);
					L.push_back(mkRect({x0, t.y0, x1, t.y0 + h}, kActivity));
				}
				for (const double sx : m.sessionStarts) {
					const double x = t.x0 + sx;
					L.push_back(mkLine({x, scrub.y0 + 1.0}, {x, scrub.y1 - 1.0}, 1.0, kSessionTick));
				}
				for (const BookmarkMark& b : m.bookmarks) {
					const double x = t.x0 + b.x;
					const double w = b.count > 1 ? 3.0 : 2.0;
					L.push_back(mkRect({x - w * 0.5, scrub.y0 + 1.0, x + w * 0.5, scrub.y1 - 1.0}, kMark));
				}
			}
		}

		// ---- the controls
		const Rect controls = {lay.frame.x0, lay.frame.y0, lay.frame.x1, scrub.y0};
		if (lay.visible(Widget::Scrubber)) L.push_back(mkRect(controls, kBar));
		for (const Widget w : {Widget::Play, Widget::Slower, Widget::Speed, Widget::Faster, Widget::Fit, Widget::Live, Widget::SkipAfk, Widget::Settings, Widget::Camera,
				 Widget::Bookmark, Widget::Reload, Widget::Export})
			drawButton(L, in, w);

		// ---- the picture's cover while there is nothing to show yet
		if (in.overlay.kind != Overlay::Kind::None && lay.visible(Widget::Content)) {
			const Rect c = lay.rect(Widget::Content);
			L.push_back(mkRect(c, kShade));
			std::string text = in.overlay.text;
			if (in.overlay.kind == Overlay::Kind::Loading && in.overlay.progress >= 0.0) {
				const double p = (std::min)(in.overlay.progress, 1.0);
				text += " " + std::to_string(static_cast<int>(p * 100.0)) + "%";
				if (c.width() >= 24.0 && c.height() >= 24.0) {  // a picture area too small for a bar under the text gets none
					const double w = c.width() * 0.6;
					const double x0 = c.center().x - w * 0.5;
					L.push_back(mkRect({x0, c.center().y - 8.0, x0 + w, c.center().y - 6.0}, kTrack));
					if (p > 0.0) L.push_back(mkRect({x0, c.center().y - 8.0, x0 + w * p, c.center().y - 6.0}, kPlayed));
				}
			}
			const Rgba ink = in.overlay.kind == Overlay::Kind::Error ? kRecProblem : kInk;
			if (!text.empty()) L.push_back(mkText(text, shrink(c, (std::min)(6.0, (std::min)(c.width(), c.height()) * 0.25)), TextAlign::Center, 8.0, ink));
		}
	}

	// ---- the frame, and the resize grip under the pointer
	if (lay.resizable && in.grip != Grip::None) {
		const Rect g = lay.gripRect(in.grip);
		if (g.width() > 0.0 && g.height() > 0.0) L.push_back(mkRect(g, kGrip));  // (a grip of a tiny frame can have no area)
	}
	L.push_back(mkRect(lay.frame, kNone, kBorder, 1.0));
}

void Chrome::buildDynamic(const ChromeInput& in) {
	DrawList& L = dynamic_;
	L.clear();
	const Layout& lay = in.layout;
	if (lay.frame.isEmpty() || in.mode == Mode::Hidden) return;

	// ---- the REC indicator
	if (lay.visible(Widget::Rec)) {
		const Rect r = lay.rect(Widget::Rec);
		Rgba col = kRecOff;
		switch (in.rec.kind) {
			case RecView::Kind::Recording: col = kRecRed; break;
			case RecView::Kind::Paused: col = kRecAmber; break;
			case RecView::Kind::Problem: col = kRecProblem; break;
			case RecView::Kind::Off: col = kRecOff; break;
		}
		const double rad = (std::min)(3.0, r.height() * 0.3);
		const Vec2 c{r.x0 + rad + 1.0, r.center().y};
		if (in.rec.dotOn) L.push_back(mkDot(c, rad, col));
		else L.push_back(mkDot(c, rad, Rgba{col.r, col.g, col.b, 60}));
		if (!lay.recCompact && !in.rec.text.empty()) {
			const Rect box{c.x + rad + 3.0, r.y0, r.x1, r.y1};
			L.push_back(mkText(in.rec.text, box, TextAlign::Left, textSize(r, 7.5), col));
		}
	}

	if (!lay.collapsed) {
		// ---- the playhead
		const Rect& t = lay.track;
		if (in.hasSession && !t.isEmpty()) {
			const double x = playheadX(in);
			if (x > t.x0) L.push_back(mkRect({t.x0, t.y0, x, t.y1}, kPlayed));
			const Rect scrub = lay.rect(Widget::Scrubber);
			L.push_back(mkLine({x, scrub.y0}, {x, scrub.y1}, 2.0, kPlayhead));
			if (in.scrubberX >= 0.0 && !in.transport.scrubbing) {
				const double hx = t.x0 + (std::min)(in.scrubberX, t.width());
				L.push_back(mkLine({hx, t.y0}, {hx, t.y1}, 1.0, kHoverLine));
			}
		}
		// ---- the time
		Rect gap;
		if (in.hasSession && in.transport.totalMs > 0 && controlsGap(lay, gap)) {
			const double size = textSize(gap, 7.0);
			std::string s = formatClock(in.transport.positionMs) + " / " + formatClock(in.transport.totalMs);
			if (approxTextWidth(s, size) > gap.width()) s = formatClock(in.transport.positionMs);
			if (approxTextWidth(s, size) <= gap.width()) L.push_back(mkText(s, gap, TextAlign::Center, size, kInk));
		}
	}

	// ---- the tooltip
	if (!in.tooltip.empty()) {
		const double size = 7.5;
		const Vec2 at{std::isfinite(in.tooltipAt.x) ? in.tooltipAt.x : lay.frame.center().x,
			std::isfinite(in.tooltipAt.y) ? in.tooltipAt.y : lay.frame.center().y};
		const double w = (std::min)(approxTextWidth(in.tooltip, size) + 8.0, lay.frame.width());
		const double h = (std::min)(size + 6.0, lay.frame.height());
		double x0 = at.x - w * 0.5;
		x0 = (std::min)((std::max)(x0, lay.frame.x0), (std::max)(lay.frame.x0, lay.frame.x1 - w));
		double y0 = at.y + 10.0;
		if (y0 + h > lay.frame.y1) y0 = at.y - 10.0 - h;
		y0 = (std::min)((std::max)(y0, lay.frame.y0), (std::max)(lay.frame.y0, lay.frame.y1 - h));  // always inside the panel
		const Rect box{x0, y0, x0 + w, y0 + h};
		L.push_back(mkRect(box, kTipFill, kBorder, 1.0));
		L.push_back(mkText(in.tooltip, shrink(box, (std::min)(2.0, (std::min)(w, h) * 0.25)), TextAlign::Center, size, kInk));
	}
}

} // namespace ltl::ui
