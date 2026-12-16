// Replay-view benchmark. NOT a unit test: it prints what the Phase 5 view costs per frame when a level of 50,000 objects is
// replayed, so that "50,000 objects stay playable" can be argued from numbers.
//
//   g++ -std=c++23 -O2 -DNDEBUG -pthread -Isrc tests/bench/bench_view.cpp src/core/*.cpp src/core/gdtl/*.cpp
//       src/core/replay/*.cpp src/core/view/*.cpp -o build/bench_view && build/bench_view
//
// What these numbers are, and are not:
//   * The workload is the synthetic recording of src/core/view/synthetic.*, the same generator the in-game self-test plays
//     (hidden setting `p5-selftest`), so the figures here and the figures [LTL][P5] logs in the game describe one workload.
//     Two layouts: a "strip" (7 objects per column, 50,000 objects = 210,000 units long: a typical long level) and a "block"
//     (200 per column: every 30 x 30 square filled, the worst case for the number of sprites in view).
//   * The recording is in memory and read back through the real Reader and LZ4; the replay engine, the scene controller, the
//     camera and the highlights are the real ones, with the real time budget (4 ms of scene work per frame).
//   * The PORT is a counter: it stores what it is told in a table and draws nothing. In the game every createObject /
//     updateObject also costs a real sprite's property setters and the draw itself costs GPU time. NEITHER IS IN THESE
//     NUMBERS. They bound the logic (what the view decides, how much work it hands the port per frame), not the game's frame time.
//     The self-test measures the rest on the player's machine.
//   * Viewport sizes are in POINTS, the unit the view works in: GD's window is about 569 x 320 points whatever the screen's
//     resolution, so a picture-in-picture of half the window is 284 x 160. ("STRESS" rows use twice the window: not a real size.)
//   * Time is wall time on one thread of this machine (2 cores, -O2). A frame is 16 simulated ms; the compute time of the frame is
//     what is measured, so "frames over 16.7 ms" means "the logic alone would not fit in a 60 fps frame".
//   * Section 4 (the select-all spike) is reported apart from the rest on purpose: the engine applies an event whole, so an
//     event that moves 50,000 objects costs one long tick (it is NOT budgeted); that is a known limit, not a surprise.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#if defined(__GLIBC__)  // (defined by the C library headers above)
#include <malloc.h>
#endif
#include <memory>
#include <string>
#include <vector>
#include "core/gdtl/io.hpp"
#include "core/replay/engine.hpp"
#include "core/view/synthetic.hpp"
#include "core/view/view.hpp"

using namespace ltl;
using namespace ltl::view;
using Clock = std::chrono::steady_clock;

namespace {

const Clock::time_point g_start = Clock::now();

double msSince(Clock::time_point t0) { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); }
double nowMs() { return msSince(g_start); }

template <class R>
void must(const R& r, const char* what) {
	if (!r) {
		std::printf("\n!!! %s failed: %s\n", what, r.error().message.c_str());
		std::exit(1);
	}
}

struct Series {
	std::vector<double> v;
	void add(double x) { v.push_back(x); }
	double mean() const {
		if (v.empty()) return 0;
		double s = 0;
		for (double x : v) s += x;
		return s / static_cast<double>(v.size());
	}
	double pct(double p) const {
		if (v.empty()) return 0;
		std::vector<double> c = v;
		std::sort(c.begin(), c.end());
		return c[static_cast<std::size_t>(p * static_cast<double>(c.size() - 1))];
	}
	double max() const { return v.empty() ? 0 : *std::max_element(v.begin(), v.end()); }
	double sum() const {
		double s = 0;
		for (double x : v) s += x;
		return s;
	}
	std::string str() const {
		char b[160];
		std::snprintf(b, sizeof b, "mean %7.3f  p50 %7.3f  p95 %7.3f  p99 %7.3f  max %7.3f ms", mean(), pct(0.5), pct(0.95), pct(0.99), max());
		return b;
	}
};

