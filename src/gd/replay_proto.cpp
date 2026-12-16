// Phase 0 replay-layer prototype: measures what it costs to draw N hand-built objects in a
// layer that is a sibling of the editor (never a child of the editor's object layer).
//   Option A: real GD object sprites (frames from ObjectToolbox::intKeyToFrame), batched per texture.
//             detailLayers=2 adds a second sprite per object to mimic base+detail layers.
//   Option C: simplified boxes = one tinted frame reused for every object.
//   Option B (hidden second LevelEditorLayer) is deliberately NOT prototyped: constructing a
//   second LevelEditorLayer re-runs init paths that touch global editor state; see README.
#include "gd/replay_proto.hpp"
#include "gd/guard.hpp"
#include "core/benchmark_plan.hpp"
#include "core/frame_stats.hpp"

#include <Geode/Geode.hpp>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#define LTL_GPU_SYNC 1  // glFinish() after the layer's visit() so GPU work is inside the timing

using namespace geode::prelude;

namespace {

using Clock = std::chrono::steady_clock;
double msSince(Clock::time_point t0) {
	return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

constexpr int kSettleFrames = 3;
constexpr int kWarmFrames = 30;
constexpr int kMeasureFrames = 180;
constexpr int kBuildChunkSprites = 4000;  // build in slices so the editor does not freeze

class ProtoLayer : public CCLayer {
public:
	double m_lastVisitMs = 0;
	int m_sprites = 0;
	std::unordered_map<CCTexture2D*, CCSpriteBatchNode*> m_batches;

	static ProtoLayer* create() {
		auto ret = new ProtoLayer();
		if (ret->init()) { ret->autorelease(); return ret; }
		delete ret;
		return nullptr;
	}

	void addSprite(CCSpriteFrame* frame, CCPoint pos, ccColor3B color) {
		auto tex = frame->getTexture();
		auto& batch = m_batches[tex];
		if (!batch) {
			batch = CCSpriteBatchNode::createWithTexture(tex, 1000);
			this->addChild(batch);
		}
		auto spr = CCSprite::createWithSpriteFrame(frame);
		spr->setPosition(pos);
		spr->setColor(color);
		batch->addChild(spr);
		++m_sprites;
	}

	void visit() override {
		auto t0 = Clock::now();
		CCLayer::visit();
#if LTL_GPU_SYNC
		glFinish();
#endif
		m_lastVisitMs = msSince(t0);
	}
};

class BenchRunner : public CCNode {
	enum class Phase { Settle, Build, Warm, Measure, Finished };

	std::vector<ltl::Scenario> m_plan;
	std::size_t m_idx = 0;
	Phase m_phase = Phase::Settle;
	int m_phaseFrames = 0;

	ProtoLayer* m_layer = nullptr;
	CCLabelBMFont* m_label = nullptr;
	std::vector<CCSpriteFrame*> m_frames;
	std::mt19937 m_rng{12345};  // fixed seed: identical layouts between runs

	int m_objectsBuilt = 0;
	double m_buildMs = 0;
	ltl::SampleSet m_frameMs, m_visitMs;
	std::vector<ltl::ResultRow> m_results;
	bool m_aborted = false;

public:
	static BenchRunner* create() {
		auto ret = new BenchRunner();
		if (ret->init() && ret->setup()) { ret->autorelease(); return ret; }
		delete ret;
		return nullptr;
	}

	bool setup() {
		auto tb = ObjectToolbox::sharedState();
		auto cache = CCSpriteFrameCache::sharedSpriteFrameCache();
		if (!tb || !cache) return false;
		for (int key : {1, 2, 3, 4, 5, 6, 7, 8, 9, 39, 40, 103}) {
			char const* name = tb->intKeyToFrame(key);
			if (!name || !*name) continue;
			auto frame = cache->spriteFrameByName(name);
			if (!frame) continue;
			m_frames.push_back(frame);
			log::info("[LTL][P0] frame pool: key {} -> {}", key, name);
		}
		if (m_frames.empty()) {
			log::error("[LTL][P0] no usable object frames resolved; benchmark aborted");
			return false;
		}
		m_plan = ltl::buildPlan({1000, 5000, 10000, 25000, 50000});

		m_label = CCLabelBMFont::create("P0 benchmark", "bigFont.fnt");
		auto win = CCDirector::sharedDirector()->getWinSize();
		m_label->setAnchorPoint({0.f, 1.f});
		m_label->setPosition({8.f, win.height - 8.f});
		m_label->setScale(0.35f);
		this->addChild(m_label, 10);

		beginScenario();
		this->scheduleUpdate();
		return true;
	}

	void onExit() override {
		if (m_phase != Phase::Finished && !m_aborted) {
			m_aborted = true;
			log::warn("[LTL][P0] benchmark interrupted (scene closed) at scenario {}/{}", m_idx, m_plan.size());
		}
		CCNode::onExit();
	}

	void beginScenario() {
		m_phase = Phase::Settle;
		m_phaseFrames = 0;
		m_objectsBuilt = 0;
		m_buildMs = 0;
		m_frameMs.clear();
		m_visitMs.clear();
		m_frameMs.reserve(kMeasureFrames);
		m_visitMs.reserve(kMeasureFrames);
	}

	void startBuild() {
		auto const& sc = m_plan[m_idx];
		if (sc.mode != ltl::Mode::Baseline) {
			m_layer = ProtoLayer::create();
			if (m_layer) this->getParent()->addChild(m_layer, 99998);  // sibling of the editor, on top
		}
		m_phase = Phase::Build;
		m_phaseFrames = 0;
	}

	void buildSlice() {
		auto const& sc = m_plan[m_idx];
		if (!m_layer || m_objectsBuilt >= sc.objects) { m_phase = Phase::Warm; m_phaseFrames = 0; return; }
		auto t0 = Clock::now();
		auto win = CCDirector::sharedDirector()->getWinSize();
		float xBase = sc.onScreen ? 0.f : win.width + 500.f;
		int perObject = sc.mode == ltl::Mode::SpritesA ? sc.detailLayers : 1;
		int budget = kBuildChunkSprites;
		std::uniform_real_distribution<float> ux(0.f, win.width), uy(0.f, win.height);
		std::uniform_int_distribution<int> uc(0, 255);
		while (budget > 0 && m_objectsBuilt < sc.objects) {
			CCPoint pos{xBase + ux(m_rng), uy(m_rng)};
			ccColor3B col{(GLubyte)uc(m_rng), (GLubyte)uc(m_rng), (GLubyte)uc(m_rng)};
			for (int d = 0; d < perObject; ++d) {
				// C: always the first frame (simplified box). A: cycle the real frame pool.
				auto frame = sc.mode == ltl::Mode::BoxesC
					? m_frames.front()
					: m_frames[(m_objectsBuilt + d) % m_frames.size()];
				m_layer->addSprite(frame, pos, d == 0 ? ccColor3B{255, 255, 255} : col);
			}
			++m_objectsBuilt;
			budget -= perObject;
		}
		m_buildMs += msSince(t0);
	}

	void finishScenario() {
		ltl::ResultRow row;
		row.scenario = m_plan[m_idx];
		row.buildMs = m_buildMs;
		row.frame = m_frameMs.summarize();
		row.visit = m_visitMs.summarize();
		log::info("[LTL][P0] {}  build={:.1f}ms  frame mean/p95/max={:.2f}/{:.2f}/{:.2f}ms  visit mean/p95/max={:.3f}/{:.3f}/{:.3f}ms",
			ltl::scenarioName(row.scenario), row.buildMs, row.frame.mean, row.frame.p95, row.frame.max,
			row.visit.mean, row.visit.p95, row.visit.max);
		m_results.push_back(row);
		if (m_layer) { m_layer->removeFromParentAndCleanup(true); m_layer = nullptr; }
		++m_idx;
		if (m_idx >= m_plan.size()) { finishAll(); return; }
		beginScenario();
	}

	void finishAll() {
		m_phase = Phase::Finished;
		std::string csv = ltl::csvHeader();
		for (auto const& r : m_results) csv += ltl::csvRow(r);
		// Geode 6: getSaveDir() is an asp::fs::Path; its native() is what std::filesystem wants (wide on Windows)
		const std::filesystem::path path = std::filesystem::path(Mod::get()->getSaveDir().native()) / "p0_benchmark.csv";
		// disk I/O off the main thread
		std::thread([path, csv = std::move(csv)] {
			std::ofstream f(path, std::ios::binary);
			f << csv;
		}).detach();
		log::info("[LTL][P0] benchmark finished; CSV -> {}", path.string());
		this->retain();                          // stay alive until the end of this frame's update
		this->removeFromParentAndCleanup(true);
		this->autorelease();
	}

	void update(float dt) override {
		ltl::gd::guarded("BenchRunner::update", [&] {
			if (m_phase == Phase::Finished || m_aborted) return;
			auto const& sc = m_plan[m_idx];
			char text[128];
			std::snprintf(text, sizeof text, "P0 benchmark %zu/%zu  %s", m_idx + 1, m_plan.size(), ltl::scenarioName(sc).c_str());
			m_label->setString(text);

			switch (m_phase) {
				case Phase::Settle:
					if (++m_phaseFrames >= kSettleFrames) startBuild();
					break;
				case Phase::Build:
					buildSlice();
					break;
				case Phase::Warm:
					if (++m_phaseFrames >= kWarmFrames) { m_phase = Phase::Measure; m_phaseFrames = 0; }
					break;
				case Phase::Measure:
					m_frameMs.add(dt * 1000.0);
					m_visitMs.add(m_layer ? m_layer->m_lastVisitMs : 0.0);  // visit of the previous frame
					if (++m_phaseFrames >= kMeasureFrames) finishScenario();
					break;
				case Phase::Finished:
					break;
			}
		});
	}
};

} // namespace

namespace ltl::gd {

void startBenchmark() {
	guarded("startBenchmark", [] {
		auto scene = CCDirector::sharedDirector()->getRunningScene();
		if (!scene) { log::error("[LTL][P0] no running scene; benchmark not started"); return; }
		Mod::get()->setSettingValue<bool>("p0-benchmark", false);  // one-shot, even if we crash later
		if (auto runner = BenchRunner::create()) {
			scene->addChild(runner, 99999);
			log::info("[LTL][P0] benchmark started (about 70 s at 60 fps)");
		}
	});
}

} // namespace ltl::gd
