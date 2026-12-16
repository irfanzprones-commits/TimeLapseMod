// Phase 5 tests: the item index (src/core/view/index.*): items, cells, big items, aggregates, node accounting, extent.
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include "view_rig.hpp"

using namespace ltl;
using namespace ltl::view;
using vt::record;
using gdtl::ObjectId;

namespace {
struct Ctx {
	ColorTable colors;
	BlockMetrics metrics;
	ItemIndex ix;
	explicit Ctx(const IndexConfig& c = IndexConfig{}) : ix(c) {}
	UpsertResult up(const gdtl::ObjectRecord& r, std::uint32_t gen = 1) { return ix.upsert(r, colors, metrics, gen); }
};
} // namespace

TEST(an_object_becomes_an_item_and_the_same_record_again_changes_nothing) {
	Ctx c;
	const UpsertResult a = c.up(record(1, 10, 20));
	CHECK(a.created && a.changed);
	CHECK_EQ(c.ix.size(), 1u);
	const Item& it = c.ix.item(a.slot);
	CHECK_EQ(it.x, 10.0f);
	CHECK_EQ(it.y, 20.0f);
	CHECK(it.where == Where::Cell);
	CHECK_EQ(it.halfW, 15.0f);
	CHECK_EQ(it.area, 900.0f);
	const UpsertResult b = c.up(record(1, 10, 20), 2);
	CHECK(!b.created && !b.changed);
	CHECK_EQ(b.slot, a.slot);
	CHECK_EQ(c.ix.item(a.slot).gen, 2u);  // even an unchanged item is stamped
	CHECK_EQ(c.ix.selfCheck(), std::string());
}

TEST(a_changed_record_moves_the_item_between_cells_and_keeps_the_aggregates_right) {
	Ctx c;
	c.up(record(1, 10, 10));
	c.up(record(2, 20, 20));
	CHECK_EQ(c.ix.occupiedCells(), 1u);
	const UpsertResult m = c.up(record(1, 500, 500));
	CHECK(m.changed && !m.created);
	CHECK_EQ(c.ix.occupiedCells(), 2u);
	CHECK_EQ(c.ix.selfCheck(), std::string());
	const Cell* origin = c.ix.findCell(0, 0);
	REQUIRE(origin != nullptr);
	CHECK_EQ(origin->all.count, 1u);
	CHECK_EQ(origin->all.area, 900.0);
	const Cell* far = c.ix.findCell(4, 4);
	REQUIRE(far != nullptr);
	CHECK_EQ(far->items.size(), 1u);
	// moving the last item out of a cell removes the cell
	c.up(record(2, 500, 500));
	CHECK(c.ix.findCell(0, 0) == nullptr);
	CHECK_EQ(c.ix.occupiedCells(), 1u);
	CHECK_EQ(c.ix.selfCheck(), std::string());
}

TEST(every_visual_field_counts_as_a_change) {
	Ctx c;
	gdtl::ObjectRecord base = record(1, 0, 0);
	c.up(base);
	auto changes = [&](auto&& edit) {
		gdtl::ObjectRecord r = base;
		edit(r);
		const bool ch = c.up(r).changed;
		c.up(base);  // back
		return ch;
	};
	CHECK(changes([](gdtl::ObjectRecord& r) { r.key = 2; }));
	CHECK(changes([](gdtl::ObjectRecord& r) { r.x = 1; }));
	CHECK(changes([](gdtl::ObjectRecord& r) { r.y = 1; }));
	CHECK(changes([](gdtl::ObjectRecord& r) { r.rotation = 45; }));
	CHECK(changes([](gdtl::ObjectRecord& r) { r.scaleX = 2; }));
	CHECK(changes([](gdtl::ObjectRecord& r) { r.scaleY = 2; }));
	CHECK(changes([](gdtl::ObjectRecord& r) { r.flags = gdtl::obj_flag::kFlipX; }));
	CHECK(changes([](gdtl::ObjectRecord& r) { r.zLayer = 3; }));
	CHECK(changes([](gdtl::ObjectRecord& r) { r.zOrder = -4; }));
	CHECK(!changes([](gdtl::ObjectRecord& r) { r.colorBase = 5; }));  // an undefined channel is white, like channel 0: nothing to redraw
	CHECK(!changes([](gdtl::ObjectRecord& r) { r.colorDetail = 5; }));
	CHECK(!changes([](gdtl::ObjectRecord& r) { r.props.push_back(gdtl::Prop{57, std::int64_t{3}}); }));
	ColorTable red;
	red.load({{"kS38", "1_255_2_0_3_0_6_5"}});
	Ctx d;
	d.colors = red;
	d.up(base);
	gdtl::ObjectRecord r5 = base;
	r5.colorBase = 5;
	CHECK(d.up(r5).changed);  // channel 5 is red: a different colour
}

