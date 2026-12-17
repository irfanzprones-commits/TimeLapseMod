// Pure logic: the recorder's own object ids (design sec. 6.3). The game never gives objects an id that
// is stable for a recording, so the mod hands out its own: monotonically increasing, never reused,
// starting at `firstRid`.
//
// SAFETY RULE: the registry only ever COMPARES handle values; it never turns one back into a pointer.
// A handle of an object the game has freed may be recycled by the allocator for a new object, which is
// why every entry also stores an identity stamp (the game's per-instance unique id): a lookup with the
// wrong stamp is "a different object at an old address", not a hit. No GD headers.
#pragma once
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>
#include "core/gdtl/model.hpp"
#include "core/rec/messages.hpp"

namespace ltl::rec {

class IdRegistry {
public:
	struct Entry {
		gdtl::ObjectId rid = 0;
		std::uint64_t identity = 0;   // instance stamp at registration
		std::uint64_t sentHash = 0;   // hash of the save string last sent to the pipeline
		bool hashValid = false;
		std::uint64_t seenEpoch = 0;  // membership scans mark the entries they saw
		std::uint64_t readStamp = 0;  // serial of the read that last looked at this object (an object is read once per read)
	};

	void reset(gdtl::ObjectId firstRid, std::size_t reserve = 0) {
		map_.clear();
		if (reserve) map_.reserve(reserve);
		next_ = firstRid == 0 ? 1 : firstRid;
		epoch_ = 0;
	}

	gdtl::ObjectId nextRid() const { return next_; }
	std::size_t size() const { return map_.size(); }

	// The entry for `h`, or null. NOT identity-checked: callers compare entry->identity themselves
	// (so they can tell "unknown" from "stale").
	Entry* find(Handle h) {
		const auto it = map_.find(h);
		return it == map_.end() ? nullptr : &it->second;
	}

	// Registers a new object (replacing any entry at the same address) and returns its entry.
	Entry& assign(Handle h, std::uint64_t identity) {
		Entry e;
		e.rid = next_++;
		e.identity = identity;
		e.seenEpoch = epoch_;
		return map_[h] = e;
	}

	// Removes the entry for `h`; returns its rid, or 0 if there was none.
	gdtl::ObjectId erase(Handle h) {
		const auto it = map_.find(h);
		if (it == map_.end()) return 0;
		const gdtl::ObjectId rid = it->second.rid;
		map_.erase(it);
		return rid;
	}

	// Membership scans: beginScan(), mark every live handle with markSeen(), then takeUnseen() removes
	// and returns the rids of every entry that was not marked (objects the game no longer has).
	void beginScan() { ++epoch_; }
	void markSeen(Entry& e) { e.seenEpoch = epoch_; }
	bool isSeen(const Entry& e) const { return e.seenEpoch == epoch_; }  // marked by the scan that began last
	std::vector<gdtl::ObjectId> takeUnseen() {
		std::vector<gdtl::ObjectId> gone;
		for (auto it = map_.begin(); it != map_.end();) {
			if (it->second.seenEpoch != epoch_) {
				gone.push_back(it->second.rid);
				it = map_.erase(it);
			} else {
				++it;
			}
		}
		return gone;
	}

	template <class F>
	void forEach(F&& f) const {
		for (const auto& [h, e] : map_) f(h, e);
	}

	// Forget what was sent (after the recorder lost a message): the next read of every object is sent in full.
	void invalidateHashes() {
		for (auto& [h, e] : map_) e.hashValid = false;
	}

private:
	std::unordered_map<Handle, Entry> map_;
	gdtl::ObjectId next_ = 1;
	std::uint64_t epoch_ = 0;
};

} // namespace ltl::rec
