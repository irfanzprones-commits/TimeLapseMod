#include "core/store/identity.hpp"

#include <algorithm>
#include <bit>
#include "core/store/sha256.hpp"

namespace ltl::store {

namespace {

constexpr std::uint64_t mix64(std::uint64_t z) {  // splitmix64 finaliser
	z += 0x9E3779B97F4A7C15ull;
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	return z ^ (z >> 31);
}

constexpr std::uint64_t kSeed = 0x4C544C4F424A3031ull;  // "LTLOBJ01"

} // namespace

std::uint64_t objectSampleHash(const gdtl::ObjectRecord& o) {
	std::uint64_t h = kSeed;
	const auto feed = [&h](std::uint64_t v) { h = mix64(h ^ v); };
	feed(o.key);
	feed(std::bit_cast<std::uint32_t>(o.x));
	feed(std::bit_cast<std::uint32_t>(o.y));
	feed(std::bit_cast<std::uint32_t>(o.rotation));
	feed(std::bit_cast<std::uint32_t>(o.scaleX));
	feed(std::bit_cast<std::uint32_t>(o.scaleY));
	feed(o.flags);
	return h;
}

void SketchBuilder::add(std::uint64_t hash) {
	if (keep_.size() == kSketchSize && hash >= keep_.back()) return;  // the common case once the sample is full
	const auto it = std::lower_bound(keep_.begin(), keep_.end(), hash);
	if (it != keep_.end() && *it == hash) return;  // distinct hashes only
	keep_.insert(it, hash);
	if (keep_.size() > kSketchSize) keep_.pop_back();
}

Sketch SketchBuilder::build() const { return Sketch{keep_}; }

Sketch sketchOf(std::span<const gdtl::ObjectRecord> objects) {
	SketchBuilder b;
	for (const auto& o : objects) b.add(o);
	return b.build();
}

Sketch sketchOf(const std::map<gdtl::ObjectId, gdtl::ObjectRecord>& objects) {
	SketchBuilder b;
	for (const auto& [rid, o] : objects) b.add(o);
	return b.build();
}

std::optional<double> similarity(const Sketch& a, const Sketch& b) {
	if (a.empty() || b.empty()) return std::nullopt;
	std::size_t ia = 0, ib = 0, taken = 0, both = 0;
	// Walk the union in ascending order; its smallest kSketchSize members are a bottom-k sample of the union.
	while (taken < kSketchSize && (ia < a.hashes.size() || ib < b.hashes.size())) {
		if (ib == b.hashes.size() || (ia < a.hashes.size() && a.hashes[ia] < b.hashes[ib])) {
			++ia;
		} else if (ia == a.hashes.size() || b.hashes[ib] < a.hashes[ia]) {
			++ib;
		} else {
			++ia;
			++ib;
			++both;
		}
		++taken;
	}
	return static_cast<double>(both) / static_cast<double>(taken);
}

Bytes encodeSketch(const Sketch& s) {
	ByteWriter w(1 + s.hashes.size() * 8);
	w.varint(s.hashes.size());
	for (std::uint64_t h : s.hashes) w.u64(h);
	return w.take();
}

Sketch decodeSketch(ByteSpan raw) {
	ByteReader r(raw);
	const std::size_t n = r.count(8);
	Sketch s;
	if (!r.ok() || n > kSketchSize) return {};
	s.hashes.reserve(n);
	for (std::size_t i = 0; i < n; ++i) s.hashes.push_back(r.u64());
	if (!r.ok()) return {};
	for (std::size_t i = 1; i < s.hashes.size(); ++i)
		if (s.hashes[i - 1] >= s.hashes[i]) return {};  // must be ascending and distinct
	return s;
}

gdtl::Fingerprint computeFingerprint(const LevelInfo& level, const Sketch& sketch) {
	Sha256 sha;
	sha.update(std::string_view("LTL-FP1"));
	ByteWriter w;
	w.u32(static_cast<std::uint32_t>(level.name.size()));
	w.bytes(asBytes(level.name));
	w.u32(static_cast<std::uint32_t>(level.created.size()));
	w.bytes(asBytes(level.created));
	for (std::uint64_t h : sketch.hashes) w.u64(h);
	sha.update(w.view());
	return sha.finish();
}

RecordedIdentity readIdentity(const gdtl::MetaTags& tags) {
	RecordedIdentity id;
	id.level.name = tags.getString(gdtl::meta_tag::kLevelName).value_or("");
	id.level.created = tags.getString(gdtl::meta_tag::kLevelCreated).value_or("");
	id.level.localId = tags.getString(gdtl::meta_tag::kGdLocalId).value_or("");
	if (const Bytes* b = tags.getBytes(gdtl::meta_tag::kSketch)) id.sketch = decodeSketch(ByteSpan(*b));
	if (const Bytes* b = tags.getBytes(gdtl::meta_tag::kFingerprint)) {
		if (b->size() == 32) {
			gdtl::Fingerprint f{};
			std::copy(b->begin(), b->end(), f.begin());
			id.fingerprint = f;
		}
	}
	return id;
}

void writeIdentity(gdtl::MetaTags& tags, const LevelInfo& level, const Sketch& sketch, const gdtl::Fingerprint& fp) {
	tags.setString(gdtl::meta_tag::kLevelName, level.name);
	if (!level.created.empty()) tags.setString(gdtl::meta_tag::kLevelCreated, level.created);
	if (!level.localId.empty()) tags.setString(gdtl::meta_tag::kGdLocalId, level.localId);
	tags.setBytes(gdtl::meta_tag::kSketch, ByteSpan(encodeSketch(sketch)));
	tags.setBytes(gdtl::meta_tag::kFingerprint, ByteSpan(fp.data(), fp.size()));
}

gdtl::MetaTags changedTags(const gdtl::MetaTags& current, const gdtl::MetaTags& wanted) {
	gdtl::MetaTags out;
	for (const auto& [tag, value] : wanted.all()) {
		const Bytes* have = current.getBytes(tag);
		if (!have || *have != value) out.setBytes(tag, ByteSpan(value));
	}
	return out;
}

} // namespace ltl::store
