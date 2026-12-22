#include "core/ui/panel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace ltl::ui {

namespace {
// lo wins when the range is empty (lo > hi): the callers keep lo <= hi, but a stale input must not produce a value outside [lo, ...)
double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
bool finiteAll(double a, double b, double c, double d) { return std::isfinite(a) && std::isfinite(b) && std::isfinite(c) && std::isfinite(d); }
} // namespace

PanelModel::PanelModel(PanelConfig cfg) : cfg_(cfg) { placeDefault(); }

Size PanelModel::minSize() const {
	return {(std::min)(cfg_.minPanel.w, screen_.w), (std::min)(cfg_.minPanel.h, screen_.h)};
}

Size PanelModel::maxSize() const {
	const Size mn = minSize();
	return {(std::max)(mn.w, screen_.w * cfg_.maxScreenFraction), (std::max)(mn.h, screen_.h * cfg_.maxScreenFraction)};
}

void PanelModel::placeDefault() {
	const Size mn = minSize();
	const Size mx = maxSize();
	const double w = clampd(cfg_.defaultSize.w, mn.w, mx.w);
	const double h = clampd(cfg_.defaultSize.h, mn.h, mx.h);
	const double x1 = screen_.w - (std::min)(cfg_.margin, (std::max)(0.0, screen_.w - w));
	const double y1 = screen_.h - (std::min)(cfg_.margin, (std::max)(0.0, screen_.h - h));
	pip_ = {x1 - w, y1 - h, x1, y1};
	collapsed_ = false;
	clampPlace();
	rememberAnchors();
}

void PanelModel::setScreen(Size s) {
	if (!(s.w >= 1.0) || !(s.h >= 1.0) || !std::isfinite(s.w) || !std::isfinite(s.h)) return;
	if (s.w == screen_.w && s.h == screen_.h) return;
	screen_ = s;
	// the size first (a smaller screen may not fit it), then the place from the anchors
	const Size mn = minSize();
	const Size mx = maxSize();
	const double w = clampd(pip_.width(), mn.w, mx.w);
	const double h = clampd(pip_.height(), mn.h, mx.h);
	const double x0 = anchorRight_ ? screen_.w - marginRight_ - w : pip_.x0;
	// a panel near the top keeps its distance from the top edge; one near the bottom keeps its bottom edge (a collapsed one its bar)
	const double y1 = anchorTop_ ? screen_.h - marginTop_ : (collapsed_ ? pip_.y1 : pip_.y0 + h);
	pip_ = {x0, y1 - h, x0 + w, y1};
	clampPlace();
}

void PanelModel::setMode(Mode m) {
	mode_ = m;
	if (m == Mode::Pip) clampPlace();
}

void PanelModel::setCollapsed(bool c) {
	collapsed_ = c;
	clampPlace();  // expanding near the bottom needs room: the panel moves up
	rememberAnchors();
}

Rect PanelModel::frame() const {
	switch (mode_) {
		case Mode::Hidden: return Rect::nothing();
		case Mode::Fullscreen:
		case Mode::Window: return {0.0, 0.0, screen_.w, screen_.h};
		case Mode::Pip: return collapsed_ ? collapsedFrame() : pip_;
	}
	return Rect::nothing();
}

void PanelModel::clampPlace() {
	const double w = pip_.width();
	const double h = pip_.height();
	const double x0 = clampd(pip_.x0, 0.0, (std::max)(0.0, screen_.w - w));
	// expanded: the whole panel is on the screen; collapsed: its title bar is (the panel hangs from its top edge)
	const double lowTop = collapsed_ ? cfg_.titleH : h;
	const double y1 = clampd(pip_.y1, (std::min)(lowTop, screen_.h), screen_.h);
	pip_ = {x0, y1 - h, x0 + w, y1};
}

void PanelModel::rememberAnchors() {
	marginRight_ = screen_.w - pip_.x1;
	marginTop_ = screen_.h - pip_.y1;
	anchorRight_ = pip_.center().x > screen_.w * 0.5;
	anchorTop_ = (screen_.h - pip_.y1) <= pip_.y0;  // the nearer edge (the top edge above the middle is no test for a panel that is half the screen tall)
}

