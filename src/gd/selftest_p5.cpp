// Phase 5 self-test: what do 50,000 objects cost in the real game? Everything the pure tests and tests/bench/bench_view.cpp say
// is about the view's LOGIC (a counting port that draws nothing); this plays the same synthetic recordings through the real
// ReplayLayer, with real sprites, on the running scene, and measures the frame interval and the layer's own cost, GPU included
// (the layer's visit() ends with glFinish() while it is profiled). The editor keeps running underneath: scenario 0 measures
// the editor alone, so the difference is the layer's share.
//
// Nothing here reads or writes level data. The recordings are generated in memory on a worker thread (no disk I/O); the only
// file written is the CSV, on a background thread.
#include "gd/selftest_p5.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "core/frame_stats.hpp"
#include "core/gdtl/io.hpp"
#include "core/replay/engine.hpp"
#include "core/view/synthetic.hpp"
#include "core/view/view.hpp"
#include "gd/guard.hpp"
#include "gd/replay_layer.hpp"

using namespace geode::prelude;

namespace {

using Clock = std::chrono::steady_clock;
namespace syn = ltl::view::synthetic;

constexpr std::size_t kObjects = 50000;
constexpr int kBaselineFrames = 120;
constexpr double kPanStep = 40.0;  // level units per frame

// ------------------------------------------------------------------------------------------------ the recordings (worker thread)

struct Built {
	std::unique_ptr<ltl::replay::ReplayEngine> strip;  // 7 objects per column: a long level
	std::unique_ptr<ltl::replay::ReplayEngine> block;  // 200 per column: every 30 x 30 square filled
	std::uint64_t spikeRt = 0;                          // recording time of the strip's select-all move
	double ms = 0;
	std::string error;
};

std::unique_ptr<ltl::replay::ReplayEngine> openEngine(syn::Made const& made, std::string& error) {
	auto reader = ltl::gdtl::Reader::open(std::make_unique<ltl::gdtl::MemoryFile>(made.file));
	if (!reader) {
		error = reader.error().message;
		return nullptr;
	}
	auto engine = ltl::replay::ReplayEngine::createFromFile(std::make_shared<const ltl::gdtl::Reader>(std::move(*reader)));
	if (!engine) {
		error = engine.error().message;
		return nullptr;
	}
	return std::move(*engine);
}

// The recording time of the first event that changes more than half of the level (found with a scratch engine).
std::uint64_t findSpike(syn::Made const& made, std::string& error) {
	auto engine = openEngine(made, error);
	if (!engine) return 0;
	engine->clock().setSpeed(64.0);
	engine->clock().play();
	for (std::size_t i = 0; i < 200000 && !engine->clock().atEnd(); ++i) {
		if (auto r = engine->tick(16); !r) {
			error = r.error().message;
			return 0;
		}
		auto const changes = engine->takeChanges();
		if (changes.changed.size() > kObjects / 2) return engine->position().recording;
	}
	error = "the select-all event was not found in the synthetic recording";
	return 0;
}

Built build() {
	Built b;
	auto const t0 = Clock::now();
	try {
		syn::Spec strip;
		strip.objects = kObjects;
		strip.events = 3000;
		strip.keyframeEvery = 1000;
		strip.seed = 21;
		strip.selectAllMoves = false;
		strip.selectAllAt = 1500;
		auto stripMade = syn::generate(strip);
		if (!stripMade) {
			b.error = stripMade.error().message;
			return b;
		}
		syn::Spec block = strip;
		block.rows = 200;
		block.seed = 22;
		block.selectAllAt = 0;
		auto blockMade = syn::generate(block);
		if (!blockMade) {
			b.error = blockMade.error().message;
			return b;
		}
		b.strip = openEngine(*stripMade, b.error);
		if (!b.strip) return b;
		b.block = openEngine(*blockMade, b.error);
		if (!b.block) return b;
		b.spikeRt = findSpike(*stripMade, b.error);
		if (b.spikeRt == 0) return b;
	} catch (std::exception const& e) {
		b.error = e.what();
	}
	b.ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
	return b;
}

// A seek that fails is logged and the scenario goes on (the replay stays where it was).
void checked(ltl::Result<void> r, char const* what) {
	if (!r) log::warn("[LTL][P5] {} failed: {}", what, r.error().message);
}

ltl::view::Vec2 levelCenter(ltl::gdtl::State const& state) {
	ltl::view::Rect box = ltl::view::Rect::nothing();
	for (auto const& [rid, o] : state.objects) {
		(void)rid;
		box.include({o.x, o.y, o.x, o.y});
	}
	return box.isEmpty() ? ltl::view::Vec2{} : box.center();
}

// ------------------------------------------------------------------------------------------------ the runner

class SelfTest : public CCNode {
public:
	static SelfTest* create() {
		auto* ret = new (std::nothrow) SelfTest();
		if (ret && ret->init() && ret->setup()) {
			ret->autorelease();
			return ret;
		}
		delete ret;
		return nullptr;
	}