// The port the view draws on: it counts, and keeps a table of what is "on screen" (a slot per node, like the game's sprite
// table), so that a create or an update is at least a write of the node's data.
struct CountingPort final : IScenePort {
	std::vector<ObjectVisual> table{ObjectVisual{}};  // slot 0 is "no node"
	std::vector<NodeId> freeSlots;
	std::size_t live = 0, peak = 0, cells = 0, highlightQuads = 0;
	std::uint64_t creates = 0, updates = 0, destroys = 0, cellCalls = 0, highlightCalls = 0, viewCalls = 0;
	std::uint64_t lastOpsMark = 0;

	NodeId createObject(const ObjectVisual& v) override {
		++creates;
		NodeId id;
		if (!freeSlots.empty()) {
			id = freeSlots.back();
			freeSlots.pop_back();
			table[id] = v;
		} else {
			id = static_cast<NodeId>(table.size());
			table.push_back(v);
		}
		++live;
		peak = (std::max)(peak, live);
		return id;
	}
	void updateObject(NodeId id, const ObjectVisual& v) override {
		++updates;
		table[id] = v;
	}
	void destroyObject(NodeId id) override {
		++destroys;
		freeSlots.push_back(id);
		--live;
	}
	void setCells(const CellQuad*, std::size_t count) override {
		++cellCalls;
		cells = count;
	}
	void setHighlights(const HighlightQuad*, std::size_t count) override {
		++highlightCalls;
		highlightQuads = count;
	}
	void setView(const Camera&, Size) override { ++viewCalls; }
	void setBackground(Rgb) override {}
	std::uint64_t portOps() const { return creates + updates + destroys; }
};

struct Rig {
	synthetic::Made made;
	std::unique_ptr<replay::ReplayEngine> engine;
	CountingPort port;
	BlockMetrics metrics;
	std::unique_ptr<ReplayView> view;
	double sim = 0.0;  // simulated real time, ms
	Size viewport{480, 270};
};

synthetic::Made generate(const synthetic::Spec& sp, const char* label) {
	const auto t0 = Clock::now();
	auto made = synthetic::generate(sp);
	must(made, "generate a recording");
	std::printf("  [%s] %zu objects, %llu events, %llu keyframes, %.1f MB, %zu objects at the end (generated in %.0f ms)\n", label, sp.objects,
		static_cast<unsigned long long>(made->events), static_cast<unsigned long long>(made->keyframes), static_cast<double>(made->bytes) / 1048576.0, made->objectsAtEnd, msSince(t0));
	return std::move(*made);
}

std::unique_ptr<replay::ReplayEngine> openEngine(const synthetic::Made& made) {
	auto reader = gdtl::Reader::open(std::make_unique<gdtl::MemoryFile>(made.file));
	must(reader, "open the recording");
	auto engine = replay::ReplayEngine::createFromFile(std::make_shared<const gdtl::Reader>(std::move(*reader)));
	must(engine, "create the engine");
	return std::move(*engine);
}

Vec2 levelCenter(const gdtl::State& st) {
	Rect box = Rect::nothing();
	for (const auto& [rid, o] : st.objects) {
		(void)rid;
		box.include({o.x, o.y, o.x, o.y});
	}
	return box.isEmpty() ? Vec2{} : box.center();
}

// mode Free: the camera starts at the middle of the level at `zoom`.
std::unique_ptr<Rig> makeRig(const synthetic::Made& made, Size vp, CameraMode mode, double zoom, const ViewConfig& base = {}) {
	auto rig = std::make_unique<Rig>();
	rig->made = made;
	rig->engine = openEngine(made);
	ViewConfig cfg = base;
	cfg.camera.mode = mode;
	rig->view = std::make_unique<ReplayView>(*rig->engine, rig->port, rig->metrics, cfg, [] { return nowMs(); });
	rig->viewport = vp;
	if (mode == CameraMode::Free) rig->view->camera().setCamera(Camera{levelCenter(rig->engine->state()), zoom});
	return rig;
}

