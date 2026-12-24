#include "core/view/quads.hpp"

#include <algorithm>
#include <cmath>

namespace ltl::view {

namespace {

constexpr float kDegrees = 3.14159265358979323846f / 180.0f;

std::uint8_t scale255(std::uint8_t a, std::uint8_t b) { return static_cast<std::uint8_t>((a * b + 127) / 255); }

QuadVertex vertex(float x, float y, Rgb c, std::uint8_t a, bool premultiplied, Point2 uv) {
	QuadVertex v;
	v.x = x;
	v.y = y;
	v.r = premultiplied ? scale255(c.r, a) : c.r;
	v.g = premultiplied ? scale255(c.g, a) : c.g;
	v.b = premultiplied ? scale255(c.b, a) : c.b;
	v.a = a;
	v.u = uv.x;
	v.v = uv.y;
	return v;
}

} // namespace

std::uint32_t QuadStore::bump(std::uint32_t node) {
	if (node >= gens_.size()) gens_.resize(static_cast<std::size_t>(node) + 1, 0);
	dirty_ = true;
	return ++gens_[node];
}

void QuadStore::set(std::uint32_t node, const ObjectVisual& v, const ObjectProto& proto) {
	const std::uint32_t gen = bump(node);
	const Look& look = v.look;
	// the node transform of the engine: scale, then rotation (which may differ per axis for a warped object)
	const float rx = -look.rotationX * kDegrees, ry = -look.rotationY * kDegrees;
	const float sx = v.scaleX * (v.flipX ? -1.0f : 1.0f), sy = v.scaleY * (v.flipY ? -1.0f : 1.0f);
	const float a = std::cos(ry) * sx, b = std::sin(ry) * sx, c = -std::sin(rx) * sy, d = std::cos(rx) * sy;

	std::uint32_t index = 0;
	for (const ProtoPart& part : proto.parts) {
		++index;
		Rgb color = part.own;
		std::uint8_t alpha = part.ownAlpha;
		bool additive = false;
		const Paint* paint = part.role == Role::Detail ? &look.detail : (part.role == Role::Glow ? &look.glow : &look.base);
		if (part.role != Role::Fixed && paint->tint) color = paint->color;
		alpha = scale255(alpha, paint->alpha);
		// a fixed part follows no channel, so it takes no blending from one (black blended additively is invisible)
		additive = part.role == Role::Glow || (part.role != Role::Fixed && paint->blend);
		if (alpha == 0) continue;

		Entry e;
		e.key = DrawKey{look.zLayer, static_cast<std::uint8_t>(part.role == Role::Glow ? 0 : (additive ? 1 : 2)), part.sheet, look.zOrder, v.rid, index};
		e.node = node;
		e.gen = gen;
		e.texture = part.texture;
		e.additive = additive;
		e.premultiplied = part.premultiplied;
		QuadVertex* corner[4] = {&e.quad.tl, &e.quad.bl, &e.quad.tr, &e.quad.br};
		for (int i = 0; i < 4; ++i) {
			const Point2 p = part.pos[static_cast<std::size_t>(i)];
			*corner[i] = vertex(a * p.x + c * p.y + v.x, b * p.x + d * p.y + v.y, color, alpha, part.premultiplied, part.uv[static_cast<std::size_t>(i)]);
		}
		pending_.push_back(e);
	}
}

void QuadStore::erase(std::uint32_t node) { bump(node); }

void QuadStore::clear() {
	sorted_.clear();
	pending_.clear();
	out_.clear();
	runs_.clear();
	dirty_ = true;
}

bool QuadStore::rebuild() {
	if (!dirty_) return false;
	dirty_ = false;
	const auto stale = [this](const Entry& e) { return !alive(e); };
	const auto less = [](const Entry& x, const Entry& y) { return x.key < y.key; };
	std::erase_if(sorted_, stale);
	std::erase_if(pending_, stale);
	if (!pending_.empty()) {
		std::sort(pending_.begin(), pending_.end(), less);
		scratch_.clear();
		scratch_.reserve(sorted_.size() + pending_.size());
		std::merge(sorted_.begin(), sorted_.end(), pending_.begin(), pending_.end(), std::back_inserter(scratch_), less);
		sorted_.swap(scratch_);
		pending_.clear();
	}
	out_.clear();
	runs_.clear();
	out_.reserve(sorted_.size());
	for (const Entry& e : sorted_) {
		if (runs_.empty() || runs_.back().texture != e.texture || runs_.back().additive != e.additive || runs_.back().premultiplied != e.premultiplied)
			runs_.push_back(DrawRun{e.texture, e.additive, e.premultiplied, out_.size(), 0});
		++runs_.back().count;
		out_.push_back(e.quad);
	}
	return true;
}

RenderQuad solidQuad(float x, float y, float w, float h, float rotation, Rgb color, float alpha, bool premultiplied) {
	const float r = -rotation * kDegrees, cs = std::cos(r), sn = std::sin(r);
	const std::uint8_t a = static_cast<std::uint8_t>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
	const auto at = [&](float px, float py, float u, float v) { return vertex(x + cs * px - sn * py, y + sn * px + cs * py, color, a, premultiplied, {u, v}); };
	const float hw = w * 0.5f, hh = h * 0.5f;
	return {at(-hw, hh, 0, 0), at(-hw, -hh, 0, 1), at(hw, hh, 1, 0), at(hw, -hh, 1, 1)};
}

void appendGrid(const Rect& visible, double zoom, std::vector<RenderQuad>& out) {
	if (!(zoom > 0.0) || visible.isEmpty()) return;
	const double step = 30.0 * std::max(1.0, std::ceil(8.0 / (30.0 * zoom)));
	const float width = static_cast<float>(1.0 / zoom);
	if ((visible.width() + visible.height()) / step > 2000.0) return;
	const Rgb black{0, 0, 0};
	for (double x = std::floor(visible.x0 / step) * step; x <= visible.x1; x += step)
		out.push_back(solidQuad(static_cast<float>(x), static_cast<float>(visible.center().y), width, static_cast<float>(visible.height()), 0, black, 0.35f));
	for (double y = std::floor(visible.y0 / step) * step; y <= visible.y1; y += step)
		out.push_back(solidQuad(static_cast<float>(visible.center().x), static_cast<float>(y), static_cast<float>(visible.width()), width, 0, black, 0.35f));
}

void appendGround(const Rect& visible, double floorY, float tileW, float tileH, Rgb color, std::vector<RenderQuad>& out) {
	if (!(tileW > 1.0f) || !(tileH > 1.0f) || visible.isEmpty() || visible.y0 >= floorY) return;
	if (visible.width() / tileW > 500.0) tileW = static_cast<float>(visible.width() / 500.0);  // zoomed far out: fewer, wider tiles
	const float top = static_cast<float>(floorY);
	// one row: the top edge of every tile is the floor line, whatever the zoom and however far down the view reaches
	for (double x = std::floor(visible.x0 / tileW) * tileW; x < visible.x1; x += tileW)
		out.push_back(solidQuad(static_cast<float>(x) + tileW * 0.5f, top - tileH * 0.5f, tileW, tileH, 0, color, 1.0f));
}

RenderQuad bandQuad(float x0, float x1, float y, float height, Rgb color, float alpha, bool premultiplied, const std::array<Point2, 4>& uv) {
	const std::uint8_t a = static_cast<std::uint8_t>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
	const float hh = height * 0.5f;
	return {vertex(x0, y + hh, color, a, premultiplied, uv[0]), vertex(x0, y - hh, color, a, premultiplied, uv[1]),
	        vertex(x1, y + hh, color, a, premultiplied, uv[2]), vertex(x1, y - hh, color, a, premultiplied, uv[3])};
}

} // namespace ltl::view
