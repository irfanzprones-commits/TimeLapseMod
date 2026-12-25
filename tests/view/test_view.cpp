// Phase 5 tests: the whole chain, real replay engine -> ReplayView -> scene -> a fake port, against the independent oracle of the
// Phase 4 tests (the recording's script replayed with the reference model) and against the scene oracle of view_rig.hpp.
#include <algorithm>
#include <cmath>
#include "scaffold.hpp"
#include "view_rig.hpp"

using namespace ltl;
using namespace ltl::view;
using gdtl::ObjectRecord;

namespace {

struct ViewRig {
	rp::Recorded rec;
	rp::Oracle oracle;
	std::unique_ptr<replay::ReplayEngine> engine;
	vt::FakeClock clock;
	vt::FakePort port;
	BlockMetrics metrics;
	ViewConfig cfg;
	std::unique_ptr<ReplayView> view;
	Size vp{400, 300};
	double now = 10000.0;
	FrameReport last;

	explicit ViewRig(sim::Script sc, const ViewConfig& c = ViewConfig{}, const gdtl::WriterOptions& w = gdtl::WriterOptions{})
		: rec(rp::record(std::move(sc), w)), oracle(rec.script), cfg(c) {
		engine = rp::engineOf(rec);
		port.clock = &clock;
		view = std::make_unique<ReplayView>(*engine, port, metrics, cfg, [this] { return clock.now; });
	}
	~ViewRig() {
		if (view) view->releaseAll();
	}

	FrameReport frame(double dt = 16.0) {
		now += dt;
		last = view->frame(FrameInput{dt, now, vp});
		return last;
	}
	// Frames that do not advance the recording until the scene has caught up. Returns the number of frames (-1: it did not).
	int drain(int maxFrames = 40000) {
		for (int i = 1; i <= maxFrames; ++i) {
			if (frame(0.0).idle) return i;
			clock.now += 16.0;  // the budget clock only moves with the port's costs; a frame boundary is time passing
		}
		return -1;
	}
	std::string check() const {
		std::string why = vt::checkSceneOf(vt::SceneProbe{view->scene(), port, engine->state(), last.camera, vp});
		if (!why.empty()) why += "\n      scene: " + view->scene().debugState();
		return why;
	}
};

// The generator spreads objects over 120000 units; folded into a small area (grid aligned) the same history shows sprites and
// boxes as well as cells. The folded script is as good a history as the original: the oracle replays whatever the script says.
float fold(float v, float period) {
	if (!std::isfinite(v)) return v;
	const float m = std::fmod(v, period);
	return m < 0.0f ? m + period : m;
}
void foldRecords(std::vector<gdtl::ObjectRecord>& v) {
	for (gdtl::ObjectRecord& r : v) {
		r.x = fold(r.x, 2400.0f);
		r.y = fold(r.y, 600.0f);
	}
}
sim::Script viewScript(std::uint64_t seed, std::uint32_t sessions, std::uint32_t events, std::uint32_t keyframeEvery, bool external = false, bool cosmetic = false,
	std::size_t maxCreate = 12) {
	sim::Script sc = rp::scriptOf(seed, sessions, events, keyframeEvery, external, cosmetic, maxCreate);
	for (sim::Step& st : sc.steps) {
		if (st.isKeyframe) {
			foldRecords(st.snapshot.objects);
			if (st.snapshot.camera) {
				st.snapshot.camera->x = fold(st.snapshot.camera->x, 2400.0f);
				st.snapshot.camera->y = fold(st.snapshot.camera->y, 600.0f);
			}
			continue;
		}
		if (auto* c = std::get_if<gdtl::ObjectsCreated>(&st.event.payload)) foldRecords(c->objects);
		else if (auto* t = std::get_if<gdtl::ObjectsTransformed>(&st.event.payload)) foldRecords(t->objects);
		else if (auto* m = std::get_if<gdtl::CameraMoved>(&st.event.payload)) {
			m->x = fold(m->x, 2400.0f);
			m->y = fold(m->y, 600.0f);
		}
	}
	return sc;
}

ViewConfig smallCaps() {
	ViewConfig c;
	c.scene.maxNodes = 40;
	return c;
}

} // namespace