TEST(negative_coordinates_use_floor_cells) {
	Ctx c;
	CHECK_EQ(c.ix.cellOf(0.0), 0);
	CHECK_EQ(c.ix.cellOf(119.99), 0);
	CHECK_EQ(c.ix.cellOf(120.0), 1);
	CHECK_EQ(c.ix.cellOf(-0.01), -1);
	CHECK_EQ(c.ix.cellOf(-120.0), -1);
	CHECK_EQ(c.ix.cellOf(-120.01), -2);
	const UpsertResult u = c.up(record(1, -1, -121));
	CHECK_EQ(c.ix.item(u.slot).cx, -1);
	CHECK_EQ(c.ix.item(u.slot).cy, -2);
	const CellRange r = c.ix.rangeOf(Rect{-130, -10, 130, 10});
	CHECK(r == (CellRange{-2, -1, 1, 0}));
}

TEST(huge_and_infinite_coordinates_do_not_overflow_cell_numbers) {
	Ctx c;
	const double inf = std::numeric_limits<double>::infinity();
	CHECK_EQ(c.ix.cellOf(inf), 2000000000);
	CHECK_EQ(c.ix.cellOf(-inf), -2000000000);
	CHECK_EQ(c.ix.cellOf(std::numeric_limits<double>::quiet_NaN()), -2000000000);
	CHECK_EQ(c.ix.cellOf(1e300), 2000000000);
	const UpsertResult u = c.up(record(1, 3.0e38f, -3.0e38f));
	CHECK(u.created);
	CHECK(c.ix.item(u.slot).where == Where::Cell);
	CHECK_EQ(c.ix.selfCheck(), std::string());
	const CellRange r = c.ix.rangeOf(Rect{-1e300, -1e300, 1e300, 1e300});
	CHECK(r.cx0 == -2000000000 && r.cx1 == 2000000000);
	CHECK(r.cellCount() > 0);
}

TEST(bigger_objects_are_listed_apart_and_still_count_in_the_cell_of_their_centre) {
	Ctx c;
	gdtl::ObjectRecord big = record(1, 1000, 1000);
	big.scaleX = 10;  // 300 units wide: bigger than 240
	const UpsertResult u = c.up(big);
	CHECK(c.ix.item(u.slot).where == Where::Big);
	CHECK_EQ(c.ix.bigItems().size(), 1u);
	const Cell* cell = c.ix.findCell(8, 8);
	REQUIRE(cell != nullptr);
	CHECK(cell->items.empty());
	CHECK_EQ(cell->all.count, 1u);
	CHECK_EQ(cell->all.area, 300.0 * 30.0);
	// a small one in the same cell is listed in the cell
	c.up(record(2, 1000, 1000));
	CHECK_EQ(c.ix.findCell(8, 8)->items.size(), 1u);
	CHECK_EQ(c.ix.findCell(8, 8)->all.count, 2u);
	// shrinking the big one moves it from the big list to the cell
	big.scaleX = 1;
	c.up(big);
	CHECK(c.ix.bigItems().empty());
	CHECK_EQ(c.ix.findCell(8, 8)->items.size(), 2u);
	CHECK_EQ(c.ix.selfCheck(), std::string());
}