constexpr double kFrameMs = 16.0;

FrameReport step(Rig& r, double* wallMs = nullptr) {
	const double t0 = nowMs();
	FrameReport rep = r.view->frame({kFrameMs, r.sim, r.viewport});
	if (wallMs) *wallMs = nowMs() - t0;
	r.sim += kFrameMs;
	return rep;
}

// Frames until the scene is idle (a complete picture), at most `limit`. Returns the number of frames; `total` = compute ms.
struct Settled {
	std::size_t frames = 0;
	double totalMs = 0, maxMs = 0;
	std::size_t peakNodes = 0;
	std::uint64_t portOps = 0;
	bool idle = false;
	FrameReport last;
};
Settled settle(Rig& r, std::size_t limit = 4000) {
	Settled s;
	const std::uint64_t ops0 = r.port.portOps();
	for (; s.frames < limit;) {
		double w = 0;
		const FrameReport rep = step(r, &w);
		++s.frames;
		s.totalMs += w;
		s.maxMs = (std::max)(s.maxMs, w);
		s.peakNodes = (std::max)(s.peakNodes, rep.nodes);
		s.last = rep;
		if (rep.idle) {
			s.idle = true;
			break;
		}
	}
	s.portOps = r.port.portOps() - ops0;
	return s;
}

// The few slowest frames of a run, with what the view reported for them (so a slow frame can be explained, not only counted).
struct Worst {
	struct Entry {
		std::size_t frame = 0;
		double wall = 0;
		FrameReport rep;
		std::uint64_t events = 0;  // events applied by the engine so far
	};
	std::vector<Entry> top;  // sorted, slowest first, at most 3
	void note(std::size_t frame, double wall, const FrameReport& rep, std::uint64_t events) {
		if (top.size() == 3 && wall <= top.back().wall) return;
		top.push_back({frame, wall, rep, events});
		std::sort(top.begin(), top.end(), [](const Entry& a, const Entry& b) { return a.wall > b.wall; });
		if (top.size() > 3) top.pop_back();
	}
	void print() const {
		for (const auto& e : top)
			std::printf("  %-34s %5s        | slow frame #%zu: %.2f ms (engine %.2f, scene %.2f), events so far %llu, ops %zu, backlog %zu, nodes %zu, items %zu, cell quads %zu, zoom %.3f, lod %d\n", "", "", e.frame, e.wall, e.rep.engineMs,
				e.rep.sceneMs, static_cast<unsigned long long>(e.events), e.rep.ops, e.rep.backlog, e.rep.nodes, e.rep.items, e.rep.cellQuads, e.rep.camera.zoom, static_cast<int>(e.rep.lod));
	}
};

void printFrameLine(const char* what, const Series& wall, const Series& eng, const Series& scn, std::size_t frames, std::size_t over16, std::size_t over33) {
	std::printf("  %-34s %5zu frames | frame %s\n", what, frames, wall.str().c_str());
	std::printf("  %-34s %5s        | engine %s\n", "", "", eng.str().c_str());
	std::printf("  %-34s %5s        | scene  %s\n", "", "", scn.str().c_str());
	std::printf("  %-34s %5s        | frames over 16.7 ms: %zu (%.2f %%), over 33 ms: %zu\n", "", "", over16, frames ? 100.0 * static_cast<double>(over16) / static_cast<double>(frames) : 0.0, over33);
}

// ---------------------------------------------------------------- 1. the first picture

