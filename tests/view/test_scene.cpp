// Phase 5 tests: the scene controller (src/core/view/scene.*) on a fake port, against the replay state as the oracle.
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include "view_rig.hpp"

using namespace ltl;
using namespace ltl::view;
using vt::checkScene;
using vt::record;
using vt::Rig;
using gdtl::ObjectId;
using gdtl::ObjectRecord;

namespace {

// n objects in a row: x0, x0 + step, ...; rids first, first + 1, ...
std::vector<ObjectRecord> row(ObjectId first, int n, float x0, float step, float y, std::uint32_t key = 1) {
	std::vector<ObjectRecord> v;
	for (int i = 0; i < n; ++i) v.push_back(record(first + static_cast<ObjectId>(i), x0 + step * static_cast<float>(i), y, key));
	return v;
}

// n objects at random places in a w x h rectangle centred on (cx, cy)
std::vector<ObjectRecord> scatter(Rng& rng, ObjectId first, int n, float cx, float cy, float w, float h) {
	std::vector<ObjectRecord> v;
	for (int i = 0; i < n; ++i) {
		ObjectRecord r = record(first + static_cast<ObjectId>(i), cx + (static_cast<float>(rng.below(10001)) / 10000.0f - 0.5f) * w,
			cy + (static_cast<float>(rng.below(10001)) / 10000.0f - 0.5f) * h);
		if (rng.chance(0.3)) r.colorBase = static_cast<std::uint32_t>(rng.range(0, 4));
		v.push_back(r);
	}
	return v;
}

// A colour table where channels 1..4 are distinct, so recolouring shows in the aggregates.
const char* kColours = "1_255_2_0_3_0_6_1|1_0_2_255_3_0_6_2|1_0_2_0_3_255_6_3|1_255_2_255_3_0_6_4";

void useColours(Rig& rig) {
	rig.state.settings["kS38"] = kColours;
	ColorTable t;
	t.load(rig.state.settings);
	rig.scene->setColors(t);
}

void transform(Rig& rig, std::vector<ObjectRecord> recs, std::uint32_t columns) {
	gdtl::ObjectsTransformed t;
	t.columns = columns;
	t.objects = std::move(recs);
	rig.apply(std::move(t));
}

std::set<ObjectId> nodeRids(const Rig& rig) {
	std::set<ObjectId> s;
	for (const auto& [id, v] : rig.port.nodes) s.insert(v.rid);
	return s;
}

} // namespace

TEST(an_empty_scene_is_idle_and_draws_nothing) {
	Rig rig;
	CHECK_EQ(rig.drain(), 1);
	CHECK(rig.port.nodes.empty());
	CHECK(rig.port.cells.empty());
	CHECK_EQ(rig.port.creates, 0u);
	CHECK_SCENE(rig);
}

TEST(objects_in_view_get_a_node_and_objects_far_away_do_not) {
	Rig rig;
	rig.load(row(1, 101, -1500, 30, 0));  // x = -1500 .. 1500
	CHECK(rig.drain() > 0);
	// the keep zone is the view (400 x 300) grown by a quarter of its size: x in [-300, 300]; an object reaches 15 further
	CHECK_EQ(rig.port.nodes.size(), 21u);
	CHECK_EQ(rig.port.creates, 21u);
	CHECK(rig.port.cells.empty());
	CHECK_EQ(rig.scene->itemCount(), 101u);
	CHECK(rig.scene->lod() == Lod::Full);
	CHECK_SCENE(rig);
}

TEST(a_new_object_in_view_gets_its_node_in_the_frame_it_arrives_and_one_far_away_gets_none) {
	Rig rig;
	CHECK(rig.drain() > 0);
	rig.create({record(1, 10, 10), record(2, 5000, 0)});
	rig.flush();
	const SceneFrame f = rig.frame();
	CHECK_EQ(rig.port.nodes.size(), 1u);
	CHECK(f.idle);
	CHECK_EQ(rig.scene->itemCount(), 2u);
	CHECK_SCENE(rig);
}

TEST(a_changed_object_updates_its_node_and_is_released_only_beyond_the_release_zone) {
	Rig rig;
	rig.load({record(1, 0, 0)});
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 1u);
	rig.move(1, 350, 0);  // outside the keep zone (300) but inside the release zone (440): the node stays and follows
	rig.flush();
	rig.frame();
	CHECK_EQ(rig.port.nodes.size(), 1u);
	CHECK_EQ(rig.port.nodes.begin()->second.x, 350.0f);
	CHECK_EQ(rig.port.destroys, 0u);
	CHECK_SCENE(rig);
	rig.move(1, 600, 0);  // beyond the release zone: released
	rig.flush();
	rig.frame();
	CHECK(rig.port.nodes.empty());
	CHECK_EQ(rig.port.destroys, 1u);
	CHECK_SCENE(rig);
	rig.move(1, 100, 0);  // and back in view: a new node
	rig.flush();
	rig.frame();
	CHECK_EQ(rig.port.nodes.size(), 1u);
	CHECK_SCENE(rig);
}

TEST(deleted_objects_lose_their_nodes_in_the_frame_the_change_arrives) {
	Rig rig;
	rig.cfg.frameBudgetMs = 0.0;
	rig.cfg.minOpsPerFrame = 64;
	rig.scene->setConfig(rig.cfg);
	rig.load(row(1, 20, -100, 10, 0));
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 20u);
	rig.erase({1, 2, 3, 4, 5, 6, 7, 8, 9, 10});
	rig.flush();
	rig.frame();
	CHECK_EQ(rig.port.nodes.size(), 10u);
	CHECK_EQ(rig.scene->itemCount(), 10u);
	CHECK_SCENE(rig);
}

TEST(every_visual_property_reaches_the_node) {
	Rig rig;
	ObjectRecord r = record(1, 10, 20, 7);
	r.rotation = 45;
	r.scaleX = 2;
	r.scaleY = -1.5f;
	r.flags = gdtl::obj_flag::kFlipX | gdtl::obj_flag::kFlipY;
	r.zLayer = 3;
	r.zOrder = -9;
	rig.load({r});
	CHECK(rig.drain() > 0);
	REQUIRE_EQ(rig.port.nodes.size(), 1u);
	const ObjectVisual& v = rig.port.nodes.begin()->second;
	CHECK_EQ(v.rid, 1u);
	CHECK_EQ(v.key, 7u);
	CHECK_EQ(v.x, 10.0f);
	CHECK_EQ(v.y, 20.0f);
	CHECK_EQ(v.rotation, 45.0f);
	CHECK_EQ(v.scaleX, 2.0f);
	CHECK_EQ(v.scaleY, -1.5f);
	CHECK(v.flipX && v.flipY);
	CHECK_EQ(v.zLayer, 3);
	CHECK_EQ(v.zOrder, -9);
	CHECK_EQ(v.width, 30.0f);
	CHECK(v.lod == Lod::Full);
	CHECK_SCENE(rig);
	// a property that does not change the picture costs the port nothing
	const std::uint64_t before = rig.port.updates;
	gdtl::ObjectsPropertyChanged p;
	p.columns = gdtl::col::kProps;
	ObjectRecord pr;
	pr.rid = 1;
	pr.props.push_back(gdtl::Prop{57, std::vector<std::int64_t>{3}});
	p.objects.push_back(pr);
	rig.apply(std::move(p));
	rig.flush();
	rig.frame();
	CHECK_EQ(rig.port.updates, before);
}

