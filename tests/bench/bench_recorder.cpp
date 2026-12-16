// Recorder benchmark. NOT a unit test: it prints what the recorder costs the EDITOR thread and what the
// WRITER thread has to do, so "no measurable editor slowdown" can be argued from numbers.
//
//   g++ -std=c++23 -O2 -DNDEBUG -pthread -Isrc -Itests/format -Itests/rec tests/bench/bench_recorder.cpp 
//       src/core/*.cpp src/core/gdtl/*.cpp src/core/rec/*.cpp -o build/bench_recorder && build/bench_recorder
//
// What these numbers are, and are not:
//   * Everything runs against the FAKE editor (tests/rec/fake_editor.hpp). The fake's readObject() builds a save
//     string with formatObjectString(); the game's own GameObject::getSaveString() is NOT measured here and may
//     well be slower. What IS measured is everything the recorder does around it: the hook scope, finding what an
//     action touched, parsing the save string, hashing, building the message, handing it to the queue.
//   * The hook and flush figures come from the Recorder's own CostMeters (the same ones the mod prints into
//     the Geode log when a session ends), so the in-game figures are directly comparable.
//   * The sink here only stores the messages (what the real queue does on the editor thread, minus a mutex).
//     The writer side is measured afterwards by feeding the same messages to the real Pipeline.
//   * Timings are of this machine; run it on yours.
#include <chrono>
#include <cstdio>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <memory>
#include <string>
#include <vector>

#include "core/gdtl/io.hpp"
#include "core/rec/pipeline.hpp"
#include "core/rec/recorder.hpp"
#include "fake_editor.hpp"

using namespace ltl;
using namespace ltl::rec;
using Clock = std::chrono::steady_clock;

namespace {

double msSince(Clock::time_point t0) { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); }
double nsSince(Clock::time_point t0) { return std::chrono::duration<double, std::nano>(Clock::now() - t0).count(); }

// What the editor thread's side of the real queue does: take the message and keep it.
class CaptureSink final : public IMessageSink {
public:
	std::vector<Message> messages;
	bool push(Message&& m, bool) override {
		messages.push_back(std::move(m));
		return true;
	}
};

struct BenchRig {
	ManualClock clock;
	CaptureSink sink;
	fake::FakeEditor ed;
	std::unique_ptr<Recorder> recorder;

	explicit BenchRig(int objects) {
		ed.clock = &clock;
		recorder = std::make_unique<Recorder>(RecorderConfig{}, ed, sink, clock, ed.armFn());
		ed.R = recorder.get();
		Rng r(7);
		for (int i = 0; i < objects; ++i)
			ed.spawn(fake::makeObject(static_cast<std::uint32_t>(1 + r.below(30)), 15.0f + 30.0f * static_cast<float>(r.below(5000)), 15.0f + 30.0f * static_cast<float>(r.below(80))));
		ed.settings["kA2"] = "1";
		ed.settings["kS38"] = "1_40_2_125";
	}

	// A fresh set of meters for the next scenario (the bench is the only code that does this).
	void resetMeters() {
		auto& st = const_cast<RecorderStats&>(recorder->stats());
		st.hookCost = CostMeter{};
		st.flushCost = CostMeter{};
		st.thoroughCost = CostMeter{};
	}
	const RecorderStats& stats() const { return recorder->stats(); }

	std::vector<Handle> firstN(std::size_t n) const {
		return std::vector<Handle>(ed.order.begin(), ed.order.begin() + static_cast<std::ptrdiff_t>((std::min)(n, ed.order.size())));
	}
};

void printMeter(const char* what, const CostMeter& m, double unitDiv, const char* unit) {
	if (m.count() == 0) {
		std::printf("    %-46s (none)\n", what);
		return;
	}
	std::printf("    %-46s n=%-6llu mean %9.2f  p95<= %9.2f  max %9.2f %s\n", what, static_cast<unsigned long long>(m.count()), m.meanNs() / unitDiv,
		static_cast<double>(m.percentileNs(95)) / unitDiv, static_cast<double>(m.maxNs()) / unitDiv, unit);
}