void sectionFirstPicture(const char* label, const synthetic::Made& made, Size vp, CameraMode mode, double zoom) {
	auto rig = makeRig(made, vp, mode, zoom);
	const auto s = settle(*rig);
	std::printf("  %-34s %4zu frames to a complete picture (%5.0f ms at 60 fps) | compute %7.2f ms total, worst frame %6.2f ms | port ops %7llu | nodes %6zu (peak %zu), items %zu, cell quads %zu, lod %d%s\n", label,
		s.frames, static_cast<double>(s.frames) * 1000.0 / 60.0, s.totalMs, s.maxMs, static_cast<unsigned long long>(s.portOps), s.last.nodes, s.peakNodes, s.last.items, s.last.cellQuads,
		static_cast<int>(s.last.lod), s.idle ? "" : "  !!! NOT IDLE");
}

// ---------------------------------------------------------------- 2. playing

void sectionPlay(const char* label, const synthetic::Made& made, Size vp, double speed, std::size_t maxFrames) {
	auto rig = makeRig(made, vp, CameraMode::FollowEdits, 1.0);
	settle(*rig);  // the first picture is section 1
	rig->engine->clock().setSpeed(speed);
	rig->engine->clock().play();
	Series wall, eng, scn;
	Worst worst;
	std::size_t over16 = 0, over33 = 0, frames = 0, maxBacklog = 0, maxNodes = 0;
	std::uint64_t ops = 0;
	const std::uint64_t ev0 = rig->engine->stats().eventsApplied;
	const std::uint64_t p0 = rig->port.portOps();
	for (; frames < maxFrames && !rig->engine->clock().atEnd();) {
		double w = 0;
		const FrameReport rep = step(*rig, &w);
		++frames;
		wall.add(w);
		eng.add(rep.engineMs);
		scn.add(rep.sceneMs);
		if (w > 16.7) ++over16;
		if (w > 33.4) ++over33;
		ops += rep.ops;
		maxBacklog = (std::max)(maxBacklog, rep.backlog);
		maxNodes = (std::max)(maxNodes, rep.nodes);
		worst.note(frames, w, rep, rig->engine->stats().eventsApplied - ev0);
	}
	std::printf("  --- %s: speed %gx, viewport %gx%g, %llu events applied, scene ops %llu, port ops %llu, max backlog %zu, max nodes %zu\n", label, speed, vp.w, vp.h,
		static_cast<unsigned long long>(rig->engine->stats().eventsApplied - ev0), static_cast<unsigned long long>(ops), static_cast<unsigned long long>(rig->port.portOps() - p0), maxBacklog, maxNodes);
	printFrameLine("playing", wall, eng, scn, frames, over16, over33);
	worst.print();
}

// ---------------------------------------------------------------- 3. panning

void sectionPan(const char* label, const synthetic::Made& made, Size vp, double zoom, double unitsPerFrame, std::size_t frames, bool diagonal) {
	auto rig = makeRig(made, vp, CameraMode::Free, zoom);
	settle(*rig);
	Series wall, eng, scn;
	Worst worst;
	std::size_t over16 = 0, over33 = 0, maxBacklog = 0, maxNodes = 0;
	const std::uint64_t p0 = rig->port.portOps();
	const Rect box = [&] {
		Rect b = Rect::nothing();
		for (const auto& [rid, o] : rig->engine->state().objects) {
			(void)rid;
			b.include({o.x, o.y, o.x, o.y});
		}
		return b;
	}();
	double dir = 1.0;
	for (std::size_t i = 0; i < frames; ++i) {
		const Camera c = rig->view->camera().camera();
		if (c.center.x > box.x1) dir = -1.0;
		if (c.center.x < box.x0) dir = 1.0;
		rig->view->camera().panBy({dir * unitsPerFrame, diagonal ? dir * unitsPerFrame * 0.5 : 0.0});
		double w = 0;
		const FrameReport rep = step(*rig, &w);
		wall.add(w);
		eng.add(rep.engineMs);
		scn.add(rep.sceneMs);
		if (w > 16.7) ++over16;
		if (w > 33.4) ++over33;
		maxBacklog = (std::max)(maxBacklog, rep.backlog);
		maxNodes = (std::max)(maxNodes, rep.nodes);
		worst.note(i, w, rep, 0);
	}
	const auto s = settle(*rig);
	std::printf("  --- %s: zoom %g, %g units/frame (%.0f screens/s), viewport %gx%g, port ops %llu, max backlog %zu, max nodes %zu; after the last move: %zu frames to idle\n", label, zoom, unitsPerFrame,
		unitsPerFrame * 62.5 * zoom / vp.w, vp.w, vp.h, static_cast<unsigned long long>(rig->port.portOps() - p0), maxBacklog, maxNodes, s.frames);
	printFrameLine("panning", wall, eng, scn, frames, over16, over33);
	worst.print();
}