TEST(changing_the_level_colours_recolours_every_node) {
	Rig rig;
	ObjectRecord a = record(1, 0, 0), b = record(2, 30, 0);
	b.colorBase = 1;
	rig.load({a, b});
	CHECK(rig.drain() > 0);
	CHECK(rig.port.nodes.begin()->second.color == (Rgb{255, 255, 255}));
	useColours(rig);  // channel 1 is red
	CHECK(rig.drain() > 0);
	for (const auto& [id, v] : rig.port.nodes) CHECK(v.color == (v.rid == 2 ? Rgb{255, 0, 0} : Rgb{255, 255, 255}));
	CHECK_SCENE(rig);
	rig.recolor(1, 3);
	rig.flush();
	CHECK(rig.drain() > 0);
	CHECK_SCENE(rig);
	// the same table again changes nothing and costs nothing
	const std::uint64_t updates = rig.port.updates;
	useColours(rig);
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.updates, updates);
}

TEST(a_camera_jump_moves_the_nodes_to_the_new_area) {
	Rig rig;
	rig.load(row(1, 400, 0, 30, 0));  // 0 .. 11970
	CHECK(rig.drain() > 0);
	CHECK_SCENE(rig);
	const auto before = nodeRids(rig);
	rig.cam.center = Vec2{9000, 0};
	CHECK(rig.drain() > 0);
	CHECK_SCENE(rig);
	const auto after = nodeRids(rig);
	std::set<ObjectId> common;
	std::set_intersection(before.begin(), before.end(), after.begin(), after.end(), std::inserter(common, common.begin()));
	CHECK(common.empty());
	CHECK(!after.empty());
	for (const auto& [id, v] : rig.port.nodes) CHECK(std::fabs(v.x - 9000.0f) < 400.0f);
}

TEST(panning_across_the_level_keeps_the_scene_exact_at_every_step) {
	Rig rig;
	Rng rng(5);
	rig.load(scatter(rng, 1, 1500, 3000, 0, 6000, 900));
	for (float x = -500.0f; x < 6500.0f; x += 23.0f) {
		rig.cam.center = Vec2{static_cast<double>(x), static_cast<double>(x) * 0.05 - 100.0};
		const SceneFrame f = rig.frame();
		CHECK(f.idle);
		const std::string why = checkScene(rig);
		if (!why.empty()) {
			CHECK_EQ(why, std::string());
			break;
		}
	}
	CHECK(rig.port.violations.empty());
	// nothing was made twice that was not released in between
	CHECK_EQ(rig.port.creates - rig.port.destroys, rig.port.nodes.size());
}

TEST(a_frame_costs_about_the_budget_however_much_is_waiting) {
	SceneConfig cfg;
	cfg.frameBudgetMs = 4.0;
	cfg.minOpsPerFrame = 8;
	Rig rig(cfg);
	rig.port.createCost = 0.05;
	rig.port.updateCost = 0.03;
	rig.port.destroyCost = 0.02;
	Rng rng(11);
	rig.load(scatter(rng, 1, 6000, 0, 0, 700, 500));  // all of it is in view: 6000 nodes to make
	int frames = 0;
	double worst = 0.0;
	std::size_t ops = 0;
	for (;;) {
		const SceneFrame f = rig.frame();
		++frames;
		worst = (std::max)(worst, f.spentMs);
		ops += f.ops;
		CHECK(f.ops > 0);
		if (f.idle || frames > 5000) break;
		rig.clock.now += 16.0;
	}
	// the limit passes between two clock reads, at most a stride (4) of operations of 0.05 ms apart
	CHECK(worst <= 4.0 + 4 * 0.05 + 1e-9);
	CHECK(worst >= 3.5);  // the budget is really used
	// 6000 nodes at 0.05 ms (plus the item work) take about 75 frames of 4 ms
	CHECK(frames >= 50 && frames < 200);
	CHECK_EQ(rig.port.nodes.size(), rig.scene->nodeCount());
	CHECK_SCENE(rig);
	CHECK(ops > 6000);
}

TEST(a_budget_of_zero_still_makes_progress_and_ends) {
	SceneConfig cfg;
	cfg.frameBudgetMs = 0.0;
	cfg.minOpsPerFrame = 5;
	Rig rig(cfg);
	Rng rng(2);
	rig.load(scatter(rng, 1, 300, 0, 0, 600, 400));
	int frames = 0;
	while (!rig.frame().idle && frames < 5000) ++frames;
	CHECK(frames < 5000);
	CHECK(frames >= 100);  // about 600 operations at 5 per frame
	CHECK_SCENE(rig);
}

TEST(what_is_in_view_is_brought_up_to_date_before_what_is_not) {
	// Only work on the port costs (fake) time, so a budget of zero is what makes a frame a fixed number of operations here:
	// 16 per frame. The worst case for the rule: a change set of every object, with the ones that end up in view last.
	SceneConfig cfg;
	cfg.frameBudgetMs = 0.0;
	cfg.minOpsPerFrame = 16;
	Rig rig(cfg);
	rig.load(row(1, 3000, 0, 30, 0));  // x = 0 .. 89970: the first few are in view
	CHECK(rig.drain() > 0);
	const std::size_t nodesBefore = rig.port.nodes.size();
	CHECK(nodesBefore > 5 && nodesBefore < 30);
	std::set<ObjectId> hadNode = nodeRids(rig);

	// everything moves left by 87840 units: the objects 2915 .. 2943 end up at |x| <= 420 (the keep zone, 300, plus what a
	// small object can reach into it, 120), the ones that had nodes end up far away
	std::vector<ObjectRecord> all;
	for (const auto& [rid, rec] : rig.state.objects) {
		ObjectRecord r;
		r.rid = rid;
		r.x = rec.x - 87840.0f;
		all.push_back(r);
	}
	transform(rig, all, gdtl::col::kX);
	rig.flush();
	std::set<ObjectId> urgent, others;
	for (const auto& [rid, rec] : rig.state.objects) {
		if (std::fabs(rec.x) <= 420.0f) urgent.insert(rid);
		else if (!hadNode.count(rid)) others.insert(rid);
	}
	CHECK(urgent.size() > 20);
	CHECK(*urgent.begin() > 2900);  // they are at the end of the queue

	auto synced = [&](ObjectId rid) {
		const Slot s = rig.scene->index().find(rid);
		return s != kNoSlot && rig.scene->index().item(s).x == rig.state.objects.at(rid).x;
	};
	int frames = 0;
	bool inverted = false;
	for (; frames < 5000; ++frames) {
		const SceneFrame f = rig.frame();
		bool anyOther = false, allUrgent = true;
		for (ObjectId rid : others) {
			if (synced(rid)) {
				anyOther = true;
				break;
			}
		}
		for (ObjectId rid : urgent) {
			if (!synced(rid)) {
				allUrgent = false;
				break;
			}
		}
		if (anyOther && !allUrgent) inverted = true;  // something out of view was done while something in view was waiting
		if (f.idle) break;
	}
	CHECK(!inverted);
	CHECK(frames > 100);  // 3000 entries, 16 operations a frame
	CHECK_SCENE(rig);
	// the ones whose box reaches into the keep zone (|x| <= 300 + 15) have nodes, the rest of the urgent ones are only known
	const std::set<ObjectId> nodesNow = nodeRids(rig);
	for (ObjectId rid : urgent) CHECK_EQ(nodesNow.count(rid), std::fabs(rig.state.objects.at(rid).x) <= 315.0f ? 1u : 0u);
}