	void onExit() override {
		if (m_phase != Phase::Finished && !m_aborted) {
			m_aborted = true;
			log::warn("[LTL][P5] self-test interrupted (scene closed) in scenario {}/{}", m_index + 1, m_scenarios.size());
		}
		CCNode::onExit();
	}

	void update(float dt) override {
		ltl::gd::guarded("SelfTest::update", [&] {
			if (m_phase == Phase::Finished || m_aborted) return;
			if (m_phase == Phase::Building) {
				if (m_future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
				onBuilt();
				return;
			}
			if (layerFailed()) return;
			sample(dt);
			stepScenario();
		});
	}

private:
	enum class Phase { Building, Running, Finished };

	struct Scenario {
		std::string name;
		int maxFrames = 0;
		bool untilIdle = false;  // ends 3 frames after the picture is complete, or at maxFrames
		bool block = false;      // runs on the block recording's layer (the whole window), else the strip's (half the window)
		std::function<void(SelfTest&)> begin;
		std::function<void(SelfTest&, int)> step;
	};

	bool setup() {
		m_win = CCDirector::sharedDirector()->getWinSize();
		m_future = std::async(std::launch::async, build);
		defineScenarios();
		this->scheduleUpdate();
		return true;
	}

	bool layerFailed() {
		if (m_layer && m_layer->failed()) {
			log::error("[LTL][P5] the replay layer failed (see the lines above); self-test stopped");
			m_aborted = true;
			finish();
			return true;
		}
		return false;
	}

	// ---- the scenarios

	void defineScenarios() {
		auto add = [&](std::string name, int frames, bool untilIdle, bool block, std::function<void(SelfTest&)> begin, std::function<void(SelfTest&, int)> step = {}) {
			m_scenarios.push_back({std::move(name), frames, untilIdle, block, std::move(begin), std::move(step)});
		};
		using ltl::view::CameraMode;
		// 0: the editor alone
		add("baseline-editor-only", kBaselineFrames, false, false, [](SelfTest&) {});
		// the strip recording, a picture of half the window
		add("strip-fit-level(cells)", 600, true, false, [](SelfTest& t) { t.m_layer->view().camera().setMode(CameraMode::FitLevel); });
		add("strip-zoom0.15(boxes)", 600, true, false, [](SelfTest& t) { t.freeCamera(0.15); });
		add("strip-zoom0.5(sprites)", 600, true, false, [](SelfTest& t) { t.freeCamera(0.5); });
		add("strip-pan-zoom0.5", 300, false, false, [](SelfTest& t) { t.freeCamera(0.5); t.m_panDir = 1.0; }, [](SelfTest& t, int) { t.pan(false); });
		add("strip-play-16x-follow-edits", 600, false, false,
			[](SelfTest& t) {
				t.m_layer->view().camera().setMode(CameraMode::FollowEdits);
				t.play(0.0, 16.0);
			});
		add("strip-select-all-at-1x", 360, false, false,
			[](SelfTest& t) {
				t.freeCamera(0.15);
				checked(t.m_layer->view().seekRecording(t.m_spikeRt > 3000 ? t.m_spikeRt - 3000 : 0), "seek");
				t.m_layer->engine().clock().setSpeed(1.0);
				t.m_layer->engine().clock().play();
			});
		add("strip-20-seeks(30 frames each)", 600, false, false,
			[](SelfTest& t) {
				t.freeCamera(0.15);
				t.m_layer->engine().clock().pause();
			},
			[](SelfTest& t, int frame) {
				if (frame % 30 == 0) checked(t.m_layer->view().seekFraction(t.nextRandom()), "seek");
			});
		// the block recording, the whole window
		add("block-zoom0.25(sprites)", 900, true, true, [](SelfTest& t) { t.freeCamera(0.25); });
		add("block-zoom0.12(boxes,cap)", 900, true, true, [](SelfTest& t) { t.freeCamera(0.12); });
		add("block-pan-zoom0.25", 300, false, true, [](SelfTest& t) { t.freeCamera(0.25); t.m_panDir = 1.0; }, [](SelfTest& t, int) { t.pan(true); });
		add("block-pan-zoom0.12(cap)", 300, false, true, [](SelfTest& t) { t.freeCamera(0.12); t.m_panDir = 1.0; }, [](SelfTest& t, int) { t.pan(true); });
	}

	void freeCamera(double zoom) {
		m_layer->engine().clock().pause();
		m_layer->view().camera().setCamera(ltl::view::Camera{m_center, zoom});
	}
	void play(double fraction, double speed) {
		checked(m_layer->view().seekFraction(fraction), "seek");
		m_layer->engine().clock().setSpeed(speed);
		m_layer->engine().clock().play();
	}
	void pan(bool diagonal) {
		ltl::view::Camera const c = m_layer->view().camera().camera();
		if (c.center.x > m_center.x + m_halfExtent) m_panDir = -1.0;
		if (c.center.x < m_center.x - m_halfExtent) m_panDir = 1.0;
		m_layer->view().camera().panBy({m_panDir * kPanStep, diagonal ? m_panDir * kPanStep * 0.5 : 0.0});
	}
	double nextRandom() {
		m_rng = m_rng * 6364136223846793005ull + 1442695040888963407ull;
		return static_cast<double>(m_rng >> 11) / 9007199254740992.0;
	}

	// ---- running

	void onBuilt() {
		Built built = m_future.get();
		if (!built.error.empty() || !built.strip || !built.block) {
			log::error("[LTL][P5] could not build the synthetic recordings: {}", built.error);
			m_aborted = true;
			finish();
			return;
		}
		m_built = std::move(built);
		m_spikeRt = m_built.spikeRt;
		log::info("[LTL][P5] synthetic recordings ready in {:.0f} ms (built off the main thread): {} objects each; window {:.0f} x {:.0f} points", m_built.ms, kObjects, m_win.width, m_win.height);
		log::info("[LTL][P5] columns: frame dt = the game's frame interval | logic = the layer's engine + scene + sprite work | visit = the layer's draw with glFinish (GPU included) | all in ms: mean/p95/max");
		m_phase = Phase::Running;
		beginScenario();
	}

	// The layer for the scenario: one for the strip (half the window, top left), one for the block (the window), made on demand.
	bool ensureLayer(bool block) {
		if (m_layer && m_layerIsBlock == block) return true;
		if (m_layer) {
			m_layer->removeFromParentAndCleanup(true);
			m_layer = nullptr;
		}
		auto scene = CCDirector::sharedDirector()->getRunningScene();
		auto engine = block ? std::move(m_built.block) : std::move(m_built.strip);
		if (!scene || !engine) return false;
		CCSize const size = block ? m_win : CCSize(m_win.width * 0.5f, m_win.height * 0.5f);
		m_center = levelCenter(engine->state());
		m_halfExtent = block ? 3000.0 : 100000.0;  // the layouts are about 7,500 x 6,000 and 210,000 units wide
		m_layer = ltl::gd::ReplayLayer::create(std::move(engine), size, ltl::view::ViewConfig{});
		if (!m_layer) return false;
		m_layer->setProfileVisit(true);
		m_layer->setPosition(block ? CCPoint(0.f, 0.f) : CCPoint(8.f, m_win.height - size.height - 8.f));
		scene->addChild(m_layer, 99998);
		m_layerIsBlock = block;
		return true;
	}

	void beginScenario() {
		Scenario& sc = m_scenarios[m_index];
		m_dt.clear();
		m_logic.clear();
		m_visit.clear();
		m_frame = 0;
		m_idleAt = -1;
		m_peakNodes = 0;
		m_peakOwned = 0;
		m_ops = 0;
		if (m_index > 0 && !ensureLayer(sc.block)) {
			log::error("[LTL][P5] could not open the replay layer (no usable sprite frame, or no running scene); self-test stopped");
			m_aborted = true;
			finish();
			return;
		}
		if (sc.begin) sc.begin(*this);
	}

	void sample(float dt) {
		m_dt.add(static_cast<double>(dt) * 1000.0);
		if (!m_layer || m_index == 0) return;
		auto const& r = m_layer->lastReport();
		m_logic.add(m_layer->lastFrameMs());
		m_visit.add(m_layer->lastVisitMs());
		m_peakNodes = std::max(m_peakNodes, r.nodes);
		m_peakOwned = std::max(m_peakOwned, m_layer->spritesOwned());
		m_ops += r.ops;
		if (m_frame >= 2 && r.idle && m_idleAt < 0) m_idleAt = m_frame;  // (the first reports are the previous scenario's)
	}

	void stepScenario() {
		Scenario& sc = m_scenarios[m_index];
		if (sc.step && m_layer) sc.step(*this, m_frame);
		++m_frame;
		bool done = m_frame >= sc.maxFrames;
		if (sc.untilIdle && m_idleAt >= 0 && m_frame >= m_idleAt + 3) done = true;
		if (done) endScenario();
	}

	static std::string trio(ltl::Summary const& s) {
		char b[64];
		std::snprintf(b, sizeof b, "%.2f/%.2f/%.2f", s.mean, s.p95, s.max);
		return b;
	}

	void endScenario() {
		Scenario const& sc = m_scenarios[m_index];
		Row row;
		row.name = sc.name;
		row.frames = m_frame;
		row.dt = m_dt.summarize();
		row.logic = m_logic.summarize();
		row.visit = m_visit.summarize();
		row.peakNodes = m_peakNodes;
		row.owned = m_peakOwned;
		row.ops = m_ops;
		row.idleAt = m_idleAt;
		log::info("[LTL][P5] {:<34} {:>3}f | dt {} | logic {} | visit {} | nodes peak {}, sprites owned {} | scene ops {} | picture complete after {} frames", row.name, row.frames, trio(row.dt), trio(row.logic), trio(row.visit),
			row.peakNodes, row.owned, row.ops, row.idleAt);
		m_rows.push_back(std::move(row));
		if (++m_index >= m_scenarios.size()) {
			finish();
			return;
		}
		beginScenario();
	}

	struct Row {
		std::string name;
		int frames = 0;
		ltl::Summary dt, logic, visit;
		std::size_t peakNodes = 0, owned = 0;
		std::uint64_t ops = 0;
		int idleAt = -1;
	};

	void finish() {
		m_phase = Phase::Finished;
		if (!m_rows.empty()) {
			std::string csv = "scenario,frames,dt_mean_ms,dt_p95_ms,dt_max_ms,logic_mean_ms,logic_p95_ms,logic_max_ms,visit_mean_ms,visit_p95_ms,visit_max_ms,peak_nodes,sprites_owned,scene_ops,idle_after_frames\n";
			char line[512];
			for (Row const& r : m_rows) {
				std::snprintf(line, sizeof line, "%s,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%zu,%zu,%llu,%d\n", r.name.c_str(), r.frames, r.dt.mean, r.dt.p95, r.dt.max, r.logic.mean, r.logic.p95, r.logic.max, r.visit.mean,
					r.visit.p95, r.visit.max, r.peakNodes, r.owned, static_cast<unsigned long long>(r.ops), r.idleAt);
				csv += line;
			}
			// Geode 6: getSaveDir() is an asp::fs::Path; its native() is what std::filesystem wants (wide on Windows)
			std::filesystem::path const path = std::filesystem::path(Mod::get()->getSaveDir().native()) / "p5_selftest.csv";
			std::thread([path, csv = std::move(csv)] {  // disk I/O off the main thread
				std::ofstream f(path, std::ios::binary);
				f << csv;
			}).detach();
			log::info("[LTL][P5] self-test {}; CSV -> {}", m_aborted ? "stopped early" : "finished", path.string());
		} else {
			log::info("[LTL][P5] self-test {}", m_aborted ? "stopped early" : "finished");
		}
		if (m_layer) {
			m_layer->removeFromParentAndCleanup(true);
			m_layer = nullptr;
		}
		this->retain();  // stay alive until the end of this frame's update
		this->removeFromParentAndCleanup(true);
		this->autorelease();
	}

	Phase m_phase = Phase::Building;
	bool m_aborted = false;
	std::future<Built> m_future;
	Built m_built;
	std::uint64_t m_spikeRt = 0;
	CCSize m_win;
	ltl::gd::ReplayLayer* m_layer = nullptr;  // a child of the running scene (a sibling of the editor)
	bool m_layerIsBlock = false;
	ltl::view::Vec2 m_center;
	double m_halfExtent = 1.0;
	double m_panDir = 1.0;
	std::uint64_t m_rng = 0x9E3779B97F4A7C15ull;

	std::vector<Scenario> m_scenarios;
	std::size_t m_index = 0;
	int m_frame = 0;
	int m_idleAt = -1;
	ltl::SampleSet m_dt, m_logic, m_visit;
	std::size_t m_peakNodes = 0, m_peakOwned = 0;
	std::uint64_t m_ops = 0;
	std::vector<Row> m_rows;
};

} // namespace

namespace ltl::gd {

void startReplaySelfTest() {
	guarded("startReplaySelfTest", [] {
		auto scene = CCDirector::sharedDirector()->getRunningScene();
		if (!scene) {
			log::error("[LTL][P5] no running scene; self-test not started");
			return;
		}
		Mod::get()->setSettingValue<bool>("p5-selftest", false);  // one-shot, even if we crash later
		if (auto runner = SelfTest::create()) {
			scene->addChild(runner, 99999);
			log::info("[LTL][P5] self-test started: building two synthetic 50,000-object recordings off the main thread, then about a minute of scenarios");
		}
	});
}

} // namespace ltl::gd
