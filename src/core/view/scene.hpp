// Pure logic: the scene controller of the replay view (design sec. 6.7 and the Phase 5 brief: isolated layer, culling, per-frame
// time budget). It turns "the replay state, plus what changed" into calls on an IScenePort. No GD headers.
//
//   engine ChangeSet  ->  ingest()  ->  [queues]  ->  update(): item index, sprites (nodes) for what is in view, an aggregate
//                                                     layer for everything that is too small or too many to draw one by one
//
// What it guarantees (each one is tested with a fake port against the replay state):
//   * Eventual consistency: once the scene is idle(), the index holds exactly the objects of the state with exactly their
//     fields, every object in view has a node that shows it (up to maxNodes), no object outside the view area has one, and the
//     aggregate layer holds exactly the area / colour of what has no node. While it is NOT idle it shows a mix of old and new,
//     never anything that did not exist in some recent state.
//   * A frame costs about frameBudgetMs of scene work however much is waiting (see FrameBudget); the work that did not fit
//     waits for the next frame. What is in view is done first (changes in view, then new nodes nearest the camera first, then
//     everything else).
//   * The number of nodes never exceeds maxNodes and the aggregate layer never holds more than about maxCellQuads squares, so
//     a 50,000 object level is as cheap to draw as a 500 object one while the view shows the same number of objects.
//   * It reads the replay state, never writes it, and never calls anything outside its port: the real editor cannot be touched.
//
// Level of detail is chosen from the zoom alone (one level for the whole view, with hysteresis so it does not flicker):
// Full (real sprites) -> Box (tinted squares) -> Cell (no node at all, only the aggregate layer).
#pragma once
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <string>
#include <vector>
#include "core/gdtl/state.hpp"
#include "core/replay/changes.hpp"
#include "core/view/budget.hpp"
#include "core/view/colors.hpp"
#include "core/view/geometry.hpp"
#include "core/view/index.hpp"
#include "core/view/metrics.hpp"
#include "core/view/port.hpp"

namespace ltl::view {

struct SceneConfig {
	IndexConfig index;
	double nominalObjectUnits = 30.0;  // the size the level of detail is chosen for (one block)
	double boxBelowPx = 7.0;           // an object that appears smaller than this (viewport points) is a Box ...
	double cellBelowPx = 2.5;          // ... smaller than this: part of the aggregate layer
	double lodHysteresis = 0.15;       // a level of detail is left only when the zoom is this much (fraction) past the threshold
	double keepMargin = 0.25;          // nodes are made for objects within the view grown by this fraction of its size
	double releaseMargin = 0.6;        // ... and released again outside the view grown by this fraction
	std::size_t maxNodes = 12000;
	bool aggregateWhileBuilding = true;  // cover objects that are still waiting for a node with aggregate squares
	std::size_t maxCellQuads = 3000;   // upper bound (approximately) for the squares of the aggregate layer
	double minCellPx = 3.0;            // aggregate squares are never smaller than this on screen (they merge instead)
	double cellAlphaGain = 1.6;        // an aggregate square's opacity = covered fraction * gain ...
	double cellMinAlpha = 0.15;        // ... but at least this, so sparse things stay visible
	double frameBudgetMs = 4.0;        // scene work per frame
	std::size_t minOpsPerFrame = 64;   // operations per frame that are always allowed, however small the budget
	double outlierFraction = 0.002;    // levelBounds() ignores this fraction of the objects on each side
	double boundsRefreshMs = 250.0;    // levelBounds() is recomputed at most this often while the level changes
};

// The level of detail for an object that appears `px` points wide, given the current one (hysteresis).
Lod chooseLod(Lod current, double px, double boxBelowPx, double cellBelowPx, double hysteresis);

struct SceneFrame {
	std::size_t ops = 0;          // operations done this frame
	double spentMs = 0;
	std::size_t backlog = 0;      // things still waiting (changes to read, nodes to make or release, ...)
	bool idle = false;
	bool cellsChanged = false;    // the aggregate layer was sent to the port this frame
};

class SceneController {
public:
	SceneController(IScenePort& port, const IObjectMetrics& metrics, const SceneConfig& cfg, FrameBudget::NowFn now);