void PanelModel::setPipRect(const Rect& r) {
	if (!finiteAll(r.x0, r.y0, r.x1, r.y1)) return;
	const Size mn = minSize();
	const Size mx = maxSize();
	const double w = clampd(std::fabs(r.x1 - r.x0), mn.w, mx.w);
	const double h = clampd(std::fabs(r.y1 - r.y0), mn.h, mx.h);
	const double x0 = (std::min)(r.x0, r.x1);
	const double y1 = (std::max)(r.y0, r.y1);
	pip_ = {x0, y1 - h, x0 + w, y1};
	clampPlace();
	rememberAnchors();
}

void PanelModel::beginGesture() {
	gestureStart_ = pip_;
	gestureScreen_ = screen_;
}

// The screen changed in the middle of a gesture: the start no longer fits it, so the gesture goes on from where the panel is now
// (the panel may jump by what the pointer had already moved it, which is better than a start that is off the screen).
void PanelModel::rebase() {
	gestureStart_ = pip_;
	gestureScreen_ = screen_;
}

void PanelModel::moveGesture(double dx, double dy) {
	if (mode_ != Mode::Pip || !std::isfinite(dx) || !std::isfinite(dy)) return;
	if (gestureScreen_.w != screen_.w || gestureScreen_.h != screen_.h) rebase();
	const double w = gestureStart_.width();
	const double h = gestureStart_.height();
	pip_ = {gestureStart_.x0 + dx, gestureStart_.y1 + dy - h, gestureStart_.x0 + dx + w, gestureStart_.y1 + dy};
	clampPlace();
}

void PanelModel::resizeGesture(Grip g, double dx, double dy) {
	if (mode_ != Mode::Pip || collapsed_ || g == Grip::None || !std::isfinite(dx) || !std::isfinite(dy)) return;
	if (gestureScreen_.w != screen_.w || gestureScreen_.h != screen_.h) rebase();
	const bool west = g == Grip::W || g == Grip::NW || g == Grip::SW;
	const bool east = g == Grip::E || g == Grip::NE || g == Grip::SE;
	const bool north = g == Grip::N || g == Grip::NE || g == Grip::NW;
	const bool south = g == Grip::S || g == Grip::SE || g == Grip::SW;
	const Size mn = minSize();
	const Size mx = maxSize();
	Rect r = gestureStart_;
	if (west) r.x0 = clampd(gestureStart_.x0 + dx, (std::max)(0.0, r.x1 - mx.w), r.x1 - mn.w);
	if (east) r.x1 = clampd(gestureStart_.x1 + dx, r.x0 + mn.w, (std::min)(screen_.w, r.x0 + mx.w));
	if (north) r.y1 = clampd(gestureStart_.y1 + dy, r.y0 + mn.h, (std::min)(screen_.h, r.y0 + mx.h));
	if (south) r.y0 = clampd(gestureStart_.y0 + dy, (std::max)(0.0, r.y1 - mx.h), r.y1 - mn.h);
	pip_ = r;
	clampPlace();
}

void PanelModel::endGesture() { rememberAnchors(); }

std::string PanelModel::serialize() const {
	char buf[160];
	std::snprintf(buf, sizeof buf, "pip=%.1f,%.1f,%.1f,%.1f;c=%d", pip_.x0, pip_.y0, pip_.x1, pip_.y1, collapsed_ ? 1 : 0);
	return buf;
}

bool PanelModel::restore(std::string_view text) {
	if (text.size() > 200) return false;
	const std::string s(text);
	double a = 0, b = 0, c = 0, d = 0;
	int coll = 0;
	char tail = 0;
	// the whole text must match: a stray character after the last field makes it unusable
	const int n = std::sscanf(s.c_str(), "pip=%lf,%lf,%lf,%lf;c=%d%c", &a, &b, &c, &d, &coll, &tail);
	if (n != 5) return false;
	if (!finiteAll(a, b, c, d) || coll < 0 || coll > 1) return false;
	if ((std::max)({std::fabs(a), std::fabs(b), std::fabs(c), std::fabs(d)}) > 100000.0) return false;
	if (!(c > a) || !(d > b)) return false;
	collapsed_ = coll == 1;
	setPipRect({a, b, c, d});
	return true;
}

} // namespace ltl::ui