TEST(a_rebuild_brings_what_is_in_view_and_what_has_a_node_up_to_date_before_the_rest) {
	SceneConfig cfg;
	cfg.frameBudgetMs = 0.0;
	cfg.minOpsPerFrame = 16;
	Rig rig(cfg);
	// rids 1 .. 3000. The last twenty are in view and have nodes; the rest are far away (x = 40000 + ...).
	std::vector<ObjectRecord> level;
	for (ObjectId rid = 1; rid <= 3000; ++rid) level.push_back(record(rid, rid > 2980 ? static_cast<float>((rid - 2981) * 15) : 40000.0f + 30.0f * static_cast<float>(rid), 0));
	rig.load(level);
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 20u);
	// the new level: those twenty are far away now, rids 1001 .. 1020 are in view, and everything else only has another z order
	std::set<ObjectId> N, U, others;
	for (auto& [rid, rec] : rig.state.objects) {
		if (rid > 2980) {
			rec.x += 40000.0f;
			N.insert(rid);
		} else if (rid >= 1001 && rid <= 1020) {
			rec.x = static_cast<float>((rid - 1001) * 15);
			U.insert(rid);
		} else {
			rec.zOrder = 5;
			others.insert(rid);
		}
	}
	rig.scene->requestRebuild();
	auto synced = [&](ObjectId rid) {
		const Slot s = rig.scene->index().find(rid);
		const ObjectRecord& r = rig.state.objects.at(rid);
		return s != kNoSlot && rig.scene->index().item(s).x == r.x && rig.scene->index().item(s).zOrder == r.zOrder;
	};
	int frames = 0;
	bool inverted = false;
	for (; frames < 5000; ++frames) {
		const SceneFrame f = rig.frame();
		bool anyOther = false, allFirst = true;
		for (ObjectId rid : others) {
			if (synced(rid)) {
				anyOther = true;
				break;
			}
		}
		for (ObjectId rid : U) allFirst = allFirst && synced(rid);
		for (ObjectId rid : N) allFirst = allFirst && synced(rid);
		if (anyOther && !allFirst) inverted = true;
		if (f.idle) break;
	}
	CHECK(!inverted);
	CHECK(frames > 100);
	CHECK_SCENE(rig);
	CHECK_EQ(rig.port.nodes.size(), 20u);
	for (const auto& [id, v] : rig.port.nodes) CHECK(U.count(v.rid) == 1u);
}

TEST(nodes_for_a_new_area_are_made_nearest_the_camera_first) {
	SceneConfig cfg;
	cfg.frameBudgetMs = 1.0;
	cfg.minOpsPerFrame = 4;
	Rig rig(cfg);
	rig.port.createCost = 0.02;
	Rng rng(9);
	rig.load(scatter(rng, 1, 2500, 5000, 0, 400, 300));  // a dense patch far from the camera
	CHECK(rig.drain() > 0);
	CHECK(rig.port.nodes.empty());
	rig.cam.center = Vec2{5000, 0};
	int frames = 0;
	bool ordered = true;
	for (; frames < 5000; ++frames) {
		const SceneFrame f = rig.frame();
		// the farthest object that has a node is no farther than the nearest one that wants a node and has none, plus one cell diagonal
		double farthestDone = 0.0, nearestWaiting = 1e18;
		for (Slot s = 0; s < rig.scene->index().slotCount(); ++s) {
			const Item& it = rig.scene->index().item(s);
			if (!it.live) continue;
			const double d = std::hypot(static_cast<double>(it.x) - 5000.0, static_cast<double>(it.y));
			if (it.node != kNoNode) farthestDone = (std::max)(farthestDone, d);
			else if (it.rect().intersects(rig.scene->keepZone())) nearestWaiting = (std::min)(nearestWaiting, d);
		}
		if (farthestDone > nearestWaiting + 170.0) ordered = false;
		if (f.idle) break;
		rig.clock.now += 16.0;
	}
	CHECK(ordered);
	CHECK(frames > 10);
	CHECK_SCENE(rig);
}

// The want pass walks the items of a cell over several frames. An object that leaves the cell in between (moved away, deleted) is
// taken out of the cell's list by putting the last item in its place, which a plain index into that list steps over: found by the
// random chain test, as "object N is in view and has no node" in a scene that reported itself idle.
TEST(an_object_leaving_a_cell_while_the_want_pass_is_in_it_does_not_make_the_pass_skip_another) {
	for (const bool erase : {true, false}) {
		SceneConfig cfg;
		cfg.frameBudgetMs = 0.0;
		cfg.minOpsPerFrame = 3;
		Rig rig(cfg);
		rig.cam.center = Vec2{5000, 0};  // far from the objects: they are in the index, without nodes
		rig.load(row(1, 8, 10, 10, 10));  // one cell (rids 1..8 in this order)
		CHECK(rig.drain() > 0);
		CHECK_EQ(rig.scene->nodeCount(), std::size_t{0});
		CHECK_EQ(rig.scene->itemCount(), std::size_t{8});
		rig.cam.center = Vec2{0, 0};
		rig.frame();  // the want pass makes a few nodes and runs out of operations in the middle of the cell
		const std::size_t made = rig.scene->nodeCount();
		CHECK(made > 0 && made < 8);
		// rid 1 is the first of the cell's list and has a node; taking it out moves rid 8 (the last, without a node) to the front
		if (erase) rig.erase({1});
		else rig.move(1, 9000, 9000);
		rig.flush();
		CHECK(rig.drain() > 0);
		CHECK_SCENE(rig);
		CHECK_EQ(rig.scene->nodeCount(), std::size_t{7});
		CHECK(nodeRids(rig).count(8) == 1);
	}
}

// At the node cap an object in view that cannot get a node waits for room. If another object gets a node in the same frame (a node
// whose object has just moved out of the keep zone gave way to it), the scene must not conclude that the cap no longer holds: the
// first one is still waiting, and the aggregate layer has to show it. Found by the random chain test at 400x scale.
TEST(an_object_waiting_for_a_node_at_the_cap_is_not_forgotten_when_another_one_gets_a_node_in_the_same_frame) {
	SceneConfig cfg;
	cfg.maxNodes = 3;
	Rig rig(cfg);
	rig.load({record(1, 0, 0), record(2, 30, 0), record(11, 60, 0)});
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.scene->nodeCount(), std::size_t{3});
	CHECK_SCENE(rig);
	// one batch, in this order: rid 10 arrives in view (no node can be given back yet: all three nodes are in view), rid 11 moves
	// out of the keep zone (but stays inside the release zone, so its node is only now a candidate to give way), rid 12 arrives in view
	rig.create({record(10, 90, 0)});
	rig.move(11, 400, 0);
	rig.create({record(12, 120, 0)});
	rig.flush();
	CHECK(rig.drain() > 0);
	CHECK_SCENE(rig);
	CHECK_EQ(rig.scene->nodeCount(), std::size_t{3});
	CHECK(rig.port.cells.size() > 0);  // the object without a node is drawn by the aggregate layer
}