TEST(the_first_frame_draws_the_level_the_recording_starts_with) {
	ViewRig v(viewScript(3, 1, 150, 30, false));
	CHECK(v.drain() > 0);
	CHECK_EQ(rp::stateDiff(v.engine->state(), v.oracle.stateAt(0)), std::string());
	CHECK_EQ(v.check(), std::string());
	CHECK(v.port.viewSet);
	CHECK(v.port.backgroundSet);
	CHECK(v.port.violations.empty());
}

TEST(the_background_is_the_levels_background_colour) {
	ViewRig v(viewScript(4, 1, 100, 30, false));
	v.frame();
	ColorTable t;
	t.load(v.engine->state().settings);
	CHECK(v.port.background == t.background());
	CHECK(v.port.backgroundSet);
}

// Leaving the editor and coming back starts a new session, which begins from a snapshot of the level and reports no settings
// event. The colours must still follow: they stayed those of the earlier session, so every object on a newer channel drew white.
TEST(playing_into_a_later_session_takes_that_sessions_colour_channels) {
	sim::Script sc;
	const auto event = [&](gdtl::TimeMs t, gdtl::EventPayload p) {
		sim::Step s;
		s.event = gdtl::Event{t, 0, std::move(p)};
		sc.steps.push_back(std::move(s));
	};
	const auto session = [&](const std::string& channels) {
		event(0, gdtl::SessionStart{});
		sim::Step k;
		k.isKeyframe = true;
		k.reason = gdtl::KeyframeReason::SessionStart;
		ObjectRecord rock = vt::record(1, 100.0f, 100.0f);
		rock.colorBase = 5;
		k.snapshot.objects.push_back(rock);
		k.snapshot.nextRid = 2;
		k.snapshot.settings.push_back(gdtl::SettingEntry{"kS38", channels, false});
		sc.steps.push_back(std::move(k));
		event(1000, gdtl::Bookmark{"end"});
	};
	session("1_255_2_255_3_255_6_5");  // channel 5 is still white
	session("1_0_2_0_3_0_6_5");        // the next visit: channel 5 is black

	ViewRig v(std::move(sc));
	CHECK(v.drain() > 0);
	CHECK((v.view->scene().colors().resolve(5) == Rgb{255, 255, 255}));
	v.engine->clock().setSpeed(64.0);
	v.engine->clock().play();
	for (int i = 0; i < 2000 && !v.engine->position().atEnd; ++i) v.frame(16.0);
	CHECK(v.engine->position().atEnd);
	CHECK(v.drain() > 0);
	CHECK((v.view->scene().colors().resolve(5) == Rgb{0, 0, 0}));
	CHECK_EQ(v.check(), std::string());
}

TEST(after_any_seek_the_scene_shows_the_state_of_that_time) {
	for (int seed = 1; seed <= 6; ++seed) {
		ViewConfig cfg = seed % 3 == 0 ? smallCaps() : ViewConfig{};
		ViewRig v(viewScript(static_cast<std::uint64_t>(seed) * 17, 1 + static_cast<std::uint32_t>(seed % 3), 300, 40, seed % 2 == 0), cfg);
		Rng rng(static_cast<std::uint64_t>(seed));
		CHECK(v.drain() > 0);
		for (const std::uint64_t rt : rp::seekTargets(v.oracle, rng, 25)) {
			const auto r = v.view->seekRecording(rt);
			REQUIRE_OK(r);
			CHECK(v.drain() > 0);
			CHECK_EQ(rp::stateDiff(v.engine->state(), v.oracle.stateAt(rt)), std::string());
			CHECK_EQ(v.check(), std::string());
			CHECK_EQ(v.last.highlights, 0u);  // a jump lights nothing up
		}
	}
}

