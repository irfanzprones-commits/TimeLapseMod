// TEST SCAFFOLDING for the Phase 5 replay-view tests. Nothing here is part of the mod.
//
//   FakePort    an IScenePort that only records what it is told (and checks that it is told sensibly: no update or destroy of a
//               node that does not exist, never two nodes for one object, never a node at level of detail Cell). It can charge
//               a made-up clock for every call, which is how the frame budget is tested.
//   Rig         a SceneController on a FakePort, with a replay state the test edits by hand and a camera the test moves.
//   checkScene  the independent oracle: after the scene is idle, is what the port shows exactly what the replay state says?
//               It recomputes everything from the state alone (items, which objects need a node, the aggregate layer).
#pragma once
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include "core/gdtl/state.hpp"
#include "core/replay/changes.hpp"
#include "core/view/scene.hpp"
#include "core/view/view.hpp"
#include "harness.hpp"
#include "rng.hpp"

namespace vt {

// How many more random runs than usual to make: the environment variable LTL_FUZZ_SCALE (default 1), for a long overnight hunt.
// Instrumented builds (sanitizers) run fewer: the same cases, thinner.
inline int fuzzScale() {
	static const int scale = [] {
		const char* e = std::getenv("LTL_FUZZ_SCALE");
		const int v = e ? std::atoi(e) : 1;
		return v > 0 ? v : 1;
	}();
	return scale;
}
inline int instrumentedThin() {
#if defined(__SANITIZE_THREAD__)
	return 6;
#elif defined(__SANITIZE_ADDRESS__)
	return 3;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
	return 6;
#elif __has_feature(address_sanitizer)
	return 3;
#else
	return 1;
#endif
#else
	return 1;
#endif
}
// LTL_FUZZ_ONLY=<seed>: run only that seed of a random test (to look at a failure the long hunt found).
inline int onlySeed() {
	static const int seed = [] {
		const char* e = std::getenv("LTL_FUZZ_ONLY");
		return e ? std::atoi(e) : -1;
	}();
	return seed;
}
// `n` runs normally, scaled by LTL_FUZZ_SCALE and thinned for instrumented builds (never fewer than 2).
inline int runs(int n) { return (std::max)(2, n * fuzzScale() / instrumentedThin()); }

using namespace ltl;
using namespace ltl::view;
using gdtl::ObjectId;
using gdtl::ObjectRecord;

struct FakeClock {
	double now = 0.0;
};

struct FakePort final : IScenePort {
	FakeClock* clock = nullptr;  // when set, every call advances it by its cost
	double createCost = 0.0, updateCost = 0.0, destroyCost = 0.0, cellsCostPerQuad = 0.0;
	bool failCreates = false;

	std::unordered_map<NodeId, ObjectVisual> nodes;
	std::unordered_map<ObjectId, NodeId> byRid;
	NodeId next = 1;
	std::vector<CellQuad> cells;
	std::vector<HighlightQuad> highlights;
	Camera camera;
	Size viewport;
	bool viewSet = false;
	Rgb background;
	bool backgroundSet = false;
	std::uint64_t creates = 0, updates = 0, destroys = 0, cellCalls = 0, highlightCalls = 0, viewCalls = 0;
	std::vector<std::string> violations;  // contract breaches
	std::size_t peakNodes = 0;

	void charge(double ms) const {
		if (clock) clock->now += ms;
	}
	void breach(const std::string& s) {
		if (violations.size() < 20) violations.push_back(s);
	}

