#include "core/level_info.hpp"

#include <unordered_map>

namespace ltl {

namespace {

using Counts = std::unordered_map<std::string, std::size_t>;

std::size_t clearIn(LevelInfo& l, std::string LevelInfo::*field, const Counts& counts) {
	std::string& v = l.*field;
	if (v.empty()) return 0;
	const auto it = counts.find(v);
	if (it == counts.end() || it->second < 2) return 0;
	v.clear();
	return 1;
}

} // namespace

std::size_t clearSharedIds(LevelInfo& open, std::vector<LevelInfo>& others) {
	Counts ids, stamps;
	const auto count = [&](const LevelInfo& l) {
		if (!l.localId.empty()) ++ids[l.localId];
		if (!l.created.empty()) ++stamps[l.created];
	};
	count(open);
	for (const LevelInfo& o : others) count(o);

	std::size_t cleared = 0;
	cleared += clearIn(open, &LevelInfo::localId, ids);
	cleared += clearIn(open, &LevelInfo::created, stamps);
	for (LevelInfo& o : others) {
		cleared += clearIn(o, &LevelInfo::localId, ids);
		cleared += clearIn(o, &LevelInfo::created, stamps);
	}
	return cleared;
}

} // namespace ltl
