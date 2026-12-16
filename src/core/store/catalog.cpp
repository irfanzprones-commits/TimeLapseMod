#include "core/store/catalog.hpp"

#include <algorithm>
#include <set>
#include "core/gdtl/reader.hpp"

namespace ltl::store {

Result<CatalogEntry> readCatalogEntry(IDirectory& dir, const std::string& name, const FileStat& st) {
	LTL_ASSIGN(auto file, dir.open(name, OpenMode::ReadOnly));
	LTL_ASSIGN(gdtl::Reader reader, gdtl::Reader::open(std::move(file)));
	CatalogEntry e;
	e.file = name;
	e.id = reader.header().id;
	e.parent = reader.header().parent;
	e.createdUnixMs = reader.header().createdUnixMs;
	e.tags = reader.header().tags;
	e.tags.merge(reader.tags());  // reader.tags() is already the header overlaid with the Meta chunks; merging again is harmless
	e.identity = readIdentity(e.tags);
	if (!e.identity.fingerprint) e.identity.fingerprint = reader.fingerprint();
	const gdtl::Index& idx = reader.index();
	e.sessions = static_cast<std::uint32_t>(idx.sessions.size());
	e.events = idx.eventCount();
	e.recordedMs = idx.recordedMs();
	e.recovered = reader.report().recovered;
	e.fileBytes = st.size;
	e.mtimeUnixMs = st.mtimeUnixMs;
	e.lastActivityUnixMs = static_cast<std::int64_t>(e.createdUnixMs);
	if (!idx.sessions.empty()) {
		const gdtl::SessionInfo& last = idx.sessions.back();
		e.lastSessionOpen = !last.hasEnd;
		if (last.hasEnd && last.wallEndUnixMs != 0) e.lastActivityUnixMs = last.wallEndUnixMs;
		else if (last.hasStart) e.lastActivityUnixMs = last.wallStartUnixMs + static_cast<std::int64_t>(last.durationMs);
	}
	if (e.lastActivityUnixMs <= 0) e.lastActivityUnixMs = st.mtimeUnixMs;
	return e;
}

Result<ScanResult> Catalog::scan() {
	LTL_ASSIGN(const std::vector<std::string> names, dir_.list(".gdtl"));
	ScanResult out;
	const std::set<std::string> present(names.begin(), names.end());
	for (auto it = cache_.begin(); it != cache_.end();) it = present.count(it->first) ? std::next(it) : cache_.erase(it);

	for (const std::string& name : names) {
		const auto st = dir_.stat(name);
		if (!st) {
			out.unreadable.push_back(name);
			continue;
		}
		auto cached = cache_.find(name);
		if (cached == cache_.end() || cached->second.stat.size != st->size || cached->second.stat.mtimeUnixMs != st->mtimeUnixMs) {
			Cached c;
			c.stat = *st;
			auto entry = readCatalogEntry(dir_, name, *st);
			c.readable = static_cast<bool>(entry);
			if (entry) c.entry = std::move(*entry);
			else if (log_) log_(rec::LogLevel::Warn, "recording " + name + " cannot be read and is left alone: " + describe(entry.error()));
			cached = cache_.insert_or_assign(name, std::move(c)).first;
		}
		if (cached->second.readable) out.entries.push_back(cached->second.entry);
		else out.unreadable.push_back(name);
	}

	// Two files with the same id (a file copied by hand): the newest keeps the id's role, the others are left alone.
	std::map<gdtl::Uuid, std::vector<std::size_t>> byId;
	for (std::size_t i = 0; i < out.entries.size(); ++i) byId[out.entries[i].id].push_back(i);
	for (auto& [id, group] : byId) {
		if (group.size() < 2) continue;
		std::size_t newest = group.front();
		for (std::size_t i : group) {
			const CatalogEntry& a = out.entries[i];
			const CatalogEntry& b = out.entries[newest];
			if (a.mtimeUnixMs > b.mtimeUnixMs || (a.mtimeUnixMs == b.mtimeUnixMs && a.file > b.file)) newest = i;
		}
		for (std::size_t i : group)
			if (i != newest) out.entries[i].duplicateId = true;
	}
	return out;
}

} // namespace ltl::store
