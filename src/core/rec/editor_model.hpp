// Pure logic: what the recorder needs to know about the editor, as an interface. The GD glue implements
// it on top of LevelEditorLayer / EditorUI / GameObject (src/gd/gd_model.*); the tests implement it on
// a fake editor that mimics the game's habits (including reusing the addresses of freed objects).
// No GD headers.
//
// SAFETY CONTRACT: a Handle is only ever passed to identityOf()/readObject() while the object is live.
// "Live" means: it came out of forEachObject()/forEachSelected() during the call being served, or it is
// an argument or result of a game function that is still running (a hook scope). The recorder never
// keeps a handle across the end of the outermost hook scope except as a bare number (the registry), and
// a bare number is never turned back into a pointer.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "core/level_info.hpp"
#include "core/rec/function_ref.hpp"
#include "core/rec/messages.hpp"

namespace ltl::rec {

class IEditorModel {
public:
	virtual ~IEditorModel() = default;

	// Every object the editor holds right now. `identity` is a stamp that differs between two objects that
	// were alive at the same address at different times (GameObject::m_uniqueID).
	virtual void forEachObject(FunctionRef<void(Handle, std::uint64_t identity)> f) = 0;
	// How many objects forEachObject() would visit. O(1): the recorder compares it with the number of objects
	// it knows to decide whether the O(level) membership scan has anything to find.
	virtual std::size_t objectCount() = 0;
	// The selected objects (usually a handful; can be every object in the level).
	virtual void forEachSelected(FunctionRef<void(Handle, std::uint64_t identity)> f) = 0;
	virtual std::size_t selectedCount() = 0;

	// Live handles only (see the contract above).
	virtual std::uint64_t identityOf(Handle h) = 0;
	// The object's save string (what GD writes into the level data for it). false = could not be read.
	virtual bool readObject(Handle h, std::string& saveString) = 0;
	// The level header (GD's "k1,v1,k2,v2,..." settings string). false = could not be read.
	virtual bool readSettings(std::string& settingsString) = 0;

	// The level being edited, as the game describes it (name, per-level id, creation stamp). Cheap: a few strings.
	virtual LevelInfo levelInfo() = 0;
	// The other levels that exist right now (the level list), without the one being edited. Read once per session,
	// to tell a renamed level from a copy of one that still exists. May be empty if the list cannot be read.
	virtual std::vector<LevelInfo> otherLevels() = 0;
};

} // namespace ltl::rec
