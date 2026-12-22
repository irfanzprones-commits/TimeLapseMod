// Where the open editor draws its ground (src/gd/ground_probe.cpp)
#pragma once

namespace ltl::gd {

// What the editor that is open says about its own ground, in the level's units (plain numbers: no game type leaves this file).
struct EditorGround {
	bool valid = false;  // false: the editor has no ground on screen (yet): use the defaults
	float floorY = 90.f; // level height of the top edge of the ground: the floor line
	float scaleX = 1.f;  // how much wider than its picture a tile of the ground is drawn
	float scaleY = 1.f;  // how much taller
};

// Reads the ground of the editor that is open, as it is drawn right now (it changes nothing). The viewer uses it so its ground hangs from
// the same height, and has the same tile size, as the real editor's, whatever the game does to place it.
EditorGround measureEditorGround() noexcept;

} // namespace ltl::gd