// ---------------------------------------------------------------- 4. the select-all spike

// The recording time of the first event that changes more than half of the level (found with the engine alone).
std::uint64_t findSpike(const synthetic::Made& made, std::size_t objects) {
	auto engine = openEngine(made);
	engine->clock().setSpeed(64.0);
	engine->clock().play();
	for (std::size_t i = 0; i < 200000 && !engine->clock().atEnd(); ++i) {
		must(engine->tick(16), "tick");
		const auto cs = engine->takeChanges();
		if (cs.changed.size() > objects / 2) return engine->position().recording;
	}
	return 0;
}

void sectionSpike(const char* label, const synthetic::Made& made, Size vp, CameraMode mode, double zoom, std::uint64_t spikeRt) {
	auto rig = makeRig(made, vp, mode, zoom);
	settle(*rig);
	must(rig->view->seekRecording(spikeRt > 3000 ? spikeRt - 3000 : 0), "seek");
	settle(*rig);
	rig->engine->clock().setSpeed(1.0);
	rig->engine->clock().play();
	std::size_t frame = 0;
	double spikeEngine = 0, spikeWall = 0;
	Series after;  // frame times from the spike frame on, until idle
	std::size_t framesAfter = 0, afterMaxBacklog = 0, afterMaxOps = 0, nodesAfter = 0;
	bool spiked = false, drained = false;
	std::uint64_t portOpsAtSpike = 0;
	for (; frame < 600 && !drained; ++frame) {
		double w = 0;
		const std::uint64_t p0 = rig->port.portOps();
		const FrameReport rep = step(*rig, &w);
		if (!spiked && rep.engineMs > 3.0) {  // (the ordinary events cost far less than this)
			spiked = true;
			spikeEngine = rep.engineMs;
			spikeWall = w;
		}
		if (spiked) {
			after.add(w);
			++framesAfter;
			afterMaxBacklog = (std::max)(afterMaxBacklog, rep.backlog);
			afterMaxOps = (std::max)(afterMaxOps, rep.ops);
			portOpsAtSpike += rig->port.portOps() - p0;
			nodesAfter = rep.nodes;
			if (rep.idle) drained = true;
		}
	}
	if (!spiked) {
		std::printf("  %-34s !!! the spike was not reached\n", label);
		return;
	}
	std::printf("  %-34s engine tick %6.2f ms (frame %6.2f ms) | then %3zu frames to idle, sum %7.2f ms, worst %6.2f ms, max ops/frame %zu, max backlog %zu, port ops %llu, nodes %zu%s\n", label, spikeEngine, spikeWall,
		framesAfter, after.sum(), after.max(), afterMaxOps, afterMaxBacklog, static_cast<unsigned long long>(portOpsAtSpike), nodesAfter, drained ? "" : "  !!! NOT IDLE");
}

// ---------------------------------------------------------------- 5. seeks