// The state machine around the node cap (the cap reached, objects waiting, nodes that are only kept for the camera coming back
// giving way) is where the rare bugs were found, so this runs many tiny scenes at a cap of 2 to 8 nodes, with objects hopping in and
// out of the view, a cost model that makes the passes take several frames, and the oracle after every drain.
TEST(the_node_cap_holds_up_under_many_tiny_scenes_with_objects_hopping_in_and_out_of_view) {
	const int seeds = vt::runs(160);
	for (int seed = 1; seed <= seeds; ++seed) {
		if (vt::onlySeed() >= 0 && seed != vt::onlySeed()) continue;
		Rng rng(static_cast<std::uint64_t>(seed) * 104729);
		SceneConfig cfg;
		cfg.maxNodes = static_cast<std::size_t>(rng.range(2, 8));
		cfg.frameBudgetMs = rng.chance(0.5) ? 0.5 : 4.0;
		cfg.minOpsPerFrame = static_cast<std::size_t>(rng.range(1, 6));
		Rig rig(cfg);
		if (rng.chance(0.7)) {
			rig.port.createCost = 0.2;
			rig.port.updateCost = 0.1;
			rig.port.destroyCost = 0.1;
		}
		rig.vp = Size{400, 300};
		rig.cam = Camera{Vec2{0, 0}, 1.0};
		const double reach = 700.0;  // the view is +-200 wide, the keep zone +-300, the release zone +-440 (and a ring of cells more)
		auto at = [&] { return static_cast<float>((static_cast<double>(rng.below(2001)) / 1000.0 - 1.0) * reach); };
		std::vector<ObjectRecord> initial;
		for (int i = 0; i < static_cast<int>(3 + rng.below(18)); ++i) initial.push_back(record(static_cast<ObjectId>(1 + i), at(), at() * 0.4f));
		rig.load(initial);
		ObjectId next = 100;
		std::string failure, log;
		for (int step = 0; step < 50 && failure.empty(); ++step) {
			const auto roll = rng.below(100);
			if (roll < 25) {  // objects hop: some far, some a little, usually several in one batch (the order inside a batch matters)
				log += 'h';
				for (auto n = 1 + rng.below(4); n > 0 && !rig.state.objects.empty(); --n) {
					auto it = rig.state.objects.begin();
					std::advance(it, static_cast<long>(rng.below(rig.state.objects.size())));
					rig.move(it->first, at(), at() * 0.4f);
				}
				rig.flush();
			} else if (roll < 40) {
				log += 'n';
				std::vector<ObjectRecord> recs;
				for (auto n = 1 + rng.below(3); n > 0; --n) recs.push_back(record(next++, at(), at() * 0.4f));
				rig.create(recs);
				if (rng.chance(0.5) && !rig.state.objects.empty()) {  // and one moves right after, in the same batch
					auto it = rig.state.objects.begin();
					std::advance(it, static_cast<long>(rng.below(rig.state.objects.size())));
					rig.move(it->first, at(), at() * 0.4f);
				}
				rig.flush();
			} else if (roll < 50) {
				log += 'd';
				if (!rig.state.objects.empty()) {
					auto it = rig.state.objects.begin();
					std::advance(it, static_cast<long>(rng.below(rig.state.objects.size())));
					rig.erase({it->first});
					rig.flush();
				}
			} else if (roll < 62) {
				log += 'p';
				rig.cam.center.x += (static_cast<double>(rng.below(2001)) / 1000.0 - 1.0) * 350.0;
				if (rng.chance(0.3)) rig.cam.zoom = (std::min)(2.0, (std::max)(0.3, rig.cam.zoom * (0.7 + static_cast<double>(rng.below(1001)) / 1666.0)));
			} else {
				log += 'f';
				for (auto f = 1 + rng.below(3); f > 0; --f) {
					rig.frame();
					rig.clock.now += 16.0;
					if (!rig.port.violations.empty()) failure = "port contract: " + rig.port.violations.front();
					if (rig.scene->nodeCount() > cfg.maxNodes) failure = "more nodes than the cap";
					if (const std::string e = rig.scene->index().selfCheck(); !e.empty()) failure = "index: " + e;
				}
			}
			if (rng.chance(0.3) && failure.empty()) {
				log += 'v';
				if (rig.drain() < 0) failure = "the scene did not become idle";
				else failure = checkScene(rig);
			}
		}
		if (failure.empty()) {
			log += 'V';
			if (rig.drain() < 0) failure = "the scene did not become idle at the end";
			else failure = checkScene(rig);
		}
		++th::checks();
		if (!failure.empty()) {
			char buf[160];
			std::snprintf(buf, sizeof buf, "seed %d (maxNodes %zu, budget %.1f ms, minOps %zu): ", seed, cfg.maxNodes, cfg.frameBudgetMs, cfg.minOpsPerFrame);
			th::report(__FILE__, __LINE__, std::string(buf) + failure + "\n      scene: " + rig.scene->debugState() + "\n      steps: " + log);
		}
	}
}

TEST(the_node_cap_is_never_exceeded_and_the_aggregate_layer_covers_the_rest) {
	SceneConfig cfg;
	cfg.maxNodes = 500;
	Rig rig(cfg);
	Rng rng(3);
	rig.load(scatter(rng, 1, 3000, 0, 0, 500, 400));  // 3000 objects in view, 500 nodes allowed
	useColours(rig);
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 500u);
	CHECK(rig.port.peakNodes <= 500u);
	CHECK(!rig.port.cells.empty());
	CHECK_SCENE(rig);
	// objects that come and go keep the cap
	for (int i = 0; i < 30; ++i) {
		rig.erase({static_cast<ObjectId>(1 + i * 7)});
		rig.create({record(5000 + static_cast<ObjectId>(i), static_cast<float>(i * 3), 5.0f)});
		rig.flush();
		rig.frame();
		CHECK(rig.port.nodes.size() <= 500u);
	}
	CHECK(rig.drain() > 0);
	CHECK(rig.port.peakNodes <= 500u);
	CHECK_SCENE(rig);
	// raising the cap lets the rest be drawn, and the layer empties
	SceneConfig bigger = rig.cfg;
	bigger.maxNodes = 100000;
	rig.scene->setConfig(bigger);
	CHECK(rig.drain() > 0);
	CHECK(rig.port.cells.empty());
	CHECK_EQ(rig.port.nodes.size(), rig.scene->itemCount());
	CHECK_SCENE(rig);
}

TEST(lowering_the_node_cap_gives_back_the_nodes_farthest_from_the_camera) {
	Rig rig;
	Rng rng(14);
	rig.load(scatter(rng, 1, 400, 0, 0, 380, 280));  // all of it in view
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 400u);
	SceneConfig lower = rig.cfg;
	lower.maxNodes = 60;
	rig.scene->setConfig(lower);
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 60u);
	CHECK(rig.port.peakNodes <= 400u);
	CHECK(!rig.port.cells.empty());  // the rest is in the aggregate layer
	CHECK_SCENE(rig);
	// the ones that stayed are the 60 nearest to the middle of the view
	std::vector<double> all;
	for (const auto& [rid, rec] : rig.state.objects) all.push_back(std::hypot(static_cast<double>(rec.x), static_cast<double>(rec.y)));
	std::sort(all.begin(), all.end());
	const double limit = all[59];
	for (const auto& [id, v] : rig.port.nodes) CHECK(std::hypot(static_cast<double>(v.x), static_cast<double>(v.y)) <= limit + 1e-9);
	// lowering it again, and raising it, both work
	lower.maxNodes = 5;
	rig.scene->setConfig(lower);
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 5u);
	CHECK_SCENE(rig);
	lower.maxNodes = 12000;
	rig.scene->setConfig(lower);
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 400u);
	CHECK(rig.port.cells.empty());
	CHECK_SCENE(rig);
}

TEST(nodes_kept_only_for_hysteresis_give_way_when_the_cap_is_reached) {
	SceneConfig cfg;
	cfg.maxNodes = 100;
	Rig rig(cfg);
	Rng rng(4);
	// 60 objects that are in view when the camera is at x = 400 and in the hysteresis band when it is at 0 ...
	rig.load(scatter(rng, 1, 60, 380, 0, 100, 250));
	rig.cam.center = Vec2{400, 0};
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 60u);
	// ... and 90 objects that are in view at 0
	rig.create(scatter(rng, 1000, 90, 0, 0, 200, 250));
	rig.flush();
	rig.cam.center = Vec2{0, 0};
	CHECK(rig.drain() > 0);
	CHECK_SCENE(rig);  // among other things: everything in view has a node, because 90 <= 100
	CHECK(rig.port.nodes.size() <= 100u);
}

