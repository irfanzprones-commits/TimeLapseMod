#include "core/store/matching.hpp"

#include <algorithm>

namespace ltl::store {

const char* toString(Relation r) {
	switch (r) {
		case Relation::Unrelated: return "unrelated";
		case Relation::CopyOf: return "copy of";
		case Relation::LikelyRenamed: return "renamed";
		case Relation::LikelySame: return "same name and objects";
		case Relation::SameCreated: return "same creation stamp";
		case Relation::SameLocalId: return "same level id";
	}
	return "?";
}

namespace {

enum class Tri : std::uint8_t { Unknown, Equal, Different };

Tri compare(const std::string& a, const std::string& b) {
	if (a.empty() || b.empty()) return Tri::Unknown;
	return a == b ? Tri::Equal : Tri::Different;
}

struct Scored {
	std::size_t index = 0;
	Relation relation = Relation::Unrelated;
	std::optional<double> similarity;
};

// Does a level other than the one being opened still carry the recording's identity? A level with the recording's
// name counts, unless the game's own ids say it is a different level that merely reuses the name.
bool oldLevelStillExists(const CatalogEntry& e, std::span<const LevelInfo> others) {
	for (const LevelInfo& o : others) {
		if (o.name != e.identity.level.name) continue;
		if (compare(o.localId, e.identity.level.localId) == Tri::Different) continue;
		if (compare(o.created, e.identity.level.created) == Tri::Different) continue;
		return true;
	}
	return false;
}

Scored score(const CatalogEntry& e, std::size_t index, const LevelInfo& level, const Sketch& sketch,
	std::span<const LevelInfo> others, const MatchConfig& cfg) {
	Scored s;
	s.index = index;
	s.similarity = similarity(e.identity.sketch, sketch);
	const bool alike = s.similarity && *s.similarity >= cfg.alikeThreshold;

	const Tri id = compare(e.identity.level.localId, level.localId);
	if (id == Tri::Equal) { s.relation = Relation::SameLocalId; return s; }
	if (id == Tri::Different) { s.relation = alike ? Relation::CopyOf : Relation::Unrelated; return s; }

	const Tri created = compare(e.identity.level.created, level.created);
	if (created == Tri::Equal) { s.relation = Relation::SameCreated; return s; }
	if (created == Tri::Different) { s.relation = alike ? Relation::CopyOf : Relation::Unrelated; return s; }

	if (e.identity.level.name == level.name) {
		const bool sameNameCompatible = !s.similarity || *s.similarity >= cfg.sameNameThreshold;
		s.relation = sameNameCompatible ? Relation::LikelySame : Relation::Unrelated;
		return s;
	}
	if (alike) s.relation = oldLevelStillExists(e, others) ? Relation::CopyOf : Relation::LikelyRenamed;
	return s;
}

// Better candidate first: the stronger relation, then the larger similarity, then the more recent recording.
bool better(const Scored& a, const Scored& b, std::span<const CatalogEntry> entries) {
	if (a.relation != b.relation) return a.relation > b.relation;
	const double sa = a.similarity.value_or(0.0), sb = b.similarity.value_or(0.0);
	if (sa != sb) return sa > sb;
	const CatalogEntry& ea = entries[a.index];
	const CatalogEntry& eb = entries[b.index];
	if (ea.lastActivityUnixMs != eb.lastActivityUnixMs) return ea.lastActivityUnixMs > eb.lastActivityUnixMs;
	return ea.file < eb.file;
}

std::string quote(const std::string& s) { return "\"" + s + "\""; }

} // namespace

Decision decide(const LevelInfo& level, const Sketch& sketch, std::span<const CatalogEntry> entries,
	std::span<const LevelInfo> others, const MatchConfig& cfg) {
	std::optional<Scored> best;
	for (std::size_t i = 0; i < entries.size(); ++i) {
		if (entries[i].duplicateId) continue;
		const Scored s = score(entries[i], i, level, sketch, others, cfg);
		if (s.relation == Relation::Unrelated) continue;
		if (!best || better(s, *best, entries)) best = s;
	}

	Decision d;
	if (!best) {
		d.reason = "no recording looks like " + quote(level.name) + ": starting a new one";
		return d;
	}
	const CatalogEntry& e = entries[best->index];
	d.entry = best->index;
	d.relation = best->relation;
	d.similarity = best->similarity;
	if (best->relation == Relation::CopyOf) {
		d.kind = Decision::Kind::NewRecording;
		d.reason = quote(level.name) + " looks like a copy of " + quote(e.identity.level.name) + " (" + e.file + "): new recording, parent " + e.file;
		return d;
	}
	d.kind = Decision::Kind::Continue;
	d.renamed = e.identity.level.name != level.name;
	d.reason = quote(level.name) + " continues " + e.file + " (" + toString(best->relation) + (d.renamed ? ", was " + quote(e.identity.level.name) : std::string()) + ")";
	return d;
}

} // namespace ltl::store
