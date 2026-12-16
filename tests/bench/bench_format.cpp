// Format benchmark. Not part of the unit tests; prints sizes and timings so the numbers in the Phase 1
// report can be reproduced on any machine:
//   g++ -std=c++23 -O2 -Isrc -Itests/format tests/bench/bench_format.cpp src/core/*.cpp src/core/gdtl/*.cpp -o build/bench && build/bench
#include <chrono>
#include <cstdio>
#include "core/crc32.hpp"
#include "core/lz4_block.hpp"
#include "file_util.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using Clock = std::chrono::steady_clock;

static double ms(Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); }
template <class F> static double best(int reps, F&& f) {
	double b = 1e18;
	for (int i = 0; i < reps; ++i) { auto t0 = Clock::now(); f(); b = (std::min)(b, ms(t0, Clock::now())); }
	return b;
}

static void keyframeBench(const char* label, std::size_t n, int style) {
	Rng rng(42);
	Snapshot s;
	s.nextRid = n + 1;
	s.settings = {{"kA13", "0"}, {"kS38", "1_40_2_125_3_255_4_0|2_0"}};
	s.objects = style < 0 ? gen::levelLike(rng, n) : gen::objects(rng, n, style);
	for (std::size_t i = 0; i < s.objects.size(); ++i) s.objects[i].rid = i + 1;

	Bytes raw;
	const double tEnc = best(3, [&] { auto b = encodeSnapshot(s, KeyframeReason::Manual); raw = std::move(*b); });
	Bytes lz;
	const double tLz = best(3, [&] { lz = lz4Compress(raw); });
	Bytes back;
	const double tUnlz = best(3, [&] { back = *lz4Decompress(lz, raw.size()); });
	Snapshot out; KeyframeReason rr{};
	const double tDec = best(3, [&] { (void)decodeSnapshot(back, rr, out); });
	std::printf("%-38s %7zu obj | raw %9zu B (%5.1f B/obj) | lz4 %9zu B (%5.1f B/obj, %3.0f%%) | encode %6.1f  compress %6.1f  decompress %5.1f  decode %6.1f ms\n",
		label, n, raw.size(), static_cast<double>(raw.size()) / static_cast<double>(n), lz.size(), static_cast<double>(lz.size()) / static_cast<double>(n),
		100.0 * static_cast<double>(lz.size()) / static_cast<double>(raw.size()), tEnc, tLz, tUnlz, tDec);
	if (!exactlyEqual(s, out)) std::printf("   !!! round trip mismatch\n");
}

int main() {
	std::printf("== keyframes (object tables)\n");
	keyframeBench("level-like (built left to right)", 5000, -1);
	keyframeBench("level-like (built left to right)", 50000, -1);
	keyframeBench("level-like (built left to right)", 500000, -1);
	keyframeBench("random positions + random props (bound)", 50000, 0);
	keyframeBench("random floats everywhere (worst case)", 50000, 1);

	std::printf("\n== event stream\n");
	{
		Rng rng(7);
		sim::ScriptOptions o; o.sessions = 2; o.eventsPerSession = 12000; o.keyframeEvery = 3000; o.cosmetic = false; o.maxCreate = 8; o.randomKeyframes = false; o.pauses = false;
		const sim::Script sc = sim::makeScript(rng, o);
		auto st = std::make_shared<MemoryFileState>();
		auto w = Writer::create(std::make_unique<MemoryFile>(st), fu::testHeader());
		auto t0 = Clock::now();
		for (const sim::Step& s : sc.steps) {
			if (s.isKeyframe) (void)(*w)->appendKeyframe(s.t, s.reason, s.snapshot); else (void)(*w)->appendEvent(s.event);
		}
		(void)(*w)->close();
		const double tWrite = ms(t0, Clock::now());
		const auto& stat = (*w)->stats();
		std::printf("%llu events + %u keyframes written in %.0f ms (%.0f events/s incl. keyframes) -> %zu bytes; events+keyframes raw %llu B, stored %llu B (%.1f%%)\n",
			static_cast<unsigned long long>(sc.eventCount), sc.keyframes, tWrite, static_cast<double>(sc.eventCount) / (tWrite / 1000.0), st->data.size(),
			static_cast<unsigned long long>(stat.rawBytes), static_cast<unsigned long long>(stat.storedBytes),
			100.0 * static_cast<double>(stat.storedBytes) / static_cast<double>(stat.rawBytes));

		const double tOpen = best(5, [&] { auto x = Reader::open(std::make_unique<MemoryFile>(st)); (void)x; });
		ReaderOptions force; force.forceRebuild = true;
		const double tRebuild = best(3, [&] { auto x = Reader::open(std::make_unique<MemoryFile>(st), force); (void)x; });
		auto r = Reader::open(std::make_unique<MemoryFile>(st));
		std::printf("open via footer %.2f ms | rebuild by scanning %.1f ms | chunks %zu\n", tOpen, tRebuild, r->index().chunks.size());
		std::size_t n = 0;
		const double tRead = best(3, [&] { n = 0; (void)r->forEachEvent(0, r->index().chunks.size(), [&](const Event&, std::uint32_t) { ++n; return true; }); });
		std::printf("decode all %zu events: %.1f ms (%.0f events/s)\n", n, tRead, static_cast<double>(n) / (tRead / 1000.0));
	}

	std::printf("\n== per-event append cost (what the writer thread pays per recorded event)\n");
	{
		auto st = std::make_shared<MemoryFileState>();
		auto w = Writer::create(std::make_unique<MemoryFile>(st), fu::testHeader());
		(void)(*w)->appendEvent(Event{0, 0, SessionStart{}});
		Rng rng(3);
		ObjectsCreated c; c.objects = gen::objects(rng, 1, 0);
		ObjectsTransformed t; t.columns = col::kX | col::kY; t.objects = gen::objects(rng, 1, 0);
		const int N = 200000;
		auto t0 = Clock::now();
		for (int i = 0; i < N; ++i) { c.objects[0].rid = static_cast<ObjectId>(i + 1); (void)(*w)->appendEvent(Event{static_cast<TimeMs>(i), 0, c}); }
		const double a = ms(t0, Clock::now());
		t0 = Clock::now();
		for (int i = 0; i < N; ++i) (void)(*w)->appendEvent(Event{static_cast<TimeMs>(N + i), 0, t});
		const double b = ms(t0, Clock::now());
		(void)(*w)->close();
		std::printf("ObjectsCreated(1 object): %.2f us/event | ObjectsTransformed(1 object, x+y): %.2f us/event | file %zu B for %d events (%.1f B/event)\n",
			a * 1000.0 / N, b * 1000.0 / N, st->data.size(), 2 * N, static_cast<double>(st->data.size()) / (2.0 * N));
	}
	return 0;
}