TEST(zooming_out_turns_sprites_into_boxes_then_into_cells_and_back) {
	Rig rig;
	Rng rng(6);
	rig.load(scatter(rng, 1, 800, 0, 0, 900, 600));
	useColours(rig);
	rig.cam.zoom = 1.0;
	CHECK(rig.drain() > 0);
	CHECK(rig.scene->lod() == Lod::Full);
	CHECK(!rig.port.nodes.empty());
	CHECK(rig.port.cells.empty());
	CHECK_SCENE(rig);

	rig.cam.zoom = 0.15;  // 4.5 points per block: boxes
	CHECK(rig.drain() > 0);
	CHECK(rig.scene->lod() == Lod::Box);
	for (const auto& [id, v] : rig.port.nodes) CHECK(v.lod == Lod::Box);
	CHECK(!rig.port.nodes.empty());
	CHECK_SCENE(rig);

	rig.cam.zoom = 0.05;  // 1.5 points per block: no nodes at all, only the aggregate layer
	CHECK(rig.drain() > 0);
	CHECK(rig.scene->lod() == Lod::Cell);
	CHECK(rig.port.nodes.empty());
	CHECK_EQ(rig.scene->nodeCount(), 0u);
	CHECK(!rig.port.cells.empty());
	CHECK_SCENE(rig);

	rig.cam.zoom = 1.0;  // and back
	CHECK(rig.drain() > 0);
	CHECK(rig.scene->lod() == Lod::Full);
	for (const auto& [id, v] : rig.port.nodes) CHECK(v.lod == Lod::Full);
	CHECK(rig.port.cells.empty());
	CHECK_SCENE(rig);
	CHECK(rig.port.violations.empty());
}

TEST(a_wobbling_zoom_does_not_make_and_destroy_nodes_over_and_over) {
	Rig rig;
	Rng rng(8);
	rig.load(scatter(rng, 1, 600, 0, 0, 600, 400));
	rig.cam.zoom = 0.3;
	CHECK(rig.drain() > 0);
	// 30 units at 0.3 is 9 points; the Box threshold is 7 (up again at 8.05): wobble between 7.2 and 7.9 points of a block
	rig.cam.zoom = 6.5 / 30.0;
	CHECK(rig.drain() > 0);
	CHECK(rig.scene->lod() == Lod::Box);
	const std::uint64_t creates = rig.port.creates, destroys = rig.port.destroys;
	for (int i = 0; i < 100; ++i) {
		rig.cam.zoom = (i % 2 == 0 ? 7.9 : 6.6) / 30.0;
		rig.frame();
	}
	CHECK(rig.scene->lod() == Lod::Box);
	CHECK_EQ(rig.port.destroys, destroys);
	CHECK(rig.port.creates - creates < 700u);  // only the new area at the edges, never a whole new set per wobble
}

TEST(the_aggregate_layer_shows_area_and_colour_the_way_the_formula_says) {
	Rig rig;
	rig.cam.zoom = 0.05;
	useColours(rig);
	// a full cell: 16 blocks in a 4 x 4 square fill cell (1, 1) = [120, 240)^2 completely
	std::vector<ObjectRecord> full;
	for (int i = 0; i < 16; ++i) {
		ObjectRecord r = record(1 + static_cast<ObjectId>(i), 120.0f + 15.0f + 30.0f * static_cast<float>(i % 4), 120.0f + 15.0f + 30.0f * static_cast<float>(i / 4));
		r.colorBase = (i % 2 == 0) ? 1u : 3u;  // red and blue
		full.push_back(r);
	}
	rig.create(full);
	// a lone block in cell (-1, -1): sparse
	rig.create({record(100, -50, -50)});
	rig.flush();
	CHECK(rig.drain() > 0);
	CHECK_SCENE(rig);
	REQUIRE_EQ(rig.port.cells.size(), 2u);
	for (const CellQuad& q : rig.port.cells) {
		if (q.x > 0) {
			CHECK_EQ(q.x, 180.0f);
			CHECK_EQ(q.y, 180.0f);
			CHECK_EQ(q.size, 120.0f);
			CHECK_EQ(q.alpha, 1.0f);                         // fully covered
			CHECK(q.color == (Rgb{128, 0, 128}));            // half red, half blue (127.5 rounds up)
		} else {
			CHECK_EQ(q.x, -60.0f);
			CHECK_EQ(q.alpha, 0.15f);                        // 900 / 14400 * 1.6 = 0.1: the floor
			CHECK(q.color == (Rgb{255, 255, 255}));
		}
	}
}

TEST(at_a_tiny_zoom_cells_merge_so_the_layer_stays_small) {
	SceneConfig cfg;
	cfg.maxCellQuads = 500;
	Rig rig(cfg);
	Rng rng(12);
	rig.load(scatter(rng, 1, 20000, 0, 0, 60000, 6000));
	rig.cam = Camera{Vec2{0, 0}, 0.005};  // the view is 80000 x 60000 units
	rig.vp = Size{400, 300};
	CHECK(rig.drain() > 0);
	CHECK(rig.scene->lod() == Lod::Cell);
	CHECK(rig.port.nodes.empty());
	CHECK(rig.port.cells.size() <= 600u);
	CHECK(!rig.port.cells.empty());
	CHECK(rig.port.cells.front().size > 120.0f);  // merged
	CHECK_SCENE(rig);
	// every object is accounted for: the layer's coverage adds up to the objects' area, up to the floor on the opacity
	// (checked exactly by the oracle above); zooming in splits the cells again
	rig.cam = Camera{Vec2{0, 0}, 0.03};
	CHECK(rig.drain() > 0);
	CHECK_SCENE(rig);
}

TEST(a_big_object_gets_a_node_when_only_its_edge_is_in_view_and_loses_it_when_it_is_far) {
	Rig rig;
	ObjectRecord big = record(1, 700, 0);
	big.scaleX = 40;  // 1200 units wide: x from 100 to 1300
	rig.load({big, record(2, 0, 0)});
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 2u);
	CHECK_SCENE(rig);
	rig.cam.center = Vec2{3000, 0};  // far away from both
	CHECK(rig.drain() > 0);
	CHECK(rig.port.nodes.empty());
	CHECK_SCENE(rig);
	rig.cam.center = Vec2{1500, 0};  // only the big one's edge is in view (x from 1300 backwards)
	CHECK(rig.drain() > 0);
	REQUIRE_EQ(rig.port.nodes.size(), 1u);
	CHECK_EQ(rig.port.nodes.begin()->second.rid, 1u);
	CHECK_SCENE(rig);
}

// The release zone is looked at again when the camera crosses into another cell. A big object (its rectangle, not its centre, is what
// counts) used to be judged against the exact zone, which moves with every pixel of camera movement: a node could be left behind
// that the next scan, a cell of movement later, would have given back. Found by the random test at 400x scale.
TEST(a_big_objects_node_is_given_back_after_small_camera_steps_not_only_after_a_whole_cell) {
	Rig rig;
	std::vector<ObjectRecord> recs;
	for (int i = 0; i < 12; ++i) {
		ObjectRecord r = record(static_cast<ObjectId>(1 + i), -600.0f + 110.0f * static_cast<float>(i), 5.0f * static_cast<float>(i % 4));
		r.scaleY = 30.0f;  // 900 units high, narrow: a big object that is judged by its rectangle
		recs.push_back(r);
	}
	recs.push_back(record(100, 0, 0));
	rig.load(recs);
	CHECK(rig.drain() > 0);
	for (const double dir : {1.0, -1.0}) {
		rig.cam.center = Vec2{-dir * 900.0, 0};
		CHECK(rig.drain() > 0);
		CHECK_SCENE(rig);
		for (int step = 0; step < 220; ++step) {  // 7 units at a time (a cell is 120): the exact zone moves every step, the cell range hardly
			rig.cam.center.x += dir * 7.0;
			CHECK(rig.drain() > 0);
			const std::string why = checkScene(rig);
			++th::checks();
			if (!why.empty()) {
				th::report(__FILE__, __LINE__, "step " + std::to_string(step) + ": " + why);
				return;
			}
		}
	}
}

