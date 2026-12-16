// Pure logic: what makes a level recognisable again without writing anything into the level (design sec. 5).
//
//  * Sketch: a bottom-k sample of the level's objects. Every object is reduced to a 64-bit hash of its
//    geometry (type, position, rotation, scale, flips - never its recording id, never a property); the
//    sketch is the k smallest distinct hashes. It is a uniform random sample of the objects, it does not
//    depend on how many objects there are, and two levels' sketches estimate how many objects they share.
//  * Fingerprint: SHA-256 over the level name, the creation stamp and the sketch. NOT the object count.
//  * similarity(): the estimated share of objects two levels have in common (0 = nothing, 1 = the same).
//
// All of it is plain data and arithmetic. No GD headers.
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <vector>
#include "core/gdtl/format.hpp"
#include "core/gdtl/model.hpp"
#include "core/level_info.hpp"

namespace ltl::store {

inline constexpr std::size_t kSketchSize = 64;

struct Sketch {
	std::vector<std::uint64_t> hashes;  // ascending, distinct, at most kSketchSize
	bool empty() const { return hashes.empty(); }
	bool operator==(const Sketch&) const = default;
};

std::uint64_t objectSampleHash(const gdtl::ObjectRecord& o);

class SketchBuilder {
public:
	void add(std::uint64_t hash);
	void add(const gdtl::ObjectRecord& o) { add(objectSampleHash(o)); }
	Sketch build() const;
private:
	std::vector<std::uint64_t> keep_;  // sorted ascending, at most kSketchSize
};

Sketch sketchOf(std::span<const gdtl::ObjectRecord> objects);
Sketch sketchOf(const std::map<gdtl::ObjectId, gdtl::ObjectRecord>& objects);

// Share of objects the two levels have in common, estimated from the sketches. nullopt when either sketch is
// empty (an empty level says nothing about identity).
std::optional<double> similarity(const Sketch& a, const Sketch& b);

Bytes encodeSketch(const Sketch& s);
Sketch decodeSketch(ByteSpan raw);  // malformed input decodes to an empty sketch

gdtl::Fingerprint computeFingerprint(const LevelInfo& level, const Sketch& sketch);

// ---- the identity as stored in a recording's metadata tags -------------------------------------------
struct RecordedIdentity {
	LevelInfo level;
	Sketch sketch;                              // the level as of the last save the recorder saw (empty = unknown)
	std::optional<gdtl::Fingerprint> fingerprint;
};
RecordedIdentity readIdentity(const gdtl::MetaTags& tags);
// Sets the identity tags (an empty localId / created is simply not stored).
void writeIdentity(gdtl::MetaTags& tags, const LevelInfo& level, const Sketch& sketch, const gdtl::Fingerprint& fp);
// The tags of `wanted` whose value differs from `current` (what a Meta chunk would have to say).
gdtl::MetaTags changedTags(const gdtl::MetaTags& current, const gdtl::MetaTags& wanted);

} // namespace ltl::store