void scenarios(int level) {
	std::printf("\n=== level with %d objects\n", level);
	BenchRig rig(level);
	Recorder& r = *rig.recorder;

	// ---- start of the session: the only O(level) work besides save-time passes ----
	auto t0 = Clock::now();
	const bool started = r.beginSession();
	std::printf("  beginSession (reads every object once)            %9.1f ms  (%s)\n", msSince(t0), started ? "ok" : "FAILED");
	if (!started) return;

	// ---- A: what every hooked game call pays, no read ----
	{
		constexpr int kN = 2'000'000;
		auto s = Clock::now();
		for (int i = 0; i < kN; ++i) {
			auto scope = r.scope(Hook::UiMoveObject);  // a Defer hook: noted, read later by the settle timer
			(void)scope;
		}
		const double perScope = nsSince(s) / kN;
		auto outer = r.scope(Hook::UiOnPaste);
		s = Clock::now();
		for (int i = 0; i < kN; ++i) {
			auto scope = r.scope(Hook::LayerCreateObject);  // nested inside the outer scope: only counted
			(void)scope;
		}
		const double perNested = nsSince(s) / kN;
		(void)outer;
		std::printf("  hook scope open+close, outermost Defer hook          %7.1f ns each\n", perScope);
		std::printf("  hook scope open+close, nested inside another scope   %7.1f ns each\n", perNested);
	}
	// settle what scenario A left pending, so it does not leak into the next one
	rig.ed.advance(1000);
	rig.resetMeters();

	// ---- B: place one block (no membership read) ----
	{
		constexpr int kN = 2000;
		Rng rng(1);
		for (int i = 0; i < kN; ++i) {
			rig.ed.placeOne(fake::makeObject(static_cast<std::uint32_t>(1 + rng.below(30)), 15.0f + static_cast<float>(i) * 30.0f, 15.0f));
			rig.ed.advance(20);
		}
		std::printf("  place one block x%d\n", kN);
		printMeter("recorder: whole read-and-send of the action", rig.stats().flushCost, 1000.0, "us");
		printMeter("recorder: scope open+close (sampled)", rig.stats().hookCost, 1.0, "ns");
	}
	rig.resetMeters();

	// ---- C: delete one selected block (membership scan: compares the whole object list) ----
	{
		constexpr int kN = 100;
		for (int i = 0; i < kN; ++i) {
			rig.ed.select({rig.ed.order[static_cast<std::size_t>(i) * 3 % rig.ed.order.size()]});
			rig.ed.deleteSelected();
			rig.ed.advance(20);
		}
		std::printf("  delete one block x%d (reads the editor's whole object list)\n", kN);
		printMeter("recorder: whole read-and-send of the action", rig.stats().flushCost, 1000.0, "us");
	}
	rig.resetMeters();

	// ---- D: paste a group ----
	for (int n : {100, 5000}) {
		const int reps = n > 1000 ? 3 : 20;
		std::vector<gdtl::ObjectRecord> recs;
		Rng rng(2);
		for (int i = 0; i < n; ++i) recs.push_back(fake::makeObject(static_cast<std::uint32_t>(1 + rng.below(30)), static_cast<float>(i) * 30.0f, 300.0f));
		for (int i = 0; i < reps; ++i) {
			rig.ed.paste(recs, 100.0f, 0.0f);
			rig.ed.advance(20);
		}
		std::printf("  paste %d blocks x%d\n", n, reps);
		printMeter("recorder: whole read-and-send of the action", rig.stats().flushCost, 1000.0, "us");
		rig.resetMeters();
	}

	// ---- E: drag 1000 selected blocks for one second (60 frames), then let go ----
	{
		const std::size_t sel = 1000;
		rig.ed.select(rig.firstN(sel));
		rig.ed.drag(300.0f, 90.0f, 60, 16, true);
		std::printf("  drag %zu selected blocks for 60 frames, then settle (each frame: %zu hook calls)\n", sel, sel);
		printMeter("recorder: scope open+close (sampled)", rig.stats().hookCost, 1.0, "ns");
		printMeter("recorder: the single read after the gesture", rig.stats().flushCost, 1000.0, "us");
	}
	rig.resetMeters();

	// ---- F: a button on a big selection (flip) ----
	{
		rig.ed.select(rig.firstN(1000));
		for (int i = 0; i < 10; ++i) {
			rig.ed.flip(true);
			rig.ed.advance(20);
		}
		std::printf("  flip 1000 selected blocks x10\n");
		printMeter("recorder: whole read-and-send of the action", rig.stats().flushCost, 1000.0, "us");
	}
	rig.resetMeters();

	// ---- G: the thorough pass before the editor saves ----
	{
		for (int i = 0; i < 3; ++i) {
			r.beforeSave();
			r.afterSave();
		}
		std::printf("  thorough pass before a save (reads every object) x3\n");
		printMeter("recorder: one pass", rig.stats().thoroughCost, 1e6, "ms");
	}

	// ---- the other side: what the writer thread does with these messages ----
	r.endSession(gdtl::SessionEndReason::SavedAndExited, true);
	std::size_t edits = 0, observed = 0;
	for (const Message& m : rig.sink.messages)
		if (auto* e = std::get_if<msg::Edit>(&m)) {
			++edits;
			observed += e->observed.size();
		}
	ManualClock wclock;
	auto state = std::make_shared<gdtl::MemoryFileState>();
	Pipeline pipeline(
		PipelineConfig{},
		[state](const SessionParams&) -> Result<std::unique_ptr<gdtl::Writer>> {
			return gdtl::Writer::create(std::make_unique<gdtl::MemoryFile>(state), fu::testHeader());
		},
		wclock);
	double beginMs = 0, restMs = 0;
	for (Message& m : rig.sink.messages) {
		const std::uint64_t at = std::visit([](const auto& x) { return x.at; }, m);
		if (at > wclock.steadyMs()) wclock.advance(at - wclock.steadyMs());
		const bool isBegin = std::holds_alternative<msg::BeginSession>(m);
		auto s = Clock::now();
		pipeline.process(std::move(m));
		(isBegin ? beginMs : restMs) += msSince(s);
	}
	std::printf("  writer thread: session start (initial keyframe of %d objects) %8.1f ms\n", level, beginMs);
	std::printf("  writer thread: %zu edits carrying %zu object records           %8.1f ms  (%.2f us per object record)\n", edits, observed, restMs,
		observed ? restMs * 1000.0 / static_cast<double>(observed) : 0.0);
	std::printf("  file: %zu bytes for %d objects + %zu edits; pipeline failed=%s\n", state->data.size(), level, edits, pipeline.failed() ? "yes" : "no");
}