TEST(objects_with_impossible_numbers_never_get_nodes_and_never_break_the_scene) {
	Rig rig;
	const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
	ObjectRecord a = record(1, nan, 0), b = record(2, 0, inf), c = record(3, 0, 0), d = record(4, 10, 10);
	c.rotation = nan;
	d.scaleX = inf;
	rig.load({a, b, c, d, record(5, 20, 20)});
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 1u);
	CHECK_EQ(rig.scene->itemCount(), 5u);
	CHECK_SCENE(rig);
	rig.move(5, nan, 0);  // a working object becomes impossible: its node goes
	rig.flush();
	CHECK(rig.drain() > 0);
	CHECK(rig.port.nodes.empty());
	CHECK_SCENE(rig);
	rig.move(1, 30, 30);  // and an impossible one is repaired
	rig.flush();
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 1u);
	CHECK_SCENE(rig);
}

TEST(a_rebuild_replaces_the_scene_with_the_state_and_removes_what_is_gone) {
	Rig rig;
	Rng rng(21);
	rig.load(scatter(rng, 1, 400, 0, 0, 500, 300));
	CHECK(rig.drain() > 0);
	CHECK_SCENE(rig);
	// a different level (a seek to another time): some objects stay (with other numbers), some go, some come
	std::map<ObjectId, ObjectRecord> next;
	for (const auto& [rid, rec] : rig.state.objects) {
		if (rid % 3 == 0) continue;  // gone
		ObjectRecord r = rec;
		if (rid % 3 == 1) r.x += 5.0f;  // changed
		next[rid] = r;
	}
	for (const ObjectRecord& r : scatter(rng, 1000, 100, 0, 0, 500, 300)) next[r.rid] = r;  // new
	rig.state.objects = next;
	rig.scene->requestRebuild();
	CHECK(rig.drain() > 0);
	CHECK_SCENE(rig);
	CHECK_EQ(rig.scene->itemCount(), next.size());
}

TEST(while_a_rebuild_is_under_way_the_scene_shows_only_objects_from_the_old_or_the_new_level) {
	SceneConfig cfg;
	cfg.frameBudgetMs = 1.0;
	cfg.minOpsPerFrame = 8;
	Rig rig(cfg);
	rig.port.createCost = 0.02;
	rig.port.updateCost = 0.02;
	rig.port.destroyCost = 0.02;
	Rng rng(23);
	rig.load(scatter(rng, 1, 1500, 0, 0, 600, 400));
	CHECK(rig.drain() > 0);
	const std::set<ObjectId> oldRids = [&] {
		std::set<ObjectId> s;
		for (const auto& [rid, rec] : rig.state.objects) s.insert(rid);
		return s;
	}();
	rig.state.objects.clear();
	for (const ObjectRecord& r : scatter(rng, 5000, 1500, 0, 0, 600, 400)) rig.state.objects[r.rid] = r;  // an entirely different level
	std::set<ObjectId> newRids;
	for (const auto& [rid, rec] : rig.state.objects) newRids.insert(rid);
	rig.scene->requestRebuild();
	int frames = 0;
	bool invented = false;
	for (; frames < 5000; ++frames) {
		const SceneFrame f = rig.frame();
		for (const auto& [id, v] : rig.port.nodes)
			if (!oldRids.count(v.rid) && !newRids.count(v.rid)) invented = true;
		CHECK_EQ(rig.scene->index().selfCheck(), std::string());
		if (f.idle) break;
		rig.clock.now += 16.0;
	}
	CHECK(!invented);
	CHECK(frames > 10);
	CHECK_SCENE(rig);
	for (const auto& [id, v] : rig.port.nodes) CHECK(newRids.count(v.rid) == 1u);
}

TEST(a_backlog_bigger_than_the_level_turns_into_a_rebuild_so_it_cannot_grow_without_end) {
	SceneConfig cfg;
	cfg.frameBudgetMs = 0.0;
	cfg.minOpsPerFrame = 10;
	Rig rig(cfg);
	Rng rng(31);
	rig.load(scatter(rng, 1, 500, 0, 0, 5000, 400));
	int guard = 0;
	while (!rig.frame().idle && ++guard < 100000) {}
	CHECK(guard < 100000);
	// a change that touches every object, over and over, much faster than the scene works: the queue of changes is bounded by
	// max(8192, 2 * objects) plus the change set that crossed that line; then it becomes one rebuild
	const std::size_t bound = 8192 + 500 + 10;
	std::size_t peak = 0, last = 0;
	bool collapsed = false;
	for (int round = 0; round < 80; ++round) {
		std::vector<ObjectRecord> all;
		for (const auto& [rid, rec] : rig.state.objects) {
			ObjectRecord r;
			r.rid = rid;
			r.y = static_cast<float>(round);
			all.push_back(r);
		}
		transform(rig, all, gdtl::col::kY);
		rig.flush();
		rig.frame();
		const std::size_t now = rig.scene->backlog();
		peak = (std::max)(peak, now);
		CHECK(now <= bound);
		if (last > now + 4000) collapsed = true;  // the queue was dropped in favour of reading the level again
		last = now;
	}
	CHECK(peak > 3000u);  // it did build up (so the test says something) ...
	CHECK(collapsed);     // ... and it did collapse
	guard = 0;
	while (!rig.frame().idle && ++guard < 100000) {}
	CHECK(guard < 100000);
	CHECK_SCENE(rig);
}

TEST(when_the_port_cannot_make_nodes_the_aggregate_layer_shows_the_objects_instead) {
	Rig rig;
	rig.port.failCreates = true;
	Rng rng(41);
	rig.load(scatter(rng, 1, 200, 0, 0, 300, 200));
	CHECK(rig.drain() > 0);
	CHECK(rig.port.nodes.empty());
	CHECK(rig.scene->createFailures() > 0);
	CHECK(!rig.port.cells.empty());
	CHECK(rig.port.violations.empty());
	CHECK_EQ(rig.scene->nodeCount(), 0u);
	// the aggregates cover every object (none has a node)
	for (const CellQuad& q : rig.port.cells) CHECK(q.alpha > 0.0f);
	rig.port.failCreates = false;  // the port recovers: the next time the area is looked at, nodes appear
	rig.scene->setConfig(rig.cfg);
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 200u);
	CHECK(rig.port.cells.empty());
	CHECK_SCENE(rig);
}

TEST(clearing_destroys_every_node_and_the_scene_can_be_used_again) {
	Rig rig;
	Rng rng(51);
	rig.load(scatter(rng, 1, 300, 0, 0, 400, 250));
	CHECK(rig.drain() > 0);
	CHECK(!rig.port.nodes.empty());
	rig.cam.zoom = 0.05;
	CHECK(rig.drain() > 0);
	CHECK(!rig.port.cells.empty());
	rig.scene->clear();
	CHECK(rig.port.nodes.empty());
	CHECK(rig.port.cells.empty());
	CHECK_EQ(rig.scene->itemCount(), 0u);
	CHECK_EQ(rig.scene->nodeCount(), 0u);
	CHECK(rig.port.violations.empty());
	rig.cam.zoom = 1.0;
	rig.scene->requestRebuild();
	CHECK(rig.drain() > 0);
	CHECK(!rig.port.nodes.empty());
	CHECK_SCENE(rig);
}

TEST(destroying_the_scene_does_not_call_the_port) {
	Rig rig;
	rig.load(row(1, 10, 0, 30, 0));
	CHECK(rig.drain() > 0);
	CHECK_EQ(rig.port.nodes.size(), 10u);
	rig.scene.reset();
	CHECK_EQ(rig.port.destroys, 0u);  // the owner clears before the port goes away
	CHECK_EQ(rig.port.nodes.size(), 10u);
}

