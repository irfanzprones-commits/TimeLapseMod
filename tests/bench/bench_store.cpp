// Storage benchmark. NOT a unit test: it prints what Phase 3 costs when a session OPENS (everything here runs on the
// background writer thread; nothing in this file is on the editor thread) so that "opening a big level in the editor
// is not slowed down" can be argued from numbers.
//
//   g++ -std=c++23 -O2 -DNDEBUG -pthread -Isrc -Itests/format -Itests/rec -Itests/store tests/bench/bench_store.cpp \
//       src/core/*.cpp src/core/gdtl/*.cpp src/core/rec/*.cpp src/core/store/*.cpp -o build/bench_store && build/bench_store
//
// What these numbers are, and are not: the folder is in memory (tests/store/memdir.hpp), so file-system and
// FlushFileBuffers costs are NOT in them; only the work the mod itself does (hashing, sketching, parsing headers,
// matching, planning). Timings are of this machine; run it on yours.
#include <chrono>
#include <cstdio>
#include "core/store/catalog.hpp"
#include "core/store/matching.hpp"
#include "core/store/retention.hpp"
#include "core/store/session_store.hpp"
#include "core/store/sha256.hpp"
#include "entropy.hpp"
#include "recfile.hpp"

using namespace ltl;
using namespace ltl::store;
using Clock = std::chrono::steady_clock;

namespace {
double msSince(Clock::time_point t0) { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); }
}

// recfile.hpp reports through the unit-test harness; the benchmark has no test running, so failures just print.
int main() {
	std::printf("Phase 3 storage benchmark (in-memory folder; run on your machine for real numbers)\n\n");

	// ---- SHA-256 ----
	{
		Bytes data(64u << 20);
		for (std::size_t i = 0; i < data.size(); ++i) data[i] = static_cast<Byte>(i * 31);
		const auto t0 = Clock::now();
		const auto d = sha256(ByteSpan(data));
		const double ms = msSince(t0);
		std::printf("sha256        64 MB in %8.1f ms  = %7.0f MB/s   (the fingerprint hashes ~1 KB, see below)  [%02x]\n", ms, 64.0 / (ms / 1000.0), static_cast<unsigned>(d[0]));
	}

	// ---- sketch of a level ----
	for (int n : {1'000, 50'000, 200'000}) {
		const auto objects = rf::levelObjects(n, 42);
		const auto t0 = Clock::now();
		const Sketch s = sketchOf(std::span<const gdtl::ObjectRecord>(objects));
		const double ms = msSince(t0);
		const auto t1 = Clock::now();
		const auto fp = computeFingerprint(LevelInfo{"Benchmark level", "id", ""}, s);
		const double fpMs = msSince(t1);
		std::printf("sketch+fp %8d objects: sketch %8.3f ms (%5.1f ns/object), fingerprint %6.3f ms  [%02x]\n", n, ms, ms * 1e6 / n, fpMs, static_cast<unsigned>(fp[0]));
	}

	// ---- a folder with many recordings ----
	for (int files : {20, 300}) {
		mem::MemoryDirectory dir;
		for (int i = 0; i < files; ++i) {
			rf::Spec s;
			s.file = "Level" + std::to_string(i) + "-" + std::to_string(10000000 + i) + ".gdtl";
			s.name = "Level " + std::to_string(i);
			s.objects = rf::levelObjects(2000, static_cast<std::uint64_t>(i) + 1, static_cast<std::uint32_t>(i * 40));
			s.sessions = 12;
			rf::put(dir, s);
		}
		std::uint64_t bytes = 0;
		for (const auto& n : dir.names()) bytes += dir.bytes(n).size();

		Catalog catalog(dir);
		auto t0 = Clock::now();
		const auto cold = catalog.scan();
		const double coldMs = msSince(t0);
		t0 = Clock::now();
		const auto warm = catalog.scan();
		const double warmMs = msSince(t0);

		const auto level = rf::levelObjects(50'000, 7, 5);
		const Sketch sk = sketchOf(std::span<const gdtl::ObjectRecord>(level));
		t0 = Clock::now();
		const Decision d = decide(LevelInfo{"Level 7", "", ""}, sk, cold->entries, {});
		const double decideMs = msSince(t0);

		std::vector<RetentionItem> items;
		for (const auto& e : cold->entries) items.push_back(RetentionItem{e.file, e.fileBytes, e.lastActivityUnixMs, false, false});
		RetentionPolicy pol;
		pol.maxTotalBytes = bytes / 2;
		pol.minKeep = 1;
		t0 = Clock::now();
		const auto plan = planRetention(items, pol, 1'800'000'000'000);
		const double planMs = msSince(t0);
		std::printf("folder %3d recordings (%6.1f MB): catalog cold %8.2f ms, warm %7.3f ms; decide %6.3f ms; retention plan %6.3f ms (%zu deletions) [%d]\n", files,
			static_cast<double>(bytes) / 1048576.0, coldMs, warmMs, decideMs, planMs, plan.size(), warm ? static_cast<int>(d.kind) : -1);
	}

	// ---- the whole session open for a big level ----
	for (int n : {1'000, 50'000}) {
		mem::MemoryDirectory dir;
		ent::CounterEntropy entropy{3};
		for (int i = 0; i < 100; ++i) {
			rf::Spec s;
			s.file = "L" + std::to_string(i) + "-" + std::to_string(10000000 + i) + ".gdtl";
			s.name = "L" + std::to_string(i);
			s.objects = rf::levelObjects(500, static_cast<std::uint64_t>(i) + 100, static_cast<std::uint32_t>(i * 40));
			s.sessions = 5;
			rf::put(dir, s);
		}
		SessionStore store(dir, entropy, {});
		const auto level = rf::levelObjects(n, 9, 5);
		rec::SessionParams p;
		p.wallClockUnixMs = 1'800'000'000'000;
		p.gdVersion = 2091;
		p.level = LevelInfo{"My big level", "k", ""};
		const gdtl::Snapshot snap = rf::snapshotOf(level);
		auto t0 = Clock::now();
		auto w = store.openSession(p, snap);
		const double firstMs = msSince(t0);
		const bool ok = static_cast<bool>(w);
		w->reset();
		p.wallClockUnixMs += 60'000;
		t0 = Clock::now();
		auto w2 = store.openSession(p, snap);
		const double secondMs = msSince(t0);
		std::printf("openSession   %6d-object level among 100 recordings: new recording %7.2f ms, second session (continue) %7.2f ms [%d]\n", n, firstMs, secondMs, ok ? 1 : 0);
	}
	return 0;
}
