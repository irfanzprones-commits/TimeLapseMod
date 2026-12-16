// Pure logic: which recordings the retention limits remove. Only a plan: the caller (SessionStore) deletes the files,
// and only these files: never anything that is not a readable .gdtl recording. No GD headers.
//
// The rules (written out in docs/storage.md):
//   1. A recording is never deleted if it is the one being written, and at least `minKeep` recordings always stay.
//   2. maxAgeDays: recordings whose last session ended longer ago than that are deleted, oldest first.
//   3. maxTotalBytes: while the recordings together are over the limit, the least valuable one is deleted: first those
//      whose level no longer exists, oldest first, then the others, oldest first.
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <vector>
#include "core/store/policy.hpp"

namespace ltl::store {

struct RetentionItem {
	std::string file;
	std::uint64_t bytes = 0;
	std::int64_t lastActivityUnixMs = 0;
	bool orphan = false;     // no level in the level list looks like this recording any more
	bool protectedNow = false;  // never deleted (the recording being written)
};

struct RetentionAction {
	std::string file;
	std::uint64_t bytes = 0;
	std::string reason;
};

std::vector<RetentionAction> planRetention(std::span<const RetentionItem> items, const RetentionPolicy& policy, std::int64_t nowUnixMs);

} // namespace ltl::store
