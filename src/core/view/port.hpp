// Pure logic: what the replay view asks of whatever draws it. No GD headers.
//
// The view decides WHAT is on screen (which objects get a sprite, at which level of detail, which cells are drawn as one
// tinted square, what is highlighted, where the camera is); an IScenePort does the drawing. The game's implementation is
// src/gd/replay_layer.cpp; the tests use a fake that simply records what it was told, and compare that with the replay state.
// Everything is in level coordinates; the port turns the camera into a transform (setView).
#pragma once
#include <cstddef>
#include <cstdint>
#include "core/gdtl/model.hpp"
#include "core/view/colors.hpp"
#include "core/view/geometry.hpp"
#include "core/view/look.hpp"

namespace ltl::view {

// Level of detail of one object on screen.
//   Full: its real sprite.   Box: a tinted square of its size (cheap).   Cell: no sprite of its own; part of a cell quad.
enum class Lod : std::uint8_t { Cell = 0, Box = 1, Full = 2 };

using NodeId = std::uint32_t;  // a handle the port hands out for one drawn object; 0 = none
inline constexpr NodeId kNoNode = 0;

struct ObjectVisual {
	gdtl::ObjectId rid = 0;
	std::uint32_t key = 0;            // GD object type id: which sprite
	float x = 0, y = 0;               // centre, level units
	float rotation = 0;               // degrees, clockwise (GD's convention)
	float scaleX = 1, scaleY = 1;
	bool flipX = false, flipY = false;
	std::int32_t zLayer = 0, zOrder = 0;
	Rgb color;                        // tint; white = untinted
	float width = 30, height = 30;    // natural size in level units (a Box is drawn with it)
	Lod lod = Lod::Full;              // Full or Box
	Look look;                        // colours, opacity, blending, layer and warp of its parts
};

// A square of the aggregate layer: many small objects drawn as one tinted square.
struct CellQuad {
	float x = 0, y = 0;   // centre, level units
	float size = 0;       // side length
	Rgb color;
	float alpha = 1;      // 0..1
};

struct HighlightQuad {
	float x = 0, y = 0;       // centre, level units
	float w = 0, h = 0;
	float rotation = 0;
	Rgb color;
	float alpha = 1;
};

// What the level says about its surroundings: the colours of the background, the ground and the ground line, and which art they use.
struct LevelStyle {
	Rgb background, ground, line;
	bool lineBlend = false;  // the line's colour channel blends (the game draws the line additively then)
	LevelArt art;
	bool operator==(const LevelStyle&) const = default;
};

class IScenePort {
public:
	virtual ~IScenePort() = default;

	virtual NodeId createObject(const ObjectVisual& v) = 0;
	virtual void updateObject(NodeId id, const ObjectVisual& v) = 0;
	virtual void destroyObject(NodeId id) = 0;

	// The aggregate layer, as a whole: replaces the previous one.
	virtual void setCells(const CellQuad* quads, std::size_t count) = 0;
	// The change highlights of this frame, as a whole.
	virtual void setHighlights(const HighlightQuad* quads, std::size_t count) = 0;
	// Where the viewport looks. Called when the camera, the viewport or the zoom changed.
	virtual void setView(const Camera& camera, Size viewport) = 0;
	// The level's background colour.
	virtual void setBackground(Rgb color) = 0;
	// The level's ground, line and art: sent when they change (and once at the start). A port without a backdrop ignores it.
	virtual void setLevelStyle(const LevelStyle&) {}
};

} // namespace ltl::view