TEST(level_bounds_are_cached_between_refreshes_and_ignore_strays) {
	SceneConfig cfg;
	cfg.boundsRefreshMs = 250.0;
	cfg.outlierFraction = 0.01;
	Rig rig(cfg);
	rig.load(row(1, 500, 0, 30, 15));
	CHECK(rig.drain() > 0);
	const Rect a = rig.scene->levelBounds(1000.0, rig.state);
	CHECK(!a.isEmpty());
	CHECK(a.x1 > 14000.0 && a.x1 < 15200.0);
	rig.create({record(900, 50000, 15)});  // one stray object (0.2 % of the objects) is ignored
	rig.flush();
	CHECK(rig.drain() > 0);
	const Rect b = rig.scene->levelBounds(1300.0, rig.state);
	CHECK(b.x1 < 16000.0);
	rig.create(row(1000, 100, 60000, 30, 15));  // a real extension (17 % of the objects) is not
	rig.flush();
	CHECK(rig.drain() > 0);
	CHECK(rig.scene->levelBounds(1400.0, rig.state) == b);  // but is picked up at most every 250 ms ...
	const Rect c = rig.scene->levelBounds(1600.0, rig.state);
	CHECK(c.x1 > 60000.0);                       // ... and then it is
	CHECK(rig.scene->levelBounds(1650.0, rig.state) == c);  // nothing changed, nothing recomputed
}

TEST(during_a_rebuild_the_bounds_are_the_new_levels_and_the_old_ones_are_never_reported) {
	SceneConfig cfg;
	cfg.frameBudgetMs = 0.0;
	cfg.minOpsPerFrame = 10;
	cfg.boundsRefreshMs = 250.0;
	Rig rig(cfg);
	rig.load(row(1, 500, 0, 30, 15));  // level A: x = 0 .. 14970
	int guard = 0;
	while (!rig.frame().idle && ++guard < 100000) {}
	const Rect a = rig.scene->levelBounds(1000.0, rig.state);
	CHECK(a.x1 > 14000.0 && a.x1 < 15200.0);
	// a seek to level B (x = 50000 ..): nobody has looked at the scene yet
	rig.state.objects.clear();
	for (const ObjectRecord& r : row(1, 700, 50000, 30, 15)) rig.state.objects[r.rid] = r;
	rig.scene->requestRebuild();
	const Rect b = rig.scene->levelBounds(1010.0, rig.state);
	CHECK(b.x0 >= 49000.0 && b.x1 > 70000.0);
	CHECK(b == stateExtent(rig.state, rig.cfg.index, rig.cfg.outlierFraction));
	// and during the rebuild, frame after frame (the index holds old and new objects until the sweep is done)
	int frames = 0;
	bool wrong = false;
	for (; frames < 2000; ++frames) {
		const bool idle = rig.frame().idle;
		rig.clock.now += 16.0;
		if (!(rig.scene->levelBounds(1020.0 + 16.0 * frames, rig.state) == b)) wrong = true;
		if (idle) break;
	}
	CHECK(!wrong);
	CHECK(frames > 5);
	// afterwards the index says the same
	const Rect later = rig.scene->levelBounds(1020.0 + 16.0 * frames + 1000.0, rig.state);
	CHECK(later == b);
}

TEST(a_jump_of_the_replay_makes_the_bounds_current_at_once_even_before_the_scene_has_caught_up) {
	SceneConfig cfg;
	cfg.boundsRefreshMs = 250.0;
	cfg.outlierFraction = 0.0;
	Rig rig(cfg);
	rig.load(row(1, 100, 0, 30, 15));  // x = 0 .. 2970
	CHECK(rig.drain() > 0);
	const Rect a = rig.scene->levelBounds(1000.0, rig.state);
	CHECK(a.x1 < 3200.0);
	// a jump that adds a distant part of the level, arriving as plain changes (not a rebuild); the scene has not done a frame
	rig.create(row(500, 100, 40000, 30, 15));
	rig.flush();
	CHECK(rig.scene->levelBounds(1010.0, rig.state) == a);  // without a jump the answer is the cached one, up to 250 ms old
	rig.scene->noteJump();
	const Rect b = rig.scene->levelBounds(1020.0, rig.state);
	CHECK(b.x1 > 42000.0);
	CHECK(b == stateExtent(rig.state, rig.cfg.index, rig.cfg.outlierFraction));
	CHECK(rig.scene->levelBounds(1030.0, rig.state) == b);  // and it is cached again
	CHECK(rig.drain() > 0);
	CHECK(rig.scene->levelBounds(1100.0, rig.state) == b);
	CHECK(rig.scene->levelBounds(2000.0, rig.state) == b);  // the index, once it has caught up, agrees
}

TEST(an_unusable_camera_or_viewport_is_survived) {
	Rig rig;
	rig.load(row(1, 30, 0, 30, 0));
	const double nan = std::numeric_limits<double>::quiet_NaN();
	rig.cam = Camera{Vec2{nan, nan}, nan};
	CHECK(rig.drain() > 0);  // replaced by a camera at the origin with zoom 1
	CHECK_EQ(rig.port.violations.size(), 0u);
	rig.cam = Camera{Vec2{0, 0}, -2.0};
	rig.frame();
	rig.cam = Camera{Vec2{0, 0}, 1.0};
	rig.vp = Size{0, 0};
	rig.frame();  // keeps the last good viewport
	rig.vp = Size{-5, 20};
	rig.frame();
	CHECK_EQ(rig.scene->index().selfCheck(), std::string());
	rig.vp = Size{400, 300};
	CHECK(rig.drain() > 0);
	CHECK_SCENE(rig);
}

// ---------------------------------------------------------------------------------------------------------------------
// the property: whatever happens, the scene ends up exactly where the state is
// ---------------------------------------------------------------------------------------------------------------------

namespace {

ObjectRecord randomRecord(Rng& rng, ObjectId rid, float span) {
	ObjectRecord r = record(rid, (static_cast<float>(rng.below(20001)) / 10000.0f - 1.0f) * span, (static_cast<float>(rng.below(20001)) / 10000.0f - 1.0f) * span * 0.15f,
		static_cast<std::uint32_t>(1 + rng.below(40)));
	if (rng.chance(0.15)) r.rotation = static_cast<float>(15 * rng.range(0, 23));
	if (rng.chance(0.1)) r.scaleX = 0.25f * static_cast<float>(rng.range(1, 60));
	if (rng.chance(0.1)) r.scaleY = 0.25f * static_cast<float>(rng.range(1, 60));
	if (rng.chance(0.1)) r.flags = static_cast<std::uint32_t>(rng.below(4));
	if (rng.chance(0.2)) r.zLayer = rng.range(-3, 5);
	if (rng.chance(0.2)) r.zOrder = rng.range(-20, 20);
	if (rng.chance(0.3)) r.colorBase = static_cast<std::uint32_t>(rng.range(0, 5));
	if (rng.chance(0.01)) r.x = std::numeric_limits<float>::quiet_NaN();
	if (rng.chance(0.005)) r.scaleY = std::numeric_limits<float>::infinity();
	return r;
}

} // namespace

