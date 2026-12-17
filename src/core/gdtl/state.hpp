// Pure logic: the replay state of a recording and the diff between two states of one object. No GD headers.
//
// State is what the format spec (section 7) says a consumer holds while it applies events:
//   { objects by rid, level settings by key, camera?, selection, nextRid }.
// The recorder's writer thread keeps one as its "shadow" of the editor: it turns observed editor
// states into events by diffing against it, and builds keyframes from it. The Phase 4 replay engine
// can reuse it unchanged. (tests/format/sim.hpp has an independent reference implementation that the
// tests use to check this one.)
#pragma once
#include <map>
#include <optional>
#include <string>
#include <vector>
#include "core/gdtl/model.hpp"

namespace ltl::gdtl {

// Canonical property form: sorted by key, unique keys (the last duplicate wins), no monostate values.
// Records produced by parseObjectString() already are; call it on records from anywhere else.
void normalizeProps(std::vector<Prop>& props);
bool propsAreNormalized(const std::vector<Prop>& props);

// What changed between two states of the same object. Floats are compared by bit pattern, so a change
// from -0.0 to +0.0 counts (the replay must reproduce the editor exactly).
struct ObjectDelta {
	std::uint32_t transformCols = 0;  // subset of col::kTransform
	std::uint32_t propertyCols = 0;   // subset of col::kKey | kZLayer | kZOrder | kColorBase | kColorDetail
	std::vector<Prop> props;          // changed properties: set (value) or removed (monostate), sorted by key
	bool any() const { return transformCols != 0 || propertyCols != 0 || !props.empty(); }
};
// Both records must have normalized props. The rid is not compared.
ObjectDelta diffObjects(const ObjectRecord& before, const ObjectRecord& after);

// Level header changes that turn `before` into `after` (`after` has unique keys, removed == false).
// Added or changed keys come with their new value, vanished keys as `removed`. Sorted by key.
std::vector<SettingEntry> diffSettings(const std::map<std::string, std::string>& before, const std::vector<SettingEntry>& after);

class State {
public:
	ObjectId nextRid = 1;
	std::map<std::string, std::string> settings;
	std::optional<CameraState> camera;
	std::vector<ObjectId> selection;
	std::map<ObjectId, ObjectRecord> objects;  // ordered by rid, so snapshots come out sorted

	static State fromSnapshot(const Snapshot& s);
	Snapshot toSnapshot() const;

	// Spec section 7. Cosmetic events other than CameraMoved / SelectionChanged and all markers
	// (session, pause, bookmark, undo/redo) carry no replay state.
	void apply(const Event& e);

	// Used by apply(): assigns the columns named in `columns` of `src` to `dst`. For col::kProps the
	// props of `src` are changes (set, or remove when the value is monostate).
	static void applyColumns(ObjectRecord& dst, const ObjectRecord& src, std::uint32_t columns);
	static void applyPropChanges(std::vector<Prop>& props, const std::vector<Prop>& changes);
};

} // namespace ltl::gdtl
