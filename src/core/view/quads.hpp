// Pure logic: the quads the replay draws, and the order it draws them in. No GD headers.
//
// An object type's PROTOTYPE is the list of textured rectangles the game itself builds for it (base sprite, detail sprite,
// glow, extra children), taken once per type by the glue. For every drawn object the store turns the prototype into
// coloured quads in level coordinates and keeps all of them sorted the way the game draws: Z layer, then glow below blending
// below normal, then sprite sheet, then Z order, then object. Runs of the same texture and blend mode become one draw call.
#pragma once
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "core/view/geometry.hpp"
#include "core/view/look.hpp"
#include "core/view/port.hpp"

namespace ltl::view {

struct QuadVertex {  // the engine's vertex layout: position, colour, texture coordinate
	float x = 0, y = 0, z = 0;
	std::uint8_t r = 255, g = 255, b = 255, a = 255;
	float u = 0, v = 0;
};
static_assert(sizeof(QuadVertex) == 24);
struct RenderQuad {
	QuadVertex tl, bl, tr, br;  // the order of the engine's own quads
};

enum class Role : std::uint8_t { Base, Detail, Glow, Fixed };

struct Point2 {
	float x = 0, y = 0;
};

struct ProtoPart {
	std::array<Point2, 4> pos;  // tl, bl, tr, br around the object's centre, before scale, flip and rotation
	std::array<Point2, 4> uv;
	std::uint16_t texture = 0;  // the glue's texture number
	std::uint8_t sheet = 0;     // where this sprite sheet draws among the sheets of one layer
	bool premultiplied = true;
	Role role = Role::Base;
	Rgb own;                    // the colour and opacity the game gave the part
	std::uint8_t ownAlpha = 255;
};

struct ObjectProto {
	std::vector<ProtoPart> parts;  // in draw order
	ObjectTraits traits;
	Size size{30.0, 30.0};
};

struct DrawKey {
	std::int32_t layer = 0;
	std::uint8_t pass = 2;  // 0 glow, 1 blending, 2 normal
	std::uint8_t sheet = 0;
	std::int32_t order = 0;
	std::uint64_t rid = 0;
	std::uint32_t part = 0;
	auto operator<=>(const DrawKey&) const = default;
};

struct DrawRun {
	std::uint16_t texture = 0;
	bool additive = false;
	bool premultiplied = true;
	std::size_t first = 0, count = 0;  // quads
};

class QuadStore {
public:
	// (Re)makes the quads of one drawn object. `node` is the caller's handle for it.
	void set(std::uint32_t node, const ObjectVisual& v, const ObjectProto& proto);
	void erase(std::uint32_t node);
	void clear();
	// Brings quads() and runs() up to date. False when nothing changed since the last call.
	bool rebuild();
	const std::vector<RenderQuad>& quads() const { return out_; }
	const std::vector<DrawRun>& runs() const { return runs_; }

private:
	struct Entry {
		DrawKey key;
		std::uint32_t node = 0, gen = 0;
		std::uint16_t texture = 0;
		bool additive = false, premultiplied = true;
		RenderQuad quad;
	};
	std::uint32_t bump(std::uint32_t node);
	bool alive(const Entry& e) const { return e.gen == gens_[e.node]; }

	std::vector<std::uint32_t> gens_;  // the current generation of each node; older entries are stale
	std::vector<Entry> sorted_, pending_, scratch_;
	std::vector<RenderQuad> out_;
	std::vector<DrawRun> runs_;
	bool dirty_ = false;
};

// A plain rectangle (the glue draws it with a white texture), rotated clockwise about its centre.
RenderQuad solidQuad(float x, float y, float w, float h, float rotation, Rgb color, float alpha, bool premultiplied = true);

// The editor's grid over the visible part of the level: one line per block (coarser when blocks get tiny), one point wide.
void appendGrid(const Rect& visible, double zoom, std::vector<RenderQuad>& out);

// Where the floor line is, in the heights a recording keeps (see geometry.hpp): a block saved at y = 15 stands on it.
inline constexpr double kGroundY = 0.0;

// The ground: ONE row of textured tiles hanging from the floor line (level height `floorY`, the viewer always passes kGroundY),
// each `tileW` wide and `tileH` tall, side by side. That is what the game's own ground is: a single row of its texture, not a pile of
// them - the picture of the texture already has the ground's gradient in it. Empty when the floor line is below the view.
void appendGround(const Rect& visible, double floorY, float tileW, float tileH, Rgb color, std::vector<RenderQuad>& out);

// A textured band `height` tall, centred on level height `y`, from x0 to x1 (the floor line): `uv` is the corners' texture coordinates in
// the order of the engine's quads (tl, bl, tr, br).
RenderQuad bandQuad(float x0, float x1, float y, float height, Rgb color, float alpha, bool premultiplied, const std::array<Point2, 4>& uv);

} // namespace ltl::view