	// A different colour table (the level's colours changed): every item's colour is derived again, as a rebuild.
	void setColors(const ColorTable& table);
	const ColorTable& colors() const { return colors_; }
	// Limits that may change while the scene runs (the index's cell size may not: it is fixed at construction).
	void setConfig(const SceneConfig& cfg);
	const SceneConfig& config() const { return cfg_; }

	// Takes in what the engine changed. Cheap (it copies ids); the work happens in update().
	void ingest(const replay::ChangeSet& cs);
	// Makes the scene derive everything from the state again, in small steps, keeping what it shows until it is replaced.
	void requestRebuild() { wantRebuild(); }

	// One frame. `state` is the replay state (read only).
	SceneFrame update(const gdtl::State& state, const Camera& camera, Size viewport);

	bool idle() const;
	// Destroys every node and forgets every object. Call it before the port goes away (the destructor does not call the port).
	void clear();

	// The replay state jumped (a seek): what the scene has remembered about the level, the bounds below, is out of date at once.
	// (A jump that changes much is also reported as a rebuild; a smaller one only arrives as changes.)
	void noteJump() { ++epoch_; }

	// The extent of the level without outliers (see ItemIndex::extent), Rect::nothing() when there is nothing. It is the level
	// as the STATE has it, also while the scene is still catching up with it, and is recomputed at most every boundsRefreshMs
	// while the level changes (at once after noteJump() or a rebuild request).
	Rect levelBounds(double nowMs, const gdtl::State& st);

	// What the scene is in the middle of, as text: for tests and for the log when something looks wrong.
	std::string debugState() const;

	Lod lod() const { return lod_; }
	std::size_t nodeCount() const { return nodes_; }
	std::size_t itemCount() const { return index_.size(); }
	std::size_t cellQuadCount() const { return cellQuads_.size(); }
	std::size_t backlog() const;
	std::size_t createFailures() const { return createFailures_; }  // times the port could not make a node
	const ItemIndex& index() const { return index_; }
	// The zones of the last update: nodes are made for objects that touch the keep zone and released outside the release zone.
	// The release zone is made of whole cells, so that it only changes (and the nodes outside it are only looked for) when the
	// camera has moved a cell: an object with a small footprint keeps its node while its cell is in releaseCells() (the zone with
	// one more ring of cells, for what reaches out of its cell), an object with a big one while its rectangle touches releaseZone().
	const Rect& keepZone() const { return keep_; }
	const Rect& releaseZone() const { return releaseHull_; }
	const CellRange& releaseCells() const { return releaseRange_; }
	// The visual an item is drawn with at a level of detail (what the port is given).
	ObjectVisual visualOf(const Item& it, Lod lod) const;

private:
	struct Rebuild {
		enum class Phase : std::uint8_t { Classify, Drain, Sweep };
		bool active = false;
		Phase phase = Phase::Classify;
		gdtl::ObjectId cursor = 0;   // the next rid to classify
		std::size_t sweep = 0;       // the next slot to look at
	};
	struct Want {
		double dist2;
		std::uint64_t key;
	};

	// ---- steps of update() ----
	void startRebuild();
	void updateLod(double zoom);
	void drainIncoming(const gdtl::State& st);
	void stepClassify(const gdtl::State& st);
	void convertStale();
	void materialize();
	void drainLazy(const gdtl::State& st);
	void drainReleases();
	void stepSweep();
	bool regenerateCells(double zoom);

	// ---- helpers ----
	bool inKeepZone(const gdtl::ObjectRecord& rec) const;
	bool outsideRelease(const Item& it) const;
	void syncRecord(const gdtl::ObjectRecord& rec);
	void syncRid(gdtl::ObjectId rid, const gdtl::State& st, bool urgentOnly);
	void removeItem(Slot s);
	enum class Made : std::uint8_t { Yes, NoBudget, AtCap, PortFailed };
	Made tryCreate(Slot s);
	// What a released node means for the objects waiting for one: Capped (default) - room for them if the cap was the limit;
	// Wanted - the object is in view and now has none, so the want pass must look again (a node given back although the cap is
	// not the reason); No - the room is used at once (eviction).
	enum class Wake { No, Capped, Wanted };
	void releaseNode(Slot s, Wake wake = Wake::Capped);
	void refreshNode(Slot s);
	std::size_t pending(std::size_t size, std::size_t pos) const { return size - pos; }

