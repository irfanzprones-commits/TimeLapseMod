// Writes a clean and a crash-style recording for cross-checking with tools/gdtl_inspect.py and prints
// what it wrote as JSON:
//   g++ -std=c++23 -O1 -Isrc -Itests/format tests/bench/gen_sample.cpp src/core/*.cpp src/core/gdtl/*.cpp -o build/gen_sample
//   build/gen_sample <outdir>
#include <cstdio>
#include <fstream>
#include <map>
#include "file_util.hpp"

using namespace ltl;
using namespace ltl::gdtl;

// One JSON object per file with BOTH views a reader can take:
//   "fast"  - how the reader opens it normally (footer + index when intact)
//   "scan"  - the full scan that verifies every chunk (forceRebuild), comparable with the Python inspector
static void dataFields(const Reader& r, bool leadingComma) {
	std::map<std::uint64_t, std::uint64_t> byType;
	(void)r.forEachEvent(0, r.index().chunks.size(), [&](const Event& e, std::uint32_t) { ++byType[eventTypeId(e.payload)]; return true; }, false);
	std::size_t ev = 0, kf = 0, meta = 0;
	for (auto& c : r.index().chunks) { ev += c.is(ChunkType::Events); kf += c.is(ChunkType::Keyframe); meta += c.is(ChunkType::Meta); }
	std::printf("%s\"trailing_bytes\": %llu, \"valid_end\": %llu, \"file_size\": %llu, \"chunks\": %zu, \"event_chunks\": %zu, "
		"\"keyframe_chunks\": %zu, \"meta_chunks\": %zu, \"events\": %llu, \"sessions\": %zu, \"recorded_ms\": %llu, \"events_by_type\": {",
		leadingComma ? ", " : "", static_cast<unsigned long long>(r.report().fileSize - r.report().validEnd), static_cast<unsigned long long>(r.report().validEnd),
		static_cast<unsigned long long>(r.report().fileSize), r.index().chunks.size(), ev, kf, meta,
		static_cast<unsigned long long>(r.index().eventCount()), r.index().sessions.size(), static_cast<unsigned long long>(r.index().recordedMs()));
	bool first = true;
	for (auto& [t, n] : byType) { std::printf("%s\"%llu\": %llu", first ? "" : ", ", static_cast<unsigned long long>(t), static_cast<unsigned long long>(n)); first = false; }
	std::printf("}");
}

static void summary(const char* name, const std::filesystem::path& path, const char* tail) {
	std::printf("\"%s\": {", name);
	{
		auto f = StdFile::open(path, StdFile::Mode::ReadOnly);
		auto r = Reader::open(**f);
		if (!r) { std::printf("\"error\": \"%s\"}%s\n", describe(r.error()).c_str(), tail); return; }
		std::printf("\"fast\": {\"used_footer\": %s}, \"scan\": {", r->report().usedFooter ? "true" : "false");
	}
	auto f = StdFile::open(path, StdFile::Mode::ReadOnly);
	ReaderOptions force; force.forceRebuild = true;
	auto r = Reader::open(**f, force);
	dataFields(*r, false);
	std::printf("}}%s\n", tail);
}

int main(int argc, char** argv) {
	if (argc == 3 && std::string(argv[1]) == "--summarize") {  // one-line JSON summary of any file (used by crosscheck.py)
		summary("file", argv[2], "");
		return 0;
	}
	const std::filesystem::path dir = argc > 1 ? argv[1] : ".";
	std::filesystem::create_directories(dir);
	Rng rng(2026);
	sim::ScriptOptions o; o.sessions = 3; o.eventsPerSession = 300; o.keyframeEvery = 60; o.cosmetic = true; o.maxCreate = 12;
	const sim::Script sc = sim::makeScript(rng, o);
	WriterOptions opt; opt.maxEventsPerChunk = 64;
	{
		auto f = StdFile::open(dir / "closed.gdtl", StdFile::Mode::CreateTruncate);
		auto w = Writer::create(std::move(*f), fu::testHeader(7), opt);
		MetaTags m; m.setString(meta_tag::kDisplayName, "Sample recording"); (void)(*w)->appendMeta(m);
		fu::playScript(**w, sc);
		(void)(*w)->close();
	}
	{  // what a crash leaves: everything flushed, no footer, and half of a chunk at the end
		auto f = StdFile::open(dir / "crashed.gdtl", StdFile::Mode::CreateTruncate);
		auto w = Writer::create(std::move(*f), fu::testHeader(8), opt);
		fu::playScript(**w, sc);
		(void)(*w)->flush();
		w->reset();
		std::vector<Event> evs = {{0, 0, Bookmark{"torn"}}};
		const Bytes payload = fu::encodeEvents(evs);
		Bytes chunk = fu::rawChunk(1, 0, payload, static_cast<std::uint32_t>(payload.size()), 1, 2, 0, 0, 0);
		chunk.resize(chunk.size() - 3);  // the last 3 bytes never reached the disk
		std::ofstream out(dir / "crashed.gdtl", std::ios::binary | std::ios::app);
		out.write(reinterpret_cast<const char*>(chunk.data()), static_cast<std::streamsize>(chunk.size()));
	}
	std::printf("{\n");
	summary("closed", dir / "closed.gdtl", ",");
	summary("crashed", dir / "crashed.gdtl", "");
	std::printf("}\n");
	return 0;
}