TEST(playing_through_a_recording_keeps_the_scene_equal_to_the_state_wherever_you_stop) {
	for (int seed = 1; seed <= 4; ++seed) {
		ViewConfig cfg = seed == 2 ? smallCaps() : ViewConfig{};
		ViewRig v(viewScript(static_cast<std::uint64_t>(seed) * 101, 2, 400, 50, seed % 2 == 1), cfg);
		v.engine->clock().setSpeed(seed == 4 ? 64.0 : 8.0);
		v.engine->clock().play();
		int frames = 0;
		bool lit = false;
		while (!v.engine->position().atEnd && frames < 20000) {
			const FrameReport r = v.frame(16.0);
			lit = lit || r.highlights > 0;
			if (!v.port.violations.empty()) break;
			if (++frames % 37 == 0) {  // stop the recording here and let the scene catch up: it must equal the state
				CHECK(v.drain() > 0);
				CHECK_EQ(v.check(), std::string());
			}
		}
		CHECK(v.drain() > 0);
		CHECK(v.port.violations.empty());
		CHECK_EQ(v.check(), std::string());
		CHECK(v.engine->position().atEnd);
		CHECK(lit);  // creating and changing objects lit something up on the way
		CHECK_EQ(rp::stateDiff(v.engine->state(), v.oracle.stateAt(v.oracle.total())), std::string());
	}
}

TEST(after_a_big_seek_the_camera_lands_on_the_new_level_and_stays_there) {
	ViewConfig cfg;
	cfg.camera.mode = CameraMode::FitLevel;
	ViewRig v(viewScript(77, 1, 600, 200, false, false, 30), cfg);
	CHECK(v.drain() > 0);
	// jump to the end, where the level is bigger than at the start
	REQUIRE_OK(v.view->seekRecording(v.oracle.total()));
	v.frame(16.0);  // the frame the scene learns about the jump in
	const Camera first = v.last.camera;
	const Rect want = stateExtent(v.engine->state(), cfg.scene.index, cfg.scene.outlierFraction);
	const Camera target = fitCamera(want, v.vp, 0.05, cfg.camera.minZoom, cfg.camera.maxZoom);
	CHECK(std::fabs(first.center.x - target.center.x) < 1e-6 && std::fabs(first.center.y - target.center.y) < 1e-6 && std::fabs(first.zoom - target.zoom) < 1e-9);
	double drift = 0.0;
	for (int i = 0; i < 80; ++i) {  // the scene rebuilds over the next frames; the camera must not wander off and come back
		const Camera c = v.frame(16.0).camera;
		drift = (std::max)(drift, std::fabs(c.center.x - first.center.x) + std::fabs(c.center.y - first.center.y) + std::fabs(c.zoom - first.zoom) * 1000.0);
	}
	CHECK(drift < 1e-6);
}

TEST(a_seek_in_follow_edits_mode_puts_the_camera_on_the_whole_level_at_once) {
	ViewRig v(viewScript(81, 1, 500, 100, false, false, 25));
	CHECK(v.drain() > 0);
	REQUIRE_OK(v.view->seekFraction(0.9));
	v.frame(16.0);
	const Camera first = v.last.camera;
	const Rect want = stateExtent(v.engine->state(), v.cfg.scene.index, v.cfg.scene.outlierFraction);
	const Camera target = fitCamera(want, v.vp, 0.05, v.cfg.camera.minZoom, v.cfg.camera.maxZoom);
	CHECK(std::fabs(first.center.x - target.center.x) < 1e-6 && std::fabs(first.zoom - target.zoom) < 1e-9);
	CHECK_EQ(v.last.highlights, 0u);
}