TEST(rotation_widens_the_bounding_box_and_not_the_area) {
	Ctx c;
	gdtl::ObjectRecord r = record(1, 0, 0);
	r.rotation = 45;
	const Item& it = c.ix.item(c.up(r).slot);
	CHECK(std::fabs(it.halfW - 15.0f * std::sqrt(2.0f)) < 1e-3f);
	CHECK(std::fabs(it.halfH - 15.0f * std::sqrt(2.0f)) < 1e-3f);
	CHECK_EQ(it.area, 900.0f);
	gdtl::ObjectRecord w = record(2, 0, 0);
	w.scaleX = 4;  // 120 x 30
	w.rotation = 90;
	const Item& jt = c.ix.item(c.up(w).slot);
	CHECK(std::fabs(jt.halfW - 15.0f) < 1e-3f);
	CHECK(std::fabs(jt.halfH - 60.0f) < 1e-3f);
	// flipped (negative) scales are the same size
	gdtl::ObjectRecord n = record(3, 0, 0);
	n.scaleX = -2;
	CHECK_EQ(c.ix.item(c.up(n).slot).halfW, 30.0f);
}

TEST(objects_with_non_finite_numbers_are_kept_but_are_in_no_cell_and_no_aggregate) {
	Ctx c;
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float inf = std::numeric_limits<float>::infinity();
	c.up(record(1, 10, 10));
	const UpsertResult a = c.up(record(2, nan, 5));
	const UpsertResult b = c.up(record(3, 5, inf));
	gdtl::ObjectRecord r = record(4, 5, 5);
	r.rotation = nan;
	const UpsertResult d = c.up(r);
	gdtl::ObjectRecord s = record(5, 5, 5);
	s.scaleY = -inf;
	const UpsertResult e = c.up(s);
	CHECK_EQ(c.ix.size(), 5u);
	for (const UpsertResult& u : {a, b, d, e}) CHECK(c.ix.item(u.slot).where == Where::Nowhere);
	CHECK_EQ(c.ix.findCell(0, 0)->all.count, 1u);
	CHECK_EQ(c.ix.selfCheck(), std::string());
	// the same NaN again is no change; a good value is
	CHECK(!c.up(record(2, nan, 5)).changed);
	const UpsertResult fixed = c.up(record(2, 7, 5));
	CHECK(fixed.changed && fixed.drawableChanged);
	CHECK(c.ix.item(fixed.slot).where == Where::Cell);
	CHECK_EQ(c.ix.findCell(0, 0)->all.count, 2u);
	// and back to broken
	const UpsertResult broken = c.up(record(2, nan, 5));
	CHECK(broken.changed && broken.drawableChanged);
	CHECK_EQ(c.ix.findCell(0, 0)->all.count, 1u);
	CHECK_EQ(c.ix.selfCheck(), std::string());
}

