// Pure logic: what changed in the replay state since the consumer last looked. The renderer (Phase 5) does not re-read
// the whole level every frame: it applies a ChangeSet to its scene. A ChangeSet is the NET effect of everything the
// engine did since it was last cleared (an object created and deleted in the same frame never shows up).
//
// Applying a ChangeSet to a mirror of the state: erase every record of `removed`, then store state.objects[rid] for every
// entry of `changed`. If `rebuild` is set the consumer should rebuild from the state instead (the change is too big
// for a delta to be worth it, or the position jumped across a session). The tests do exactly that with a mirror after
// every step and every seek and demand that it equals the state. No GD headers.
#pragma once
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "core/gdtl/state.hpp"

namespace ltl::replay {

namespace change {
inline constexpr std::uint8_t Created = 1;       // the object is new (it did not exist at the last look)
inline constexpr std::uint8_t Pasted = 2;        // ... and it came from a paste        (with Created)
inline constexpr std::uint8_t Duplicated = 4;    // ... or from a duplicate             (with Created)
inline constexpr std::uint8_t Transformed = 8;   // position, rotation, scale or flip changed
inline constexpr std::uint8_t PropsChanged = 16; // type, layer, order, colours or properties changed
} // namespace change

struct ObjectChange {
	gdtl::ObjectId rid = 0;
	std::uint8_t flags = 0;  // change::*, accumulated over everything since the last look
};

class ChangeSet {
public:
	bool rebuild = false;
	bool settingsChanged = false;
	bool cameraChanged = false;
	bool selectionChanged = false;
	std::uint64_t eventsApplied = 0;
	std::vector<ObjectChange> changed;           // objects that exist now and are new or different (their records are in the state)
	std::vector<gdtl::ObjectRecord> removed;     // objects that existed at the last look and are gone (their last known records)

	bool empty() const { return !rebuild && !settingsChanged && !cameraChanged && !selectionChanged && changed.empty() && removed.empty(); }
	void clear();

	// The engine calls this with the state BEFORE the event is applied to it.
	void noteEvent(const gdtl::State& before, const gdtl::Event& e);

	// Folds a LATER change (for example the difference a seek made) into this one, keeping the net effect.
	void merge(const ChangeSet& later);

private:
	void markCreated(gdtl::ObjectId rid, std::uint8_t flags);
	void markModified(gdtl::ObjectId rid, std::uint8_t flags);
	void markDeleted(const gdtl::ObjectRecord& rec);
	void dropChanged(std::size_t index);

	std::unordered_map<gdtl::ObjectId, std::size_t> changedIndex_;
	std::unordered_set<gdtl::ObjectId> removedIds_;
};

// The difference between two whole states (a seek). `rebuild` is set when the difference is large.
void diffStates(const gdtl::State& from, const gdtl::State& to, ChangeSet& out);

} // namespace ltl::replay