TEST(a_frame_costs_about_the_budget_while_a_recording_plays_fast) {
	ViewConfig cfg;
	cfg.scene.frameBudgetMs = 2.0;
	cfg.scene.minOpsPerFrame = 8;
	ViewRig v(viewScript(91, 1, 1500, 100, false, false, 40), cfg);
	v.port.createCost = 0.03;
	v.port.updateCost = 0.02;
	v.port.destroyCost = 0.02;
	v.port.cellsCostPerQuad = 0.002;
	v.engine->clock().setSpeed(64.0);
	v.engine->clock().play();
	double worst = 0.0;
	std::size_t frames = 0, busy = 0;
	while (!v.engine->position().atEnd && frames < 20000) {
		v.clock.now += 16.0;
		const FrameReport r = v.frame(16.0);
		worst = (std::max)(worst, r.sceneMs);
		busy += r.ops > 0 ? 1u : 0u;
		++frames;
	}
	// the clock is read every 4th operation; one cell layer update can cost a bit more on top
	CHECK(worst <= 2.0 + 4 * 0.03 + 0.002 * 4000 + 1e-9);
	CHECK(busy > 10);
	CHECK(v.drain() > 0);
	CHECK_EQ(v.check(), std::string());
}

TEST(a_recording_that_cannot_be_read_any_more_is_reported_and_the_picture_stays) {
	gdtl::WriterOptions w;
	w.maxEventsPerChunk = 16;
	ViewRig v(viewScript(25, 1, 2500, 300, false), ViewConfig{}, w);
	CHECK(v.drain() > 0);
	// damage an event chunk well beyond what the engine read ahead (512 events) and what the reader keeps (6 chunks)
	std::size_t damaged = SIZE_MAX;
	std::uint64_t seen = 0;
	for (std::size_t i = 0; i < v.rec.reader->index().chunks.size(); ++i) {
		const gdtl::ChunkInfo& c = v.rec.reader->index().chunks[i];
		if (!c.is(gdtl::ChunkType::Events)) continue;
		if (damaged == SIZE_MAX && seen >= 1200) damaged = i;
		seen += c.h.count;
	}
	REQUIRE(damaged != SIZE_MAX);
	v.rec.file->data[static_cast<std::size_t>(v.rec.reader->index().chunks[damaged].offset) + gdtl::kChunkHeaderSize + 2] ^= 0x5A;
	v.engine->clock().setSpeed(64.0);
	v.engine->clock().play();
	bool failed = false;
	for (int i = 0; i < 20000 && !failed; ++i) failed = v.frame(16.0).engineFailed;
	CHECK(failed);
	CHECK(!v.last.error.empty());
	// the view keeps drawing what the engine had when it stopped, and keeps answering
	CHECK(v.drain() > 0);
	CHECK_EQ(v.check(), std::string());
	CHECK(v.frame(16.0).engineFailed);
}

TEST(releasing_everything_empties_the_port_and_a_new_frame_draws_again) {
	ViewRig v(viewScript(5, 1, 200, 30, false));
	v.engine->clock().setSpeed(16.0);
	v.engine->clock().play();
	for (int i = 0; i < 60; ++i) v.frame(16.0);
	CHECK(v.drain() > 0);
	CHECK(!v.port.nodes.empty());
	v.view->releaseAll();
	CHECK(v.port.nodes.empty());
	CHECK(v.port.cells.empty());
	CHECK(v.port.highlights.empty());
	CHECK(v.port.violations.empty());
	v.view->scene().requestRebuild();
	CHECK(v.drain() > 0);
	CHECK(!v.port.nodes.empty());
	CHECK_EQ(v.check(), std::string());
}

TEST(a_view_that_is_not_given_a_viewport_does_nothing_harmful) {
	ViewRig v(viewScript(6, 1, 100, 30, false));
	v.vp = Size{0, 0};
	const FrameReport r = v.frame(16.0);
	CHECK(!r.engineFailed);
	CHECK(v.port.violations.empty());
	v.vp = Size{400, 300};
	CHECK(v.drain() > 0);
	CHECK_EQ(v.check(), std::string());
}

// ---------------------------------------------------------------------------------------------------------------------
// the property of the whole chain
// ---------------------------------------------------------------------------------------------------------------------

