// Phase 5 tests: the synthetic recording generator (src/core/view/synthetic.*) that the in-game self-test and the bench play.
#include "core/view/synthetic.hpp"
#include "core/replay/engine.hpp"
#include "view_rig.hpp"

using namespace ltl;
using namespace ltl::view;

namespace {

std::unique_ptr<replay::ReplayEngine> engineOf(const synthetic::Made& m) {
	auto reader = gdtl::Reader::open(std::make_unique<gdtl::MemoryFile>(m.file));
	REQUIRE_OK(reader);
	auto engine = replay::ReplayEngine::createFromFile(std::make_shared<const gdtl::Reader>(std::move(*reader)));
	REQUIRE_OK(engine);
	return std::move(*engine);
}

} // namespace

TEST(a_synthetic_recording_opens_plays_to_its_end_and_ends_with_the_objects_it_says) {
	synthetic::Spec sp;
	sp.objects = 600;
	sp.events = 500;
	sp.keyframeEvery = 100;
	sp.seed = 3;
	auto made = synthetic::generate(sp);
	REQUIRE_OK(made);
	CHECK(made->keyframes >= 5);
	CHECK(made->events >= 500);
	CHECK(made->bytes == made->file->data.size());
	auto engine = engineOf(*made);
	REQUIRE_OK(engine->seekFraction(1.0));
	CHECK_EQ(engine->state().objects.size(), made->objectsAtEnd);
	REQUIRE_OK(engine->seekFraction(0.0));
	CHECK_EQ(engine->state().objects.size(), sp.objects);
}

TEST(the_same_seed_gives_the_same_recording_and_another_seed_another_one) {
	synthetic::Spec a;
	a.objects = 300;
	a.events = 200;
	a.seed = 7;
	synthetic::Spec b = a;
	b.seed = 8;
	auto m1 = synthetic::generate(a), m2 = synthetic::generate(a), m3 = synthetic::generate(b);
	REQUIRE_OK(m1);
	REQUIRE_OK(m2);
	REQUIRE_OK(m3);
	CHECK(m1->file->data == m2->file->data);
	CHECK(!(m1->file->data == m3->file->data));
}

TEST(a_recording_without_select_all_moves_or_pastes_stays_near_its_object_count) {
	synthetic::Spec sp;
	sp.objects = 400;
	sp.events = 800;
	sp.selectAllMoves = false;
	sp.pastes = false;
	sp.seed = 11;
	auto made = synthetic::generate(sp);
	REQUIRE_OK(made);
	CHECK(made->objectsAtEnd < sp.objects + 3 * 800);  // placements are 1-4 objects, no pastes (which add 200+)
	auto engine = engineOf(*made);
	REQUIRE_OK(engine->seekFraction(1.0));
	CHECK_EQ(engine->state().objects.size(), made->objectsAtEnd);
}

// The recording as the view plays it: 20,000 objects, the real engine, the real scene, a port that checks its own contract.
TEST(a_larger_synthetic_recording_plays_through_the_view_within_the_node_cap_and_the_port_contract) {
	synthetic::Spec sp;
	sp.objects = 20000;
	sp.events = 400;
	sp.keyframeEvery = 100;
	sp.seed = 5;
	auto made = synthetic::generate(sp);
	REQUIRE_OK(made);
	auto engine = engineOf(*made);
	vt::FakeClock clock;
	vt::FakePort port;
	port.clock = &clock;
	port.createCost = 0.02;
	port.updateCost = 0.01;
	port.destroyCost = 0.01;
	BlockMetrics metrics;
	ViewConfig cfg;
	cfg.scene.maxNodes = 3000;
	ReplayView view(*engine, port, metrics, cfg, [&] { return clock.now; });
	engine->clock().setSpeed(64.0);
	engine->clock().play();
	double now = 1000.0;
	std::size_t peak = 0, peakQuads = 0;
	// the whole level in view (cells), then a part of it at the two other levels of detail
	struct Stage {
		CameraMode mode;
		double zoom;
		Lod lod;
	};
	const Stage stages[] = {{CameraMode::FitLevel, 0.0, Lod::Cell}, {CameraMode::Free, 0.15, Lod::Box}, {CameraMode::Free, 1.0, Lod::Full}};
	for (const Stage& st : stages) {
		view.camera().setMode(st.mode);
		if (st.mode == CameraMode::Free) view.camera().setCamera(Camera{Vec2{60000, 100}, st.zoom});
		Lod seen = Lod::Cell;
		for (int f = 0; f < 200; ++f) {
			now += 16.0;
			clock.now += 16.0;
			const FrameReport r = view.frame(FrameInput{16.0, now, Size{640, 360}});
			peak = (std::max)(peak, r.nodes);
			peakQuads = (std::max)(peakQuads, r.cellQuads);
			seen = r.lod;
			CHECK(!r.engineFailed);
			CHECK(r.nodes <= cfg.scene.maxNodes);
		}
		CHECK(seen == st.lod);
	}
	CHECK(port.violations.empty());
	CHECK(peak > 0);
	CHECK(peakQuads > 0);
	view.releaseAll();
	CHECK(port.nodes.empty());
}