	IScenePort& port_;
	const IObjectMetrics& metrics_;
	SceneConfig cfg_;
	FrameBudget budget_;
	ItemIndex index_;
	ColorTable colors_;

	// view
	Camera cam_;
	Size vp_{1.0, 1.0};
	Rect keep_, release_, releaseHull_ = Rect::nothing(), prevKeep_ = Rect::nothing();
	CellRange keepRange_, releaseRange_, viewRange_;
	Lod lod_ = Lod::Full;

	// work
	std::vector<gdtl::ObjectId> incoming_, lazy_;
	std::size_t inPos_ = 0, lazyPos_ = 0;
	Rebuild rb_;
	bool indexCurrent() const;  // the index equals the state: nothing is waiting to be read from it
	void wantRebuild() {
		rebuildRequested_ = true;
		++epoch_;
	}
	bool rebuildRequested_ = false;
	std::uint64_t epoch_ = 0;        // counts the rebuild requests: bounds_ from the state is only good for the epoch it was made in
	std::uint64_t boundsEpoch_ = ~std::uint64_t{0};
	std::uint32_t gen_ = 1;

	std::size_t nodes_ = 0;
	std::size_t lodStale_ = 0;    // nodes made for another level of detail than the current one (a hint; see convertStale)
	std::size_t lodCursor_ = 0;
	std::vector<Want> want_;
	std::vector<Slot> wantBig_;
	std::size_t wantCell_ = 0, wantItem_ = 0, wantBigPos_ = 0;
	// The items of the cell the want pass is in, copied when it enters the cell: an object that leaves a cell (a change, a delete)
	// is taken out of the cell's own list by moving the LAST item into its place, so a cursor into that list would skip that item.
	std::vector<Slot> wantSlots_;
	bool wantEntered_ = false;
	bool wantDirty_ = true, wantComplete_ = false, capped_ = false;
	bool failedCreate_ = false;     // the port could not make a node for something in view (the aggregate layer covers it)
	struct Release {
		Slot slot;
		gdtl::ObjectId rid;
		bool force = false;  // released even if it is inside the release zone (the cap was lowered)
	};
	// Nodes outside the keep zone are only kept so that a camera that comes back finds them (hysteresis); when the node cap is
	// reached they give way to nodes for what is in view. `evictable_` lists them (made when the keep zone has moved since the
	// last list, added to when an object with a node moves out of the keep zone), `evictPos_` is how far it has been used.
	enum class Ev { Done, None, NoBudget };
	Ev evictOne();
	bool evictAvailable();  // makes the list current; whether a node outside the keep zone is left in it
	// Whether "the node cap is what keeps an object in view from having a node" is still true: the cap is reached, every node is in
	// view, and the object that could not get one (capSlot_) still needs one. Asked at the end of every frame while capped_ is set,
	// so that idle() never rests on an out-of-date answer.
	bool capHolds();
	Slot capSlot_ = kNoSlot;
	gdtl::ObjectId capRid_ = 0;
	void noteHysteresis(Slot s);
	std::vector<Release> evictable_;
	std::size_t evictPos_ = 0;
	std::uint64_t keepEpoch_ = 0, evictEpoch_ = ~std::uint64_t{0};
	std::vector<Release> releases_;
	std::size_t relPos_ = 0;
	bool releaseScan_ = true;
	bool shedScan_ = false;  // the node cap was lowered below the number of nodes
	void shedToCap();

	struct Acc {
		double area = 0, r = 0, g = 0, b = 0;
		std::uint32_t count = 0;
	};
	std::vector<CellQuad> cellQuads_;
	std::unordered_map<std::uint64_t, Acc> groups_;
	bool cellsDirty_ = true;
	bool cellsSent_ = false;    // the port has been given a non-empty layer
	bool layerActive_ = false;  // the last pass found the aggregate layer necessary
	std::size_t createFailures_ = 0;

	Rect bounds_ = Rect::nothing();
	double boundsAt_ = -1e18;
	bool boundsDirty_ = true;
};

} // namespace ltl::view