TEST(a_node_is_counted_in_its_cell_and_follows_its_item_when_it_moves) {
	Ctx c;
	const Slot s1 = c.up(record(1, 10, 10)).slot;
	const Slot s2 = c.up(record(2, 20, 20)).slot;
	c.ix.setNode(s1, 7, Lod::Full);
	const Cell* cell = c.ix.findCell(0, 0);
	CHECK_EQ(cell->smallNodes, 1u);
	CHECK_EQ(cell->withNode.count, 1u);
	CHECK_EQ(cell->withNode.area, 900.0);
	CHECK(cell->hasUnmaterialized());
	CHECK_EQ(c.ix.nodeCells().size(), 1u);
	c.ix.setNode(s2, 8, Lod::Full);
	CHECK(!c.ix.findCell(0, 0)->hasUnmaterialized());
	// moving the item with a node to another cell takes its node accounting along
	c.up(record(1, 700, 700));
	CHECK_EQ(c.ix.findCell(0, 0)->smallNodes, 1u);
	CHECK_EQ(c.ix.findCell(5, 5)->smallNodes, 1u);
	CHECK_EQ(c.ix.nodeCells().size(), 2u);
	CHECK_EQ(c.ix.item(s1).node, 7u);
	CHECK_EQ(c.ix.selfCheck(), std::string());
	// taking the node away again
	c.ix.setNode(s1, kNoNode, Lod::Full);
	CHECK_EQ(c.ix.nodeCells().size(), 1u);
	CHECK_EQ(c.ix.findCell(5, 5)->withNode.count, 0u);
	CHECK_EQ(c.ix.findCell(5, 5)->withNode.area, 0.0);
	CHECK_EQ(c.ix.selfCheck(), std::string());
}

TEST(a_node_of_a_big_item_counts_in_the_aggregates_but_not_in_the_cell_node_count) {
	Ctx c;
	gdtl::ObjectRecord big = record(1, 50, 50);
	big.scaleX = 10;
	const Slot s = c.up(big).slot;
	c.ix.setNode(s, 3, Lod::Box);
	const Cell* cell = c.ix.findCell(0, 0);
	CHECK_EQ(cell->smallNodes, 0u);
	CHECK_EQ(cell->withNode.count, 1u);
	CHECK(c.ix.nodeCells().empty());
	CHECK_EQ(c.ix.selfCheck(), std::string());
	c.ix.setNode(s, kNoNode, Lod::Box);
	CHECK_EQ(c.ix.findCell(0, 0)->withNode.count, 0u);
	CHECK_EQ(c.ix.selfCheck(), std::string());
}

TEST(an_item_that_becomes_undrawable_while_it_has_a_node_leaves_the_aggregates_cleanly) {
	Ctx c;
	const Slot s = c.up(record(1, 10, 10)).slot;
	c.ix.setNode(s, 4, Lod::Full);
	const UpsertResult u = c.up(record(1, std::numeric_limits<float>::quiet_NaN(), 10));
	CHECK(u.drawableChanged);
	CHECK(c.ix.findCell(0, 0) == nullptr);
	CHECK(c.ix.nodeCells().empty());
	CHECK_EQ(c.ix.item(s).node, 4u);  // the scene is told to release it (its job); the index only keeps the handle
	c.ix.setNode(s, kNoNode, Lod::Full);
	CHECK_EQ(c.ix.selfCheck(), std::string());
}

TEST(erasing_frees_the_slot_for_the_next_object) {
	Ctx c;
	const Slot a = c.up(record(1, 0, 0)).slot;
	const Slot b = c.up(record(2, 0, 0)).slot;
	CHECK(a != b);
	c.ix.erase(a);
	CHECK_EQ(c.ix.size(), 1u);
	CHECK_EQ(c.ix.find(1), kNoSlot);
	CHECK_EQ(c.ix.find(2), b);
	const UpsertResult n = c.up(record(3, 500, 0));
	CHECK_EQ(n.slot, a);  // reused
	CHECK_EQ(c.ix.slotCount(), 2u);
	CHECK(c.ix.item(n.slot).live);
	CHECK_EQ(c.ix.item(n.slot).rid, 3u);
	CHECK_EQ(c.ix.selfCheck(), std::string());
	c.ix.erase(a);
	c.ix.erase(a);  // erasing a dead slot is harmless
	CHECK_EQ(c.ix.size(), 1u);
	CHECK_EQ(c.ix.selfCheck(), std::string());
}