// Live heap bytes (glibc only). 0 where it cannot be measured.
std::size_t liveHeapBytes() {
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
	return mallinfo2().uordblks;
#else
	return 0;
#endif
}

class DiscardSink final : public IMessageSink {
public:
	bool push(Message&&, bool) override { return true; }
};

// What the recorder keeps in memory per object, on each side. The fake objects carry no extra properties, so a
// real level (groups, colours, triggers) needs somewhat more.
void memoryPerObject(int n) {
	if (liveHeapBytes() == 0) {
		std::printf("\n=== memory: not measurable here (needs glibc >= 2.33)\n");
		return;
	}
	ManualClock clock;
	DiscardSink sink;
	fake::FakeEditor ed;
	ed.clock = &clock;
	Rng r(7);
	for (int i = 0; i < n; ++i)
		ed.spawn(fake::makeObject(static_cast<std::uint32_t>(1 + r.below(30)), 15.0f + 30.0f * static_cast<float>(r.below(5000)), 15.0f + 30.0f * static_cast<float>(r.below(80))));
	Recorder recorder(RecorderConfig{}, ed, sink, clock, ed.armFn());
	ed.R = &recorder;
	const std::size_t before = liveHeapBytes();
	const bool ok = recorder.beginSession();
	const std::size_t registry = liveHeapBytes() - before;  // the BeginSession message was dropped by the sink
	recorder.endSession(gdtl::SessionEndReason::SavedAndExited, false);

	// the writer side: feed the same initial snapshot to a Pipeline and measure what it holds afterwards
	CaptureSink capture;
	const std::size_t h0 = liveHeapBytes();
	Recorder rec2(RecorderConfig{}, ed, capture, clock, ed.armFn());
	ed.R = &rec2;
	(void)rec2.beginSession();  // registry + the BeginSession message (held by `capture`)
	ed.R = nullptr;
	auto state = std::make_shared<gdtl::MemoryFileState>();
	Pipeline pipeline(
		PipelineConfig{},
		[state](const SessionParams&) -> Result<std::unique_ptr<gdtl::Writer>> {
			return gdtl::Writer::create(std::make_unique<gdtl::MemoryFile>(state), fu::testHeader());
		},
		clock);
	pipeline.process(std::move(capture.messages.front()));
	capture.messages.clear();  // the message is gone: what is left is rec2's registry and the pipeline's own state
	const std::size_t held = liveHeapBytes() - h0;
	const std::size_t fileBytes = state->data.size();
	const std::size_t shadow = held - std::min(held, registry + fileBytes);
	std::printf("\n=== memory for a level of %d plain objects (%s; glibc live heap)\n", n, ok ? "ok" : "FAILED");
	std::printf("  editor-thread side: registry + scan buffer             %6.1f bytes per object\n", static_cast<double>(registry) / n);
	std::printf("  writer thread: shadow state of the level               %6.1f bytes per object\n", static_cast<double>(shadow) / n);
	std::printf("  (this test keeps the .gdtl bytes in memory too: %.1f bytes per object; the real StdFile writes them to disk)\n", static_cast<double>(fileBytes) / n);
}

} // namespace

int main() {
	std::printf("recorder benchmark (fake editor: the game's own getSaveString is NOT included)\n");
	scenarios(10'000);
	scenarios(100'000);
	scenarios(500'000);
	memoryPerObject(100'000);
	return 0;
}
