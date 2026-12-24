// Where the open editor draws its ground (src/gd/ground_probe.cpp)
#pragma once

namespace ltl::gd {

// How big the open editor draws one tile of its ground, in the level's units (plain numbers: no game type leaves this file). The floor
// line's HEIGHT is not measured: it is level height 0 (ltl::view::kGroundY) in the heights a recording keeps.
struct EditorGround {
	bool valid = false;  // false: the editor has no ground on screen (yet): use the defaults
	float scaleX = 1.f;  // how much wider than its picture a tile of the ground is drawn
	float scaleY = 1.f;  // how much taller
};

// Reads the ground of the editor that is open, as it is drawn right now (it changes nothing), so that the viewer's tiles are as big as
// the real editor's.
EditorGround measureEditorGround() noexcept;

} // namespace ltl::gd