void sectionSeeks(const char* label, const synthetic::Made& made, Size vp, CameraMode mode, double zoom, std::size_t n, std::uint64_t seed) {
	auto rig = makeRig(made, vp, mode, zoom);
	settle(*rig);
	Series seekMs, framesToIdle, picture, worst;
	std::uint64_t s = seed;
	auto rnd = [&] {
		s = s * 6364136223846793005ull + 1442695040888963407ull;
		return static_cast<double>(s >> 11) / 9007199254740992.0;
	};
	std::size_t notIdle = 0;
	for (std::size_t i = 0; i < n; ++i) {
		const double f = rnd();
		const double t0 = nowMs();
		must(rig->view->seekFraction(f), "seek");
		const double sk = nowMs() - t0;
		const auto st = settle(*rig);
		if (!st.idle) ++notIdle;
		seekMs.add(sk);
		framesToIdle.add(static_cast<double>(st.frames));
		picture.add(sk + st.totalMs);
		worst.add(st.maxMs);
	}
	std::printf("  %-34s %3zu seeks | seek call %s\n", label, n, seekMs.str().c_str());
	std::printf("  %-34s          | frames to a complete picture: mean %.1f, p95 %.0f, max %.0f; worst single frame after the seek: p95 %.2f ms, max %.2f ms%s\n", "", framesToIdle.mean(), framesToIdle.pct(0.95), framesToIdle.max(),
		worst.pct(0.95), worst.max(), notIdle ? "  !!! SOME NOT IDLE" : "");
	std::printf("  %-34s          | seek call + compute of those frames: %s\n", "", picture.str().c_str());
}

// ---------------------------------------------------------------- 6. a paused replay, 7. memory

void sectionPaused(const synthetic::Made& made) {
	auto rig = makeRig(made, {480, 270}, CameraMode::Free, 1.0);
	settle(*rig);
	rig->engine->clock().pause();
	Series wall;
	std::uint64_t p0 = rig->port.portOps();
	for (int i = 0; i < 2000; ++i) {
		double w = 0;
		step(*rig, &w);
		wall.add(w);
	}
	std::printf("  paused, nothing moving, 50,000 objects in the level: 2000 frames, port ops %llu | frame %s\n", static_cast<unsigned long long>(rig->port.portOps() - p0), wall.str().c_str());
}

#if defined(__GLIBC__) && defined(__GLIBC_PREREQ)
#if __GLIBC_PREREQ(2, 33)
#define LTL_HAVE_MALLINFO2 1
#endif
#endif

} // namespace