TEST(visiting_cells_by_lookup_and_by_scan_gives_the_same_cells) {
	Ctx c;
	Rng rng(7);
	for (ObjectId i = 1; i <= 400; ++i) c.up(record(i, static_cast<float>(rng.range(-3000, 3000)), static_cast<float>(rng.range(-3000, 3000))));
	for (int trial = 0; trial < 60; ++trial) {
		// a small range is visited by lookup, a range of the whole plane by scan; both must list exactly the occupied cells inside
		const double cx = rng.range(-3000, 3000), cy = rng.range(-3000, 3000), w = rng.range(10, 8000), h = rng.range(10, 8000);
		const CellRange range = c.ix.rangeOf(Rect{cx - w, cy - h, cx + w, cy + h});
		std::set<std::pair<int, int>> got;
		c.ix.forEachCell(range, [&](std::int32_t x, std::int32_t y, Cell&) { got.insert({x, y}); });
		std::set<std::pair<int, int>> want;
		for (Slot s = 0; s < c.ix.slotCount(); ++s) {
			const Item& it = c.ix.item(s);
			if (it.live && range.contains(it.cx, it.cy)) want.insert({it.cx, it.cy});
		}
		CHECK(got == want);
	}
	// the empty range visits nothing
	int n = 0;
	c.ix.forEachCell(CellRange{}, [&](std::int32_t, std::int32_t, Cell&) { ++n; });
	CHECK_EQ(n, 0);
}

TEST(the_extent_of_the_level_ignores_the_outliers_on_each_side) {
	Ctx c;
	for (ObjectId i = 0; i < 1000; ++i) c.up(record(i + 1, 15.0f + 30.0f * static_cast<float>(i % 100), 15.0f + 30.0f * static_cast<float>(i / 100)));
	// the block is 100 x 10 objects: x in [0, 3000], y in [0, 300]; cell precision is 120
	const Rect all = c.ix.extent(0.0);
	CHECK_EQ(all.x0, 0.0);
	CHECK_EQ(all.x1, 3000.0);  // the last object is at x = 2985: cell 24 (2880..2999)
	CHECK_EQ(all.y1, 360.0);   // the last row is at y = 285: cell 2
	c.up(record(5000, 90000, 40000));  // a stray object far away
	c.up(record(5001, -70000, -9000));
	const Rect wide = c.ix.extent(0.0);
	CHECK(wide.x1 > 90000.0 && wide.x0 < -69000.0 && wide.y1 > 40000.0 && wide.y0 < -8000.0);
	const Rect trimmed = c.ix.extent(0.01);  // 1 % of 1002 objects = 10 objects on each side: the strays are among them
	CHECK(trimmed.x1 < 4000.0 && trimmed.x0 >= -120.0 && trimmed.y1 < 600.0 && trimmed.y0 >= -120.0);
	// nothing to draw: no extent
	Ctx e;
	CHECK(e.ix.extent(0.0).isEmpty());
	e.up(record(1, std::numeric_limits<float>::quiet_NaN(), 0));
	CHECK(e.ix.extent(0.0).isEmpty());
	// a single object
	e.up(record(2, 15, 15));
	const Rect one = e.ix.extent(0.5);
	CHECK(one == (Rect{0, 0, 120, 120}));
}

TEST(the_extent_of_a_state_is_the_extent_of_an_index_holding_the_same_objects) {
	const float nan = std::numeric_limits<float>::quiet_NaN();
	for (int seed = 1; seed <= 25; ++seed) {
		Rng rng(static_cast<std::uint64_t>(seed) * 7001);
		IndexConfig cfg;
		if (rng.chance(0.4)) cfg.cellSize = 55.0;
		Ctx c(cfg);
		gdtl::State st;
		const auto n = rng.below(3000);
		for (std::uint64_t i = 0; i < n; ++i) {
			gdtl::ObjectRecord r = record(static_cast<ObjectId>(i + 1), (static_cast<float>(rng.below(200001)) / 100.0f - 1000.0f) * (rng.chance(0.02) ? 40.0f : 1.0f),
				static_cast<float>(rng.below(60001)) / 100.0f - 100.0f);
			if (rng.chance(0.02)) r.y = nan;
			if (rng.chance(0.05)) r.scaleX = static_cast<float>(rng.range(1, 60));
			st.objects[r.rid] = r;
			c.up(r);
		}
		for (const double f : {0.0, 0.002, 0.05, 0.3, 0.9}) {
			const Rect a = c.ix.extent(f), b = stateExtent(st, cfg, f);
			CHECK(a == b || (a.isEmpty() && b.isEmpty()));
		}
	}
	CHECK(stateExtent(gdtl::State{}, IndexConfig{}, 0.002).isEmpty());
}