	NodeId createObject(const ObjectVisual& v) override {
		++creates;
		charge(createCost);
		if (failCreates) return kNoNode;
		if (v.lod == Lod::Cell) breach("createObject at level of detail Cell");
		if (byRid.count(v.rid)) breach("a second node for object " + std::to_string(v.rid));
		const NodeId id = next++;
		nodes[id] = v;
		byRid[v.rid] = id;
		peakNodes = (std::max)(peakNodes, nodes.size());
		return id;
	}
	void updateObject(NodeId id, const ObjectVisual& v) override {
		++updates;
		charge(updateCost);
		const auto it = nodes.find(id);
		if (it == nodes.end()) {
			breach("updateObject of an unknown node");
			return;
		}
		if (it->second.rid != v.rid) breach("updateObject changed the object of a node");
		if (v.lod == Lod::Cell) breach("updateObject at level of detail Cell");
		it->second = v;
	}
	void destroyObject(NodeId id) override {
		++destroys;
		charge(destroyCost);
		const auto it = nodes.find(id);
		if (it == nodes.end()) {
			breach("destroyObject of an unknown node");
			return;
		}
		byRid.erase(it->second.rid);
		nodes.erase(it);
	}
	void setCells(const CellQuad* q, std::size_t n) override {
		++cellCalls;
		charge(cellsCostPerQuad * static_cast<double>(n));
		cells.assign(q, q + n);
	}
	void setHighlights(const HighlightQuad* q, std::size_t n) override {
		++highlightCalls;
		highlights.assign(q, q + n);
	}
	void setView(const Camera& c, Size vp) override {
		++viewCalls;
		camera = c;
		viewport = vp;
		viewSet = true;
	}
	void setBackground(Rgb c) override {
		background = c;
		backgroundSet = true;
	}
};

inline ObjectRecord record(ObjectId rid, float x, float y, std::uint32_t key = 1) {
	ObjectRecord r;
	r.rid = rid;
	r.key = key;
	r.x = x;
	r.y = y;
	return r;
}

struct Rig {
	FakeClock clock;
	FakePort port;
	BlockMetrics metrics;
	gdtl::State state;
	SceneConfig cfg;
	std::unique_ptr<SceneController> scene;
	Camera cam{Vec2{0, 0}, 1.0};
	Size vp{400, 300};
	replay::ChangeSet pending;
	std::uint64_t actions = 0;

	explicit Rig(const SceneConfig& c = SceneConfig{}) : cfg(c) {
		port.clock = &clock;
		scene = std::make_unique<SceneController>(port, metrics, cfg, [this] { return clock.now; });
	}

	// ---- editing the replay state the way the engine does: note the event against the state before it, then apply it ----
	void apply(gdtl::EventPayload p) {
		gdtl::Event e{0, ++actions, std::move(p)};
		pending.noteEvent(state, e);
		state.apply(e);
	}
	void create(std::vector<ObjectRecord> recs, gdtl::CreateOrigin origin = gdtl::CreateOrigin::Placed) {
		gdtl::ObjectsCreated c;
		c.origin = origin;
		c.objects = std::move(recs);
		apply(std::move(c));
	}
	void move(ObjectId rid, float x, float y) {
		gdtl::ObjectsTransformed t;
		t.columns = gdtl::col::kX | gdtl::col::kY;
		ObjectRecord r;
		r.rid = rid;
		r.x = x;
		r.y = y;
		t.objects.push_back(r);
		apply(std::move(t));
	}
	void recolor(ObjectId rid, std::uint32_t channel) {
		gdtl::ObjectsPropertyChanged p;
		p.columns = gdtl::col::kColorBase;
		ObjectRecord r;
		r.rid = rid;
		r.colorBase = channel;
		p.objects.push_back(r);
		apply(std::move(p));
	}
	void erase(std::vector<ObjectId> ids) {
		gdtl::ObjectsDeleted d;
		d.ids = std::move(ids);
		apply(std::move(d));
	}
	// Hands what the "engine" changed to the scene.
	void flush() {
		scene->ingest(pending);
		pending.clear();
	}
	// A state loaded without events (a restored keyframe): the scene reads it all.
	void load(std::vector<ObjectRecord> recs) {
		for (ObjectRecord& r : recs) state.objects[r.rid] = r;
		scene->requestRebuild();
	}

	SceneFrame frame() { return scene->update(state, cam, vp); }

	// Frames until the scene is idle (-1 if it is not after `maxFrames`). With no cost model the clock never advances, so the
	// budget never runs out and one frame does everything that is waiting; with one, this takes as many frames as it takes.
	int drain(int maxFrames = 100000) {
		for (int i = 1; i <= maxFrames; ++i) {
			if (frame().idle) return i;
			clock.now += 16.0;
		}
		return -1;
	}
};

// ---------------------------------------------------------------------------------------------------------------------
// the oracle
// ---------------------------------------------------------------------------------------------------------------------

inline std::uint32_t bitsOf(float f) { return std::bit_cast<std::uint32_t>(f); }

inline bool drawableRec(const ObjectRecord& r) {
	return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.rotation) && std::isfinite(r.scaleX) && std::isfinite(r.scaleY);
}

inline std::int32_t floorDiv(std::int32_t a, std::int32_t b) {
	std::int32_t q = a / b;
	if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
	return q;
}

struct CheckOptions {
	bool requireIdle = true;
	bool checkLayer = true;
};

// What the oracle looks at: a scene, the port it draws on, the replay state it should show, and the camera of its last frame.
struct SceneProbe {
	const SceneController& sc;
	const FakePort& port;
	const gdtl::State& state;
	Camera cam;
	Size vp;
};

