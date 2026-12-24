// Pure logic: points, rectangles and the camera of the replay view. No GD headers.
//
// Level coordinates are GD's own (one block = 30 units, y points up). A Camera says where the viewport looks:
// `center` is the level point in the middle of the viewport, `zoom` is viewport points per level unit (the editor's
// "100 %" is 1.0, so a 30-unit block is 30 points wide). The visible part of the level is therefore
// viewport / zoom units wide.
#pragma once
#include <algorithm>
#include <cmath>
#include <limits>

namespace ltl::view {

// Two height systems meet in this mod. A recording keeps the heights the game writes into level data (GameObject::getSaveString),
// where the floor line is 0 and a block standing on it has y = 15. The open editor's object layer puts the same floor at 90
// (that block sits at y = 105 there). Anything read from the editor's nodes must be brought into level data heights before it
// is compared with a recording.
inline constexpr double kEditorFloorOffset = 90.0;
inline constexpr double levelYFromEditorY(double editorY) { return editorY - kEditorFloorOffset; }

struct Vec2 {
	double x = 0.0, y = 0.0;
	bool operator==(const Vec2&) const = default;
};

struct Size {
	double w = 0.0, h = 0.0;
	bool operator==(const Size&) const = default;
};

struct Rect {
	double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;  // x0 <= x1 and y0 <= y1, unless the rectangle is empty

	static Rect nothing() {
		const double inf = std::numeric_limits<double>::infinity();
		return {inf, inf, -inf, -inf};
	}
	static Rect around(Vec2 c, double halfW, double halfH) { return {c.x - halfW, c.y - halfH, c.x + halfW, c.y + halfH}; }

	bool operator==(const Rect&) const = default;
	bool isEmpty() const { return !(x0 <= x1 && y0 <= y1); }
	double width() const { return x1 - x0; }
	double height() const { return y1 - y0; }
	Vec2 center() const { return {(x0 + x1) * 0.5, (y0 + y1) * 0.5}; }
	// Rectangles that merely touch intersect. A NaN anywhere makes every answer "no".
	bool intersects(const Rect& o) const { return x0 <= o.x1 && o.x0 <= x1 && y0 <= o.y1 && o.y0 <= y1; }
	bool contains(Vec2 p) const { return p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1; }
	Rect grown(double mx, double my) const { return {x0 - mx, y0 - my, x1 + mx, y1 + my}; }
	void include(const Rect& o) {
		x0 = (std::min)(x0, o.x0);
		y0 = (std::min)(y0, o.y0);
		x1 = (std::max)(x1, o.x1);
		y1 = (std::max)(y1, o.y1);
	}
};

struct Camera {
	Vec2 center;
	double zoom = 1.0;  // viewport points per level unit
};

inline Rect visibleRect(const Camera& c, Size viewport) {
	const double z = c.zoom > 0.0 ? c.zoom : 1.0;
	return Rect::around(c.center, viewport.w / (2.0 * z), viewport.h / (2.0 * z));
}

// NaN and non-positive values give `lo`.
inline double clampZoom(double z, double lo, double hi) {
	if (!(z > 0.0)) return lo;
	return (std::min)((std::max)(z, lo), hi);
}

// The camera that shows `box` (plus `margin`, a fraction of the box added on every side) in the viewport. A box thinner than
// `minExtent` units is treated as that wide, so a single object does not zoom in without limit.
inline Camera fitCamera(const Rect& box, Size viewport, double margin, double minZoom, double maxZoom, double minExtent = 30.0) {
	Camera cam;
	cam.center = box.center();
	const double w = (std::max)(box.width(), minExtent) * (1.0 + 2.0 * margin);
	const double h = (std::max)(box.height(), minExtent) * (1.0 + 2.0 * margin);
	const double z = (std::min)(viewport.w / w, viewport.h / h);
	cam.zoom = clampZoom(z, minZoom, maxZoom);
	return cam;
}

} // namespace ltl::view
