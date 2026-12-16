// Helpers shared by the file-level tests.
#pragma once
#include <chrono>
#include <filesystem>
#include "core/crc32.hpp"
#include "core/gdtl/reader.hpp"
#include "core/gdtl/writer.hpp"
#include "harness.hpp"
#include "sim.hpp"

namespace fu {
using namespace ltl;
using namespace ltl::gdtl;

inline HeaderInfo testHeader(std::uint64_t seed = 1) {
	Rng r(seed);
	HeaderInfo h;
	h.gdVersion = 2091;
	h.createdUnixMs = 1'700'000'000'000ull + seed;
	for (auto& b : h.id) b = static_cast<Byte>(r.u32());
	for (auto& b : h.fingerprint) b = static_cast<Byte>(r.u32());
	h.tags.setString(meta_tag::kLevelName, "Test Level " + std::to_string(seed));
	h.tags.setString(meta_tag::kModVersion, "0.1.0-test");
	h.tags.setString(meta_tag::kPlatform, "windows");
	return h;
}

inline void playScript(Writer& w, const sim::Script& sc) {
	for (const sim::Step& s : sc.steps) {
		if (s.isKeyframe) CHECK_OK(w.appendKeyframe(s.t, s.reason, s.snapshot));
		else CHECK_OK(w.appendEvent(s.event));
	}
}

// Writes the script into memory. close == false leaves the file as a crash would (everything
// flushed, no index/footer).
inline std::shared_ptr<MemoryFileState> writeScript(const sim::Script& sc, const WriterOptions& opt = {}, bool close = true,
	const HeaderInfo& h = testHeader()) {
	auto st = std::make_shared<MemoryFileState>();
	auto w = Writer::create(std::make_unique<MemoryFile>(st), h, opt);
	REQUIRE_OK(w);
	playScript(**w, sc);
	if (close) CHECK_OK((*w)->close()); else CHECK_OK((*w)->flush());
	return st;
}

inline std::vector<Event> allEvents(const Reader& r, bool skipUnknown = false) {
	std::vector<Event> v;
	auto res = r.forEachEvent(0, r.index().chunks.size(), [&](const Event& e, std::uint32_t) { v.push_back(e); return true; }, skipUnknown);
	CHECK_OK(res);
	return v;
}

inline std::vector<Event> scriptEvents(const sim::Script& sc) {
	std::vector<Event> v;
	for (const sim::Step& s : sc.steps) if (!s.isKeyframe) v.push_back(s.event);
	return v;
}

inline bool sameEvents(const std::vector<Event>& a, const std::vector<Event>& b, std::size_t count) {
	if (a.size() < count || b.size() < count) return false;
	for (std::size_t i = 0; i < count; ++i) if (!exactlyEqual(a[i], b[i])) return false;
	return true;
}

inline Result<Reader> openBytes(const Bytes& bytes, std::unique_ptr<MemoryFile>& holder, const ReaderOptions& opt = {}) {
	holder = std::make_unique<MemoryFile>(bytes);
	return Reader::open(*holder, opt);
}

// A hand-built chunk (for crafting damaged or future-version files).
inline Bytes rawChunk(std::uint8_t type, std::uint8_t codec, ByteSpan stored, std::uint32_t rawSize, std::uint32_t count,
	std::uint32_t session, TimeMs t0, TimeMs t1, std::uint64_t firstSeq) {
	ChunkHeader h;
	h.type = type; h.codec = codec;
	h.storedSize = static_cast<std::uint32_t>(stored.size()); h.rawSize = rawSize;
	h.payloadCrc = crc32(stored);
	h.count = count; h.session = session; h.tStart = t0; h.tEnd = t1; h.firstSeq = firstSeq;
	ByteWriter w;
	w.bytes(ByteSpan(encodeChunkHeader(h)));
	w.bytes(stored);
	return w.take();
}

inline Bytes encodeEvents(const std::vector<Event>& evs) {
	ByteWriter out, scratch;
	TimeMs prev = evs.empty() ? 0 : evs.front().t;
	for (const Event& e : evs) { CHECK_OK(encodeEventRecord(out, scratch, prev, e)); prev = e.t; }
	return out.data();
}

inline sim::Script smallScript(std::uint64_t seed, std::uint32_t sessions = 2, std::uint32_t events = 60, bool cosmetic = false) {
	Rng rng(seed);
	sim::ScriptOptions o;
	o.sessions = sessions; o.eventsPerSession = events; o.cosmetic = cosmetic; o.keyframeEvery = 25; o.maxCreate = 6;
	return sim::makeScript(rng, o);
}

struct TempDir {
	std::filesystem::path path;
	TempDir() {
		static int counter = 0;
		path = std::filesystem::temp_directory_path() / ("ltl_gdtl_test_" + std::to_string(TempDir::getpid_like()) + "_" + std::to_string(++counter));
		std::filesystem::create_directories(path);
	}
	~TempDir() { std::error_code ec; std::filesystem::remove_all(path, ec); }
	static long getpid_like() { return static_cast<long>(std::chrono::steady_clock::now().time_since_epoch().count() & 0xFFFFFF); }
};
} // namespace fu