// "" when what the port shows is exactly what the replay state says, else the first thing that is wrong. The scene must be
// idle (it has caught up) and `cam` / `vp` must be what the last frame was given.
inline std::string checkSceneOf(const SceneProbe& rig, const CheckOptions& opt = {}) {
	const SceneController& sc = rig.sc;
	const ItemIndex& ix = sc.index();
	char buf[256];
	if (!rig.port.violations.empty()) return "port contract: " + rig.port.violations.front();
	if (const std::string e = ix.selfCheck(); !e.empty()) return "index: " + e;
	if (opt.requireIdle && !sc.idle()) return "the scene is not idle";

	// 1. every object of the state has an item with exactly its fields, and there is nothing else
	if (ix.size() != rig.state.objects.size()) {
		std::snprintf(buf, sizeof buf, "the scene knows %zu objects, the state has %zu", ix.size(), rig.state.objects.size());
		return buf;
	}
	ColorTable colors;
	colors.load(rig.state.settings);
	for (const auto& [rid, rec] : rig.state.objects) {
		const Slot s = ix.find(rid);
		if (s == kNoSlot) return "object " + std::to_string(rid) + " has no item";
		const Item& it = ix.item(s);
		std::string which;
		if (it.key != rec.key) which += " key";
		if (bitsOf(it.x) != bitsOf(rec.x)) which += " x";
		if (bitsOf(it.y) != bitsOf(rec.y)) which += " y";
		if (bitsOf(it.rotation) != bitsOf(rec.rotation)) which += " rotation";
		if (bitsOf(it.scaleX) != bitsOf(rec.scaleX)) which += " scaleX";
		if (bitsOf(it.scaleY) != bitsOf(rec.scaleY)) which += " scaleY";
		if (it.flags != rec.flags) which += " flags";
		if (it.zLayer != rec.zLayer) which += " zLayer";
		if (it.zOrder != rec.zOrder) which += " zOrder";
		if (it.colorBase != rec.colorBase) which += " colorBase";
		if (!which.empty()) return "item " + std::to_string(rid) + " differs from the state in:" + which;
		if (!(it.color == colors.resolve(rec.colorBase))) return "item " + std::to_string(rid) + " has the wrong colour";
		if ((it.where != Where::Nowhere) != drawableRec(rec)) return "item " + std::to_string(rid) + ": wrong drawable-ness";
	}

	// 2. nodes: the right objects have them, and the port shows them as the scene computes
	const Lod lod = sc.lod();
	const CellRange& releaseRange = sc.releaseCells();
	std::size_t withNode = 0, wanted = 0;
	for (Slot s = 0; s < ix.slotCount(); ++s) {
		const Item& it = ix.item(s);
		if (!it.live) continue;
		const bool want = it.where != Where::Nowhere && lod != Lod::Cell && it.rect().intersects(sc.keepZone());
		if (want) ++wanted;
		if (it.node != kNoNode) {
			++withNode;
			if (lod == Lod::Cell) return "a node exists at level of detail Cell";
			if (it.where == Where::Nowhere) return "an undrawable object has a node";
			const bool inside = it.where == Where::Big ? it.rect().intersects(sc.releaseZone()) : releaseRange.contains(it.cx, it.cy);
			if (!inside) return "object " + std::to_string(it.rid) + " has a node but is far outside the view";
			const auto pn = rig.port.nodes.find(it.node);
			if (pn == rig.port.nodes.end()) return "object " + std::to_string(it.rid) + ": the port has no such node";
			const ObjectVisual want_ = sc.visualOf(it, lod);
			const ObjectVisual& got = pn->second;
			if (got.rid != want_.rid || got.key != want_.key || bitsOf(got.x) != bitsOf(want_.x) || bitsOf(got.y) != bitsOf(want_.y) ||
			    bitsOf(got.rotation) != bitsOf(want_.rotation) || bitsOf(got.scaleX) != bitsOf(want_.scaleX) || bitsOf(got.scaleY) != bitsOf(want_.scaleY) ||
			    got.flipX != want_.flipX || got.flipY != want_.flipY || got.zLayer != want_.zLayer || got.zOrder != want_.zOrder || !(got.color == want_.color) ||
			    got.lod != want_.lod || bitsOf(got.width) != bitsOf(want_.width) || bitsOf(got.height) != bitsOf(want_.height))
				return "object " + std::to_string(it.rid) + ": the node shows something else than the state";
		}
	}
	if (withNode != rig.port.nodes.size()) return "the port holds " + std::to_string(rig.port.nodes.size()) + " nodes, the scene counts " + std::to_string(withNode);
	if (withNode != sc.nodeCount()) return "nodeCount() is wrong";
	if (withNode > sc.config().maxNodes) return "more nodes than maxNodes";
	if (wanted <= sc.config().maxNodes) {
		// all that are wanted must be there (the others may be there too: they are inside the release zone)
		for (Slot s = 0; s < ix.slotCount(); ++s) {
			const Item& it = ix.item(s);
			if (it.live && it.node == kNoNode && it.where != Where::Nowhere && lod != Lod::Cell && it.rect().intersects(sc.keepZone()))
				return "object " + std::to_string(it.rid) + " is in view and has no node";
		}
	} else if (withNode != sc.config().maxNodes) {
		return "more objects want a node than the cap allows, yet the cap is not used";
	}

	// 3. the aggregate layer shows exactly what no node draws, in the view
	if (opt.checkLayer) {
		const bool capped = wanted > sc.config().maxNodes;
		if (lod != Lod::Cell && !capped) {
			if (!rig.port.cells.empty()) return "the aggregate layer is not empty although every object in view has a node";
		} else {
			const double C = sc.config().index.cellSize;
			const Rect view = visibleRect(rig.cam, rig.vp);
			const CellRange vr = ix.rangeOf(view);
			std::int32_t m = 1;
			if (!rig.port.cells.empty()) m = (std::max)(1, static_cast<std::int32_t>(std::lround(static_cast<double>(rig.port.cells.front().size) / C)));
			struct Acc {
				double area = 0, r = 0, g = 0, b = 0;
			};
			std::map<std::pair<std::int32_t, std::int32_t>, Acc> want;
			for (Slot s = 0; s < ix.slotCount(); ++s) {
				const Item& it = ix.item(s);
				if (!it.live || it.where == Where::Nowhere || it.node != kNoNode) continue;
				if (!vr.contains(it.cx, it.cy)) continue;
				Acc& a = want[{floorDiv(it.cx, m), floorDiv(it.cy, m)}];
				const double area = static_cast<double>(it.area);
				a.area += area;
				a.r += area * it.color.r;
				a.g += area * it.color.g;
				a.b += area * it.color.b;
			}
			std::size_t expected = 0;
			for (const auto& [key, a] : want)
				if (a.area > 1e-9) ++expected;
			if (expected != rig.port.cells.size()) {
				std::snprintf(buf, sizeof buf, "the aggregate layer has %zu squares, the objects without a node make %zu (merge factor %d)", rig.port.cells.size(), expected, m);
				return buf;
			}
			for (const CellQuad& q : rig.port.cells) {
				const double side = C * m;
				const auto gx = static_cast<std::int32_t>(std::floor(static_cast<double>(q.x) / side));
				const auto gy = static_cast<std::int32_t>(std::floor(static_cast<double>(q.y) / side));
				const auto it = want.find({gx, gy});
				if (it == want.end()) return "a square of the aggregate layer covers nothing";
				const Acc& a = it->second;
				if (std::fabs(static_cast<double>(q.size) - side) > 1e-3) return "an aggregate square has the wrong size";
				if (std::fabs(static_cast<double>(q.x) - (gx + 0.5) * side) > 1e-2 || std::fabs(static_cast<double>(q.y) - (gy + 0.5) * side) > 1e-2) return "an aggregate square is in the wrong place";
				const double cover = a.area / (side * side);
				const double alpha = (std::min)(1.0, (std::max)(sc.config().cellMinAlpha, cover * sc.config().cellAlphaGain));
				if (std::fabs(static_cast<double>(q.alpha) - alpha) > 1e-3) return "an aggregate square has the wrong opacity";
				const double r = a.r / a.area, g = a.g / a.area, b = a.b / a.area;
				if (std::fabs(q.color.r - r) > 1.01 || std::fabs(q.color.g - g) > 1.01 || std::fabs(q.color.b - b) > 1.01) return "an aggregate square has the wrong colour";
			}
		}
	}
	return {};
}

inline std::string checkScene(const Rig& rig, const CheckOptions& opt = {}) {
	return checkSceneOf(SceneProbe{*rig.scene, rig.port, rig.state, rig.cam, rig.vp}, opt);
}

#define CHECK_SCENE(rig) do { const std::string why_ = vt::checkScene(rig); ++th::checks(); if (!why_.empty()) th::report(__FILE__, __LINE__, "scene: " + why_); } while (0)

} // namespace vt