int main(int argc, char** argv) {
	bool quick = false;
	for (int i = 1; i < argc; ++i)
		if (!std::strcmp(argv[i], "--quick")) quick = true;
	const std::size_t N = 50000;
	std::printf("replay view benchmark (%s): %zu objects, scene budget %.1f ms per frame, frames of %.0f simulated ms\n\n", quick ? "quick" : "full", N, SceneConfig{}.frameBudgetMs, kFrameMs);

	std::printf("== recordings ==\n");
	synthetic::Spec strip;
	strip.objects = N;
	strip.events = quick ? 1500 : 3000;
	strip.keyframeEvery = 1000;
	strip.seed = 21;
	strip.selectAllMoves = false;
	strip.pastes = true;
	const synthetic::Made stripMade = generate(strip, "strip, ordinary edits");

	synthetic::Spec block = strip;
	block.rows = 200;
	block.seed = 22;
	const synthetic::Made blockMade = generate(block, "block, ordinary edits");

	synthetic::Spec spike = strip;
	spike.seed = 23;
	spike.selectAllAt = quick ? 700 : 1500;
	const synthetic::Made spikeMade = generate(spike, "strip, one select-all move");
	synthetic::Spec spikeB = block;
	spikeB.seed = 24;
	spikeB.selectAllAt = quick ? 700 : 1500;
	const synthetic::Made spikeBlockMade = generate(spikeB, "block, one select-all move");

	synthetic::Spec seekSpec = strip;
	seekSpec.seed = 25;
	seekSpec.events = quick ? 3000 : 6000;
	seekSpec.keyframeEvery = 2000;  // the recorder's interval
	seekSpec.selectAllMoves = true;
	const synthetic::Made seekMade = generate(seekSpec, "strip, 2000-event keyframes, select-alls by chance");
	synthetic::Spec seekBlockSpec = seekSpec;
	seekBlockSpec.rows = 200;
	seekBlockSpec.seed = 26;
	const synthetic::Made seekBlockMade = generate(seekBlockSpec, "block, 2000-event keyframes, select-alls by chance");

	// GD's window is about 569 x 320 POINTS whatever the screen's resolution (the view works in points), so a picture-in-picture
	// of half the window is 284 x 160, the whole window 569 x 320; `huge` is twice the window, a stress case, not a real size.
	const Size pip{284, 160}, window{569, 320}, huge{1138, 640};

	std::printf("\n== 1. the first picture (frames until the scene is idle after the recording is opened) ==\n");
	sectionFirstPicture("strip, PiP, whole level (cells)", stripMade, pip, CameraMode::FitLevel, 1.0);
	sectionFirstPicture("strip, PiP, zoom 0.15 (boxes)", stripMade, pip, CameraMode::Free, 0.15);
	sectionFirstPicture("strip, PiP, zoom 1.0 (sprites)", stripMade, pip, CameraMode::Free, 1.0);
	sectionFirstPicture("strip, window, zoom 0.25", stripMade, window, CameraMode::Free, 0.25);
	sectionFirstPicture("block, PiP, whole level (cells)", blockMade, pip, CameraMode::FitLevel, 1.0);
	sectionFirstPicture("block, PiP, zoom 0.15 (boxes)", blockMade, pip, CameraMode::Free, 0.15);
	sectionFirstPicture("block, PiP, zoom 1.0 (sprites)", blockMade, pip, CameraMode::Free, 1.0);
	sectionFirstPicture("block, window, zoom 0.25 (sprites)", blockMade, window, CameraMode::Free, 0.25);
	sectionFirstPicture("block, window, zoom 0.12 (boxes, cap)", blockMade, window, CameraMode::Free, 0.12);
	sectionFirstPicture("block, window, zoom 0.075 (cap)", blockMade, window, CameraMode::Free, 0.075);
	sectionFirstPicture("block, STRESS 2x window, zoom 0.12", blockMade, huge, CameraMode::Free, 0.12);

	std::printf("\n== 2. playing (camera follows the edits; ordinary edits, no select-all) ==\n");
	const std::size_t playFrames = quick ? 1500 : 3000;
	sectionPlay("strip, PiP", stripMade, pip, 1.0, playFrames);
	sectionPlay("strip, PiP", stripMade, pip, 16.0, playFrames);
	sectionPlay("strip, PiP", stripMade, pip, 64.0, playFrames);
	sectionPlay("strip, window", stripMade, window, 16.0, playFrames);
	sectionPlay("block, PiP", blockMade, pip, 16.0, playFrames);
	sectionPlay("block, window", blockMade, window, 16.0, playFrames);
	sectionPlay("block, window", blockMade, window, 64.0, playFrames);

	std::printf("\n== 3. panning a free camera over the level ==\n");
	sectionPan("strip, PiP, smooth", stripMade, pip, 1.0, 40.0, quick ? 600 : 1500, false);
	sectionPan("strip, PiP, fast", stripMade, pip, 1.0, 400.0, quick ? 300 : 600, false);
	sectionPan("strip, window, zoomed out", stripMade, window, 0.25, 160.0, quick ? 300 : 600, false);
	sectionPan("block, window, zoom 0.25 (sprites)", blockMade, window, 0.25, 40.0, quick ? 300 : 800, true);
	sectionPan("block, window, zoom 0.12 (boxes, cap)", blockMade, window, 0.12, 40.0, quick ? 300 : 800, true);
	sectionPan("block, STRESS 2x window, zoom 0.12", blockMade, huge, 0.12, 40.0, quick ? 300 : 800, true);

	std::printf("\n== 4. one event that moves every object (select all, move), played at 1x ==\n");
	{
		const std::uint64_t rt = findSpike(spikeMade, N);
		std::printf("  (strip: the spike is at recording time %llu ms)\n", static_cast<unsigned long long>(rt));
		sectionSpike("strip, PiP, whole level (cells)", spikeMade, pip, CameraMode::FitLevel, 1.0, rt);
		sectionSpike("strip, PiP, zoom 0.15 (boxes)", spikeMade, pip, CameraMode::Free, 0.15, rt);
		sectionSpike("strip, PiP, zoom 1.0 (sprites)", spikeMade, pip, CameraMode::Free, 1.0, rt);
		const std::uint64_t rtB = findSpike(spikeBlockMade, N);
		std::printf("  (block: the spike is at recording time %llu ms)\n", static_cast<unsigned long long>(rtB));
		sectionSpike("block, PiP, whole level (cells)", spikeBlockMade, pip, CameraMode::FitLevel, 1.0, rtB);
		sectionSpike("block, window, zoom 0.25 (sprites)", spikeBlockMade, window, CameraMode::Free, 0.25, rtB);
		sectionSpike("block, window, zoom 0.12 (cap)", spikeBlockMade, window, CameraMode::Free, 0.12, rtB);
	}

	std::printf("\n== 5. seeking (the scrubber: random positions, each followed by frames until the picture is complete) ==\n");
	const std::size_t seeks = quick ? 40 : 100;
	sectionSeeks("strip, PiP, whole level (cells)", seekMade, pip, CameraMode::FitLevel, 1.0, seeks, 1);
	sectionSeeks("strip, PiP, zoom 0.15 (boxes)", seekMade, pip, CameraMode::Free, 0.15, seeks, 2);
	sectionSeeks("strip, PiP, follows edits", seekMade, pip, CameraMode::FollowEdits, 1.0, seeks, 3);
	sectionSeeks("block, window, zoom 0.12 (cap)", seekBlockMade, window, CameraMode::Free, 0.12, seeks, 4);

	std::printf("\n== 6. a paused replay ==\n");
	sectionPaused(stripMade);

	std::printf("\n== 7. memory (this process's heap, not the game's) ==\n");
	std::printf("  sizeof(Item) = %zu bytes (the view's record of one object; 50,000 of them = %.1f MB), sizeof(ObjectVisual) = %zu bytes\n", sizeof(Item), static_cast<double>(sizeof(Item) * N) / 1048576.0, sizeof(ObjectVisual));
#ifdef LTL_HAVE_MALLINFO2
	{
		const std::size_t before = mallinfo2().uordblks;
		auto engine = openEngine(stripMade);
		const std::size_t afterEngine = mallinfo2().uordblks;
		CountingPort port;
		BlockMetrics metrics;
		ViewConfig cfg;
		cfg.camera.mode = CameraMode::Free;
		ReplayView view(*engine, port, metrics, cfg, [] { return nowMs(); });
		view.camera().setCamera(Camera{levelCenter(engine->state()), 1.0});
		double sim = 0;
		for (int i = 0; i < 4000; ++i) {
			const auto rep = view.frame({kFrameMs, sim, Size{480, 270}});
			sim += kFrameMs;
			if (rep.idle) break;
		}
		const std::size_t after = mallinfo2().uordblks;
		std::printf("  50,000-object strip at zoom 1.0: the engine (timeline + the level's state + its keyframe cache) %.1f MB; the view (%zu items, %zu nodes, the port's table) %.1f MB\n",
			static_cast<double>(afterEngine - before) / 1048576.0, view.scene().itemCount(), view.scene().nodeCount(), static_cast<double>(after - afterEngine) / 1048576.0);
		view.releaseAll();
	}
#else
	std::printf("  (no mallinfo2 on this C library: heap growth not measured)\n");
#endif
	std::printf("\ndone.\n");
	return 0;
}
