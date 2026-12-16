// Pure logic: what the game says about a level, as plain strings. No GD headers.
// The platform glue fills it from GJGameLevel; the storage layer (src/core/store) only ever sees this struct.
#pragma once
#include <string>
#include <vector>

namespace ltl {

struct LevelInfo {
	std::string name;     // the level's name as the player sees it
	std::string localId;  // the game's own per-level id when it has one (empty = none known); never the online level id
	std::string created;  // an opaque creation stamp when the game has one (empty = none known)
	bool operator==(const LevelInfo&) const = default;
};

// A per-level id only tells levels apart if no two levels of the level list carry the same one. The game's own
// "duplicate level" may well copy every field of the level, id included; then the id would claim that a copy IS its
// original. So an id that appears on more than one level (counting the open level and every other level) is not
// used for ANY of them: the matching falls back to the name and the objects. Returns how many levels lost their id.
// (The same applies to the creation stamp.)
std::size_t clearSharedIds(LevelInfo& open, std::vector<LevelInfo>& others);

} // namespace ltl
