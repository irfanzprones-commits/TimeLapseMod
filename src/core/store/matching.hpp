// Pure logic: which recording belongs to the level that was just opened? (design sec. 5: rename / copy / import)
//
// The mod may not write anything into a level, so it recognises a level by what the level says about itself:
//   1. the game's own per-level id, when it has one            (a different id = a different level)
//   2. the game's creation stamp, when it has one              (a different stamp = a different level)
//   3. the name and a sample of the objects (identity.hpp)
// and by what else exists: a level that looks like an existing recording under a NEW name is a rename only if the
// recording's old name is gone from the level list; if the old name still exists, the new level is a copy (or an
// import) of it and gets a recording of its own, with the old one as its parent.
//
// When the evidence is weak the rules prefer a new recording over mixing two levels into one file: a recording
// that is split can be merged later, one that is mixed cannot be pulled apart.
#pragma once
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include "core/store/catalog.hpp"

namespace ltl::store {

// How a recording relates to the level being opened, strongest first.
enum class Relation : std::uint8_t {
	Unrelated = 0,
	CopyOf,         // the level looks like this recording, but it is a different level (copy, import, template)
	LikelyRenamed,  // same objects under another name, and the recording's name is no longer in the level list
	LikelySame,     // same name, compatible objects, nothing says otherwise
	SameCreated,    // the game's creation stamp matches
	SameLocalId,    // the game's per-level id matches
};
const char* toString(Relation r);

struct MatchConfig {
	// Estimated share of common objects (identity.hpp similarity) from which two levels "look alike". This is what a
	// rename or a copy is recognised by, when the name says nothing.
	double alikeThreshold = 0.5;
	// With the SAME name a much smaller share is enough: the name already says "the same level", the objects only
	// have to rule out a different level that reuses the name (a rolled-back backup or a rebuilt level still counts).
	double sameNameThreshold = 0.2;
};

struct Decision {
	enum class Kind : std::uint8_t { Continue, NewRecording };
	static constexpr std::size_t kNone = static_cast<std::size_t>(-1);

	Kind kind = Kind::NewRecording;
	std::size_t entry = kNone;      // Continue: the recording to append to. NewRecording: its parent when relation == CopyOf.
	Relation relation = Relation::Unrelated;
	bool renamed = false;           // Continue: the level's name differs from the one recorded
	std::optional<double> similarity;
	std::string reason;             // one line for the log
};

// `sketch` is the sample of the objects the level has right now; `others` are the other levels that exist.
Decision decide(const LevelInfo& level, const Sketch& sketch, std::span<const CatalogEntry> entries,
	std::span<const LevelInfo> others, const MatchConfig& cfg = {});

} // namespace ltl::store