TEST(the_index_matches_a_brute_force_model_after_random_operations) {
	for (std::uint64_t seed = 1; seed <= 12; ++seed) {
		Rng rng(seed * 977);
		IndexConfig cfg;
		cfg.cellSize = rng.chance(0.5) ? 120.0 : 37.0;
		cfg.bigUnits = rng.chance(0.5) ? 240.0 : 100.0;
		Ctx c(cfg);
		if (rng.chance(0.5)) c.colors.load({{"kS38", "1_255_2_0_3_0_6_3|1_0_2_255_3_0_6_4"}});
		std::map<ObjectId, gdtl::ObjectRecord> model;
		NodeId nextNode = 1;
		const float span = rng.chance(0.5) ? 800.0f : 20000.0f;
		for (int step = 0; step < 4000; ++step) {
			const ObjectId rid = 1 + rng.below(300);
			const auto roll = rng.below(100);
			if (roll < 50) {  // create or change
				gdtl::ObjectRecord r = record(rid, static_cast<float>(rng.range(-1000, 1000)) * span / 1000.0f, static_cast<float>(rng.range(-1000, 1000)) * span / 1000.0f);
				if (rng.chance(0.2)) r.scaleX = 0.25f * static_cast<float>(rng.range(1, 40));
				if (rng.chance(0.2)) r.scaleY = 0.25f * static_cast<float>(rng.range(1, 40));
				if (rng.chance(0.2)) r.rotation = static_cast<float>(rng.range(0, 359));
				if (rng.chance(0.3)) r.colorBase = static_cast<std::uint32_t>(rng.range(0, 5));
				if (rng.chance(0.03)) r.x = std::numeric_limits<float>::quiet_NaN();
				c.up(r);
				model[rid] = r;
				const Slot s = c.ix.find(rid);  // an item that became undrawable loses its node the way the scene does it
				if (c.ix.item(s).where == Where::Nowhere && c.ix.item(s).node != kNoNode) c.ix.setNode(s, kNoNode, Lod::Box);
			} else if (roll < 70) {  // delete (the scene releases the node first)
				const Slot s = c.ix.find(rid);
				if (s != kNoSlot) {
					if (c.ix.item(s).node != kNoNode) c.ix.setNode(s, kNoNode, Lod::Full);
					c.ix.erase(s);
				}
				model.erase(rid);
			} else if (roll < 90) {  // give or take a node
				const Slot s = c.ix.find(rid);
				if (s != kNoSlot && c.ix.item(s).where != Where::Nowhere) {
					if (c.ix.item(s).node == kNoNode) c.ix.setNode(s, nextNode++, Lod::Box);
					else c.ix.setNode(s, kNoNode, Lod::Box);
				}
			} else {  // an unchanged record
				const auto it = model.find(rid);
				if (it != model.end()) {
					const UpsertResult u = c.up(it->second);
					CHECK(!u.changed);
				}
			}
			if (step % 97 == 0) {
				const std::string why = c.ix.selfCheck();
				if (!why.empty()) {
					CHECK_EQ(why, std::string());
					return;
				}
			}
		}
		CHECK_EQ(c.ix.size(), model.size());
		CHECK_EQ(c.ix.selfCheck(), std::string());
	}
}
