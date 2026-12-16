#include "core/store/retention.hpp"

#include <algorithm>

namespace ltl::store {

std::vector<RetentionAction> planRetention(std::span<const RetentionItem> items, const RetentionPolicy& policy, std::int64_t nowUnixMs) {
	std::vector<RetentionAction> actions;
	if (!policy.enabled) return actions;

	std::uint64_t total = 0;
	for (const RetentionItem& it : items) total += it.bytes;
	std::size_t count = items.size();

	std::vector<const RetentionItem*> deletable;
	for (const RetentionItem& it : items)
		if (!it.protectedNow) deletable.push_back(&it);
	std::vector<bool> gone(deletable.size(), false);

	const auto drop = [&](std::size_t i, std::string reason) {
		gone[i] = true;
		total -= deletable[i]->bytes;
		--count;
		actions.push_back(RetentionAction{deletable[i]->file, deletable[i]->bytes, std::move(reason)});
	};

	// 2. age: oldest first
	if (policy.maxAgeDays > 0) {
		const std::int64_t cutoff = nowUnixMs - static_cast<std::int64_t>(policy.maxAgeDays) * 86'400'000;
		std::vector<std::size_t> order(deletable.size());
		for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
		std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
			if (deletable[a]->lastActivityUnixMs != deletable[b]->lastActivityUnixMs) return deletable[a]->lastActivityUnixMs < deletable[b]->lastActivityUnixMs;
			return deletable[a]->file < deletable[b]->file;
		});
		for (std::size_t i : order) {
			if (count <= policy.minKeep) break;
			if (deletable[i]->lastActivityUnixMs < cutoff) drop(i, "its last session ended more than " + std::to_string(policy.maxAgeDays) + " days ago");
		}
	}

	// 3. size: recordings of vanished levels first, then the others, each group oldest first
	if (policy.maxTotalBytes > 0 && total > policy.maxTotalBytes) {
		std::vector<std::size_t> order;
		for (std::size_t i = 0; i < deletable.size(); ++i)
			if (!gone[i]) order.push_back(i);
		std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
			if (deletable[a]->orphan != deletable[b]->orphan) return deletable[a]->orphan;
			if (deletable[a]->lastActivityUnixMs != deletable[b]->lastActivityUnixMs) return deletable[a]->lastActivityUnixMs < deletable[b]->lastActivityUnixMs;
			return deletable[a]->file < deletable[b]->file;
		});
		for (std::size_t i : order) {
			if (total <= policy.maxTotalBytes || count <= policy.minKeep) break;
			drop(i, std::string("the recordings are over the size limit") + (deletable[i]->orphan ? " (its level no longer exists)" : ""));
		}
	}
	return actions;
}

} // namespace ltl::store