TEST(the_chain_stays_right_under_random_playing_seeking_zooming_and_reconfiguring) {
	const int seeds = vt::runs(10);
	for (int seed = 1; seed <= seeds; ++seed) {
		if (vt::onlySeed() >= 0 && seed != vt::onlySeed()) continue;
		Rng rng(static_cast<std::uint64_t>(seed) * 6007);
		ViewConfig cfg;
		cfg.scene.maxNodes = rng.chance(0.4) ? 60 : 12000;
		cfg.scene.frameBudgetMs = rng.chance(0.5) ? 0.5 : 4.0;
		cfg.scene.minOpsPerFrame = static_cast<std::size_t>(rng.range(4, 64));
		cfg.camera.mode = static_cast<CameraMode>(rng.below(4));
		ViewRig v(viewScript(static_cast<std::uint64_t>(seed) * 313, 1 + static_cast<std::uint32_t>(rng.below(3)), 250, 40, rng.chance(0.5), rng.chance(0.5), 20), cfg);
		if (rng.chance(0.7)) {
			v.port.createCost = 0.03;
			v.port.updateCost = 0.02;
			v.port.destroyCost = 0.02;
		}
		std::string failure;
		auto verify = [&] {
			if (v.drain() < 0) failure = "the scene did not become idle";
			else if (const std::string d = rp::stateDiff(v.engine->state(), v.oracle.stateAt(v.engine->position().recording)); !d.empty()) failure = "engine: " + d;
			else failure = v.check();
		};
		const double speeds[] = {0.25, 1.0, 4.0, 16.0, 64.0};
		std::string log;  // the last few operations, for a failure
		const bool trace = std::getenv("LTL_FUZZ_TRACE") != nullptr;
		const bool print = std::getenv("LTL_FUZZ_LOG") != nullptr;  // prints the scene after every operation (with LTL_FUZZ_ONLY)
		auto census = [&]() -> std::string {
			const SceneController& sc2 = v.view->scene();
			std::size_t outside = 0, missing = 0, inKeep = 0;
			std::string first;
			for (Slot sl = 0; sl < sc2.index().slotCount(); ++sl) {
				const Item& it = sc2.index().item(sl);
				if (!it.live || it.where == Where::Nowhere) continue;
				const bool inside = it.rect().intersects(sc2.keepZone());
				inKeep += inside ? 1 : 0;
				if (it.node != kNoNode && !inside && ++outside <= 4) first += " " + std::to_string(it.rid);
				if (it.node == kNoNode && inside) ++missing;
			}
			return "\n      objects in the keep zone: " + std::to_string(inKeep) + ", of them without a node: " + std::to_string(missing) + "; nodes outside the keep zone: " + std::to_string(outside) + " (rids" + first + ")";
		};
		const char* ridEnv = std::getenv("LTL_FUZZ_RID");  // with LTL_FUZZ_LOG: follows one object frame by frame
		auto describe = [&](std::uint64_t rid) -> std::string {
			const SceneController& sc2 = v.view->scene();
			for (Slot sl = 0; sl < sc2.index().slotCount(); ++sl) {
				const Item& it = sc2.index().item(sl);
				if (!it.live || it.rid != rid) continue;
				char b[300];
				std::snprintf(b, sizeof b, "rid %llu: slot %u at (%.1f, %.1f) cell (%d, %d) where %d node %s inKeep %d", static_cast<unsigned long long>(rid), sl, static_cast<double>(it.x), static_cast<double>(it.y), it.cx, it.cy,
					static_cast<int>(it.where), it.node == kNoNode ? "none" : "yes", it.rect().intersects(sc2.keepZone()) ? 1 : 0);
				return b;
			}
			return "rid " + std::to_string(rid) + ": not in the index";
		};
		for (int step = 0; step < 60 && failure.empty(); ++step) {
			const auto roll = rng.below(100);
			log += " " + std::to_string(roll < 30 ? 0 : roll < 42 ? 1 : roll < 48 ? 2 : roll < 52 ? 3 : roll < 58 ? 4 : roll < 63 ? 5 : roll < 70 ? 6 : roll < 74 ? 7 : roll < 78 ? 8 : roll < 82 ? 9 : roll < 88 ? 10 : 11);
			if (roll < 30) {
				for (int f = static_cast<int>(1 + rng.below(8)); f > 0; --f) {
					const double dts[] = {0.0, 16.0, 33.0, 100.0, 700.0};
					v.clock.now += 16.0;
					v.frame(dts[rng.below(5)]);
					if (print && ridEnv != nullptr) std::printf("    frame: %s | %s\n", v.view->scene().debugState().c_str(), describe(std::strtoull(ridEnv, nullptr, 10)).c_str());
					if (!v.port.violations.empty()) failure = "port contract: " + v.port.violations.front();
					if (v.engine->state().objects.size() != v.view->scene().itemCount() && v.last.idle) failure = "idle with a different object count";
				}
			} else if (roll < 42) {
				const std::uint64_t t = rng.below(v.oracle.total() + 3);
				REQUIRE_OK(v.view->seekRecording(t));
			} else if (roll < 48) {
				REQUIRE_OK(v.view->seekFraction(static_cast<double>(rng.below(1001)) / 1000.0));
			} else if (roll < 52) {
				REQUIRE_OK(v.view->seekWarped(static_cast<double>(rng.below(static_cast<std::uint64_t>(v.engine->clock().end()) + 1))));
			} else if (roll < 58) {
				v.engine->clock().setSpeed(speeds[rng.below(5)]);
			} else if (roll < 63) {
				v.engine->clock().toggle();
			} else if (roll < 70) {
				v.view->camera().setMode(static_cast<CameraMode>(rng.below(4)));
			} else if (roll < 74) {
				v.view->camera().panBy(Vec2{(static_cast<double>(rng.below(2001)) - 1000.0), (static_cast<double>(rng.below(1001)) - 500.0)});
			} else if (roll < 78) {
				v.view->camera().zoomBy(0.1 + static_cast<double>(rng.below(300)) / 100.0, Vec2{static_cast<double>(rng.below(1000)), static_cast<double>(rng.below(600))});
			} else if (roll < 82) {
				v.vp = Size{static_cast<double>(rng.range(120, 1200)), static_cast<double>(rng.range(90, 800))};
			} else if (roll < 88) {
				ViewConfig c = v.view->config();
				c.scene.maxNodes = rng.chance(0.5) ? 50 : 12000;
				c.scene.boxBelowPx = 4.0 + static_cast<double>(rng.below(10));
				c.scene.cellBelowPx = 1.0 + static_cast<double>(rng.below(4));
				c.scene.frameBudgetMs = rng.chance(0.5) ? 0.5 : 4.0;
				c.highlights.enabled = rng.chance(0.7);
				v.view->setConfig(c);
			} else {
				verify();
			}
			if (print) std::printf("  after op %d (%s):\n      %s%s\n", step, log.substr(log.rfind(' ') + 1).c_str(), v.view->scene().debugState().c_str(), census().c_str());
			if (trace && failure.empty()) {
				verify();
				if (!failure.empty()) log += " <- first wrong after this step";
			}
		}
		if (failure.empty()) verify();
		if (!failure.empty()) {
			char buf[160];
			const SceneConfig& sc = v.view->config().scene;
			std::snprintf(buf, sizeof buf, "seed %d (maxNodes %zu, budget %.1f ms, minOps %zu, boxBelow %.1f, cellBelow %.1f, viewport %.0fx%.0f, lod %d, zoom %.4f, mode %d): ", seed, sc.maxNodes, sc.frameBudgetMs, sc.minOpsPerFrame,
				sc.boxBelowPx, sc.cellBelowPx, v.vp.w, v.vp.h, static_cast<int>(v.last.lod), v.last.camera.zoom, static_cast<int>(v.last.mode));
			th::report(__FILE__, __LINE__, std::string(buf) + failure + "\n      scene: " + v.view->scene().debugState() + census() + "\n      operations (0 frames, 1 seekRecording, 2 seekFraction, 3 seekWarped, 4 speed, 5 play/pause, 6 camera mode, 7 pan, 8 zoom, 9 viewport, 10 config, 11 verify):" + log);
		}
		++th::checks();
	}
}
