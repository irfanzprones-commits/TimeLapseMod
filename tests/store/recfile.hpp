// TEST SCAFFOLDING: builds recordings of every kind a recordings folder can contain (Phase 3 identity tags, Phase 2
// files with only a level name, files that were not closed, files with a torn tail) with the real Writer.
#pragma once
#include <string>
#include <vector>
#include "core/gdtl/reader.hpp"
#include "core/gdtl/writer.hpp"
#include "core/store/identity.hpp"
#include "core/store/uuid.hpp"
#include "memdir.hpp"
#include "rng.hpp"

namespace rf {

using namespace ltl;

inline std::vector<gdtl::ObjectRecord> levelObjects(int n, std::uint64_t seed, std::uint32_t keyBase = 1) {
	Rng r(seed);
	std::vector<gdtl::ObjectRecord> v;
	for (int i = 0; i < n; ++i) {
		gdtl::ObjectRecord o;
		o.key = keyBase + static_cast<std::uint32_t>(r.below(30));
		o.x = 15.0f + 30.0f * static_cast<float>(r.below(2000));
		o.y = 15.0f + 30.0f * static_cast<float>(r.below(80));
		v.push_back(o);
	}
	return v;
}

inline gdtl::Snapshot snapshotOf(std::vector<gdtl::ObjectRecord> objects) {
	gdtl::Snapshot s;
	for (std::size_t i = 0; i < objects.size(); ++i) objects[i].rid = i + 1;
	s.nextRid = objects.size() + 1;
	s.objects = std::move(objects);
	return s;
}

inline store::Uuid uuidFrom(std::uint64_t n) {
	store::Uuid u{};
	for (std::size_t i = 0; i < 8; ++i) u[i] = static_cast<Byte>((n >> (8 * i)) & 0xFF);
	u[6] = static_cast<Byte>((u[6] & 0x0F) | 0x40);
	u[8] = static_cast<Byte>(0x80 | (n & 0x3F));
	return u;
}

struct Spec {
	std::string file;
	std::string name = "Level";
	std::string localId, created;
	std::vector<gdtl::ObjectRecord> objects;   // the level as of the last save
	bool identityTags = true;                  // false: a Phase 2 file (only the level name tag)
	std::uint64_t idSeed = 0;                  // 0 = derive from the file name
	store::Uuid parent{};
	std::uint32_t sessions = 1;
	std::int64_t firstStartMs = 1'700'000'000'000;
	std::uint64_t sessionLenMs = 60'000;
	std::int64_t gapMs = 3'600'000;
	bool endLastSession = true;
	bool closeFile = true;
	std::size_t tornTailBytes = 0;             // garbage appended after the last chunk (a half-written chunk)
};

// Writes the recording into `dir` as `spec.file`. Returns the file's timelapse id.
inline store::Uuid put(mem::MemoryDirectory& dir, const Spec& spec) {
	std::uint64_t seed = spec.idSeed;
	if (seed == 0)
		for (char c : spec.file) seed = seed * 131 + static_cast<unsigned char>(c);
	const store::Uuid id = uuidFrom(seed);

	const store::Sketch sketch = store::sketchOf(std::span<const gdtl::ObjectRecord>(spec.objects));
	const LevelInfo level{spec.name, spec.localId, spec.created};
	gdtl::HeaderInfo h;
	h.gdVersion = 2091;
	h.createdUnixMs = static_cast<std::uint64_t>(spec.firstStartMs);
	h.id = id;
	h.parent = spec.parent;
	h.fingerprint = store::computeFingerprint(level, sketch);
	h.tags.setString(gdtl::meta_tag::kModVersion, "test");
	h.tags.setString(gdtl::meta_tag::kPlatform, "windows");
	if (spec.identityTags) store::writeIdentity(h.tags, level, sketch, h.fingerprint);
	else h.tags.setString(gdtl::meta_tag::kLevelName, spec.name);

	auto state = std::make_shared<gdtl::MemoryFileState>();
	auto w = gdtl::Writer::create(std::make_unique<gdtl::MemoryFile>(state), h);
	REQUIRE_OK(w);
	for (std::uint32_t s = 0; s < spec.sessions; ++s) {
		const std::int64_t start = spec.firstStartMs + static_cast<std::int64_t>(s) * (static_cast<std::int64_t>(spec.sessionLenMs) + spec.gapMs);
		gdtl::SessionStart ss;
		ss.wallClockUnixMs = start;
		ss.gdVersion = 2091;
		ss.modVersion = "test";
		CHECK_OK((*w)->appendEvent(gdtl::Event{0, 0, ss}));
		CHECK_OK((*w)->appendKeyframe(0, gdtl::KeyframeReason::SessionStart, snapshotOf(spec.objects)));
		// a little activity so the session has a duration
		gdtl::Bookmark bm;
		CHECK_OK((*w)->appendEvent(gdtl::Event{spec.sessionLenMs, 0, bm}));
		const bool last = s + 1 == spec.sessions;
		if (!last || spec.endLastSession) {
			gdtl::SessionEnd se;
			se.wallClockUnixMs = start + static_cast<std::int64_t>(spec.sessionLenMs);
			se.reason = gdtl::SessionEndReason::SavedAndExited;
			CHECK_OK((*w)->appendEvent(gdtl::Event{spec.sessionLenMs, 0, se}));
		}
	}
	if (spec.closeFile) CHECK_OK((*w)->close());
	else CHECK_OK((*w)->flush());
	Bytes bytes = state->data;
	for (std::size_t i = 0; i < spec.tornTailBytes; ++i) bytes.push_back(static_cast<Byte>(0xA5 ^ i));
	dir.put(spec.file, std::move(bytes));
	return id;
}

inline Result<gdtl::Reader> open(mem::MemoryDirectory& dir, const std::string& file) {
	auto f = dir.open(file, store::OpenMode::ReadOnly);
	if (!f) return unexpected(f.error());
	return gdtl::Reader::open(std::move(*f));
}

} // namespace rf