TEST(the_scene_equals_the_state_after_any_mix_of_edits_camera_moves_zooms_and_rebuilds) {
	const int seeds = vt::runs(14);
	for (int seed = 1; seed <= seeds; ++seed) {
		if (vt::onlySeed() >= 0 && seed != vt::onlySeed()) continue;
		Rng rng(static_cast<std::uint64_t>(seed) * 7919);
		SceneConfig cfg;
		cfg.maxNodes = rng.chance(0.3) ? 150 : 100000;
		cfg.frameBudgetMs = rng.chance(0.5) ? 0.5 : 4.0;
		cfg.minOpsPerFrame = static_cast<std::size_t>(rng.range(2, 40));
		cfg.maxCellQuads = rng.chance(0.3) ? 60 : 3000;
		if (rng.chance(0.3)) cfg.index.cellSize = 77.0;
		Rig rig(cfg);
		if (rng.chance(0.6)) {
			rig.port.createCost = 0.03;
			rig.port.updateCost = 0.02;
			rig.port.destroyCost = 0.02;
		}
		const float span = rng.chance(0.5) ? 1500.0f : 12000.0f;
		std::vector<ObjectRecord> initial;
		for (int i = 0; i < static_cast<int>(rng.below(500)); ++i) initial.push_back(randomRecord(rng, static_cast<ObjectId>(1 + i), span));
		rig.load(initial);
		ObjectId nextRid = 10000;
		rig.vp = Size{static_cast<double>(rng.range(150, 900)), static_cast<double>(rng.range(100, 600))};
		auto randomCamera = [&] {
			rig.cam.center = Vec2{(static_cast<double>(rng.below(20001)) / 10000.0 - 1.0) * span, (static_cast<double>(rng.below(20001)) / 10000.0 - 1.0) * span * 0.15};
			rig.cam.zoom = std::exp(std::log(0.004) + std::log(2.0 / 0.004) * static_cast<double>(rng.below(10001)) / 10000.0);
		};
		randomCamera();
		std::string failure, log;  // log: what the steps were (e edits, c camera, m small move, k colours, s seek, f frames, v verify)
		for (int step = 0; step < 70 && failure.empty(); ++step) {
			const auto roll = rng.below(100);
			log += roll < 35 ? 'e' : roll < 50 ? 'c' : roll < 60 ? 'm' : roll < 65 ? 'x' : 'f';  // x: colours or a seek
			if (roll < 35) {  // some edits
				for (int e = static_cast<int>(1 + rng.below(4)); e > 0; --e) {
					std::vector<ObjectId> rids;
					for (const auto& [rid, rec] : rig.state.objects) rids.push_back(rid);
					const auto pick = [&] { return rids[rng.below(rids.size())]; };
					const auto kind = rng.below(5);
					if (kind == 0 || rids.empty()) {
						std::vector<ObjectRecord> recs;
						for (auto n = 1 + rng.below(30); n > 0; --n) recs.push_back(randomRecord(rng, nextRid++, span));
						rig.create(recs, rng.chance(0.3) ? gdtl::CreateOrigin::Pasted : gdtl::CreateOrigin::Placed);
					} else if (kind == 1) {
						std::vector<ObjectRecord> recs;
						std::set<ObjectId> seen;
						for (auto n = 1 + rng.below(rng.chance(0.1) ? rids.size() : 8); n > 0; --n) {
							ObjectRecord r = randomRecord(rng, pick(), span);
							if (!seen.insert(r.rid).second) continue;
							recs.push_back(r);
						}
						transform(rig, recs, gdtl::col::kX | gdtl::col::kY | gdtl::col::kRotation | gdtl::col::kScaleX | gdtl::col::kScaleY | gdtl::col::kFlags);
					} else if (kind == 2) {
						std::vector<ObjectId> ids;
						std::set<ObjectId> seen;
						for (auto n = 1 + rng.below(6); n > 0; --n)
							if (seen.insert(pick()).second) ids.push_back(*seen.rbegin());
						rig.erase(ids);
					} else if (kind == 3) {
						rig.recolor(pick(), static_cast<std::uint32_t>(rng.range(0, 5)));
					} else {
						gdtl::ObjectsPropertyChanged p;
						p.columns = gdtl::col::kKey | gdtl::col::kZLayer | gdtl::col::kZOrder;
						ObjectRecord r = randomRecord(rng, pick(), span);
						p.objects.push_back(r);
						rig.apply(std::move(p));
					}
				}
				rig.flush();
			} else if (roll < 50) {
				randomCamera();
			} else if (roll < 60) {  // a small camera move or zoom
				rig.cam.center.x += (static_cast<double>(rng.below(2001)) / 1000.0 - 1.0) * 200.0 / rig.cam.zoom;
				if (rng.chance(0.5)) rig.cam.zoom = (std::min)(2.0, (std::max)(0.004, rig.cam.zoom * (0.7 + static_cast<double>(rng.below(1001)) / 1666.0)));
			} else if (roll < 65) {
				if (rng.chance(0.5)) {  // the level's colours change
					rig.state.settings["kS38"] = rng.chance(0.5) ? kColours : "1_0_2_255_3_255_6_1|1_9_2_9_3_9_6_2";
					ColorTable t;
					t.load(rig.state.settings);
					rig.scene->setColors(t);
				} else {  // a seek: the state is replaced
					for (auto& [rid, rec] : rig.state.objects)
						if (rng.chance(0.4)) rec.x += 30.0f;
					for (auto it = rig.state.objects.begin(); it != rig.state.objects.end();) it = rng.chance(0.2) ? rig.state.objects.erase(it) : std::next(it);
					for (int i = 0; i < 20; ++i) {
						const ObjectRecord r = randomRecord(rng, nextRid++, span);
						rig.state.objects[r.rid] = r;
					}
					rig.pending.clear();
					rig.scene->requestRebuild();
				}
			} else {
				for (int f = static_cast<int>(1 + rng.below(4)); f > 0; --f) {  // a few frames, not necessarily enough to finish
					rig.frame();
					rig.clock.now += 16.0;
					if (!rig.port.violations.empty()) failure = "port contract: " + rig.port.violations.front();
					if (rig.scene->nodeCount() != rig.port.nodes.size()) failure = "nodeCount differs from the port";
					if (rig.scene->nodeCount() > cfg.maxNodes) failure = "more nodes than the cap";
					if (const std::string e = rig.scene->index().selfCheck(); !e.empty()) failure = "index: " + e;
				}
			}
			if (rng.chance(0.25) && failure.empty()) {
				log += 'v';
				if (rig.drain() < 0) failure = "the scene did not become idle";
				else failure = checkScene(rig);
			}
		}
		if (failure.empty()) {
			log += 'V';
			if (rig.drain() < 0) failure = "the scene did not become idle at the end";
			else failure = checkScene(rig);
		}
		if (!failure.empty()) {
			failure += "\n      scene: " + rig.scene->debugState() + "\n      steps: " + log;
			{
				char b2[400];
				const Rect& rz = rig.scene->releaseZone();
				std::snprintf(b2, sizeof b2, "\n      camera (%.1f, %.1f) zoom %.4f, release zone [%.1f %.1f %.1f %.1f]", rig.cam.center.x, rig.cam.center.y, rig.cam.zoom, rz.x0, rz.y0, rz.x1, rz.y1);
				failure += b2;
				for (Slot sl = 0; sl < rig.scene->index().slotCount(); ++sl) {
					const Item& it = rig.scene->index().item(sl);
					if (!it.live || it.node == kNoNode) continue;
					if (rz.intersects(it.rect())) continue;
					std::snprintf(b2, sizeof b2, "\n      node outside the release zone: rid %llu at (%.1f, %.1f) cell (%d, %d) where %d nodeLod %d", static_cast<unsigned long long>(it.rid), static_cast<double>(it.x), static_cast<double>(it.y), it.cx, it.cy, static_cast<int>(it.where), static_cast<int>(it.nodeLod));
					failure += b2;
				}
			}
			char buf[160];
			std::snprintf(buf, sizeof buf, "seed %d (maxNodes %zu, budget %.1f ms, minOps %zu, cell %.0f, viewport %.0fx%.0f, zoom %.4f): ", seed, cfg.maxNodes, cfg.frameBudgetMs, cfg.minOpsPerFrame,
				cfg.index.cellSize, rig.vp.w, rig.vp.h, rig.cam.zoom);
			th::report(__FILE__, __LINE__, std::string(buf) + failure);
		}
		++th::checks();
	}
}
