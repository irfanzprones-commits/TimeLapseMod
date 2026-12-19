// Pure logic: everything the replay view keeps about the objects of the level, and the spatial index over it. No GD headers.
//
// An Item is the part of an object's record that drawing needs (not its properties), plus where it sits in the index and
// which drawn node, if any, belongs to it. Items live in slots (a vector with a free list) so a handle stays valid while
// other items come and go. The index is a uniform grid of square cells; an item belongs to the cell its CENTRE is in.
// Objects whose bounding box is wider or taller than `bigUnits` are "big": they are kept in a separate list (so one huge
// object does not make every query search far beyond the view) and tested one by one.
//
// Every cell also keeps AGGREGATES: the area the items in it cover and their area-weighted colour, once for all items of the
// cell and once for those that currently have a drawn node. What is left (all minus drawn) is what the aggregate layer has
// to draw for the cell. Aggregates are updated in O(1) whenever an item is added, changed, removed or gets / loses a node.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "core/gdtl/model.hpp"
#include "core/gdtl/state.hpp"
#include "core/view/colors.hpp"
#include "core/view/geometry.hpp"
#include "core/view/metrics.hpp"
#include "core/view/port.hpp"

namespace ltl::view {

using Slot = std::uint32_t;
inline constexpr Slot kNoSlot = 0xFFFFFFFFu;

enum class Where : std::uint8_t {
	Nowhere,  // cannot be drawn (a coordinate, scale or rotation is NaN or infinite): in no cell, in no aggregate, never gets a node
	Cell,     // a small item: listed in its cell
	Big,      // a big item: listed in the big list (its centre cell still counts it in the aggregates)
};

struct Item {
	gdtl::ObjectId rid = 0;
	std::uint32_t key = 0;
	float x = 0, y = 0, rotation = 0, scaleX = 1, scaleY = 1;
	std::uint32_t flags = 0;
	std::int32_t zLayer = 0, zOrder = 0;
	std::uint32_t colorBase = 0;
	float halfW = 0, halfH = 0;  // half extents of the bounding box (rotation included), level units
	float area = 0;              // area the object covers, level units squared
	Rgb color;                   // resolved colour of its base channel (what the aggregate squares use)
	Look look;                   // everything else about how it is drawn
	std::int32_t cx = 0, cy = 0; // the cell of its centre
	std::uint32_t listPos = 0;   // index in its cell's list (Where::Cell) or in the big list (Where::Big)
	NodeId node = kNoNode;       // the drawn node, if the scene made one
	Lod nodeLod = Lod::Full;     // the level of detail the node was made / last updated for
	std::uint32_t gen = 0;       // the scene's rebuild generation the item was last synchronised in
	Where where = Where::Nowhere;
	bool live = false;

	Rect rect() const { return {static_cast<double>(x) - halfW, static_cast<double>(y) - halfH, static_cast<double>(x) + halfW, static_cast<double>(y) + halfH}; }
};

struct Aggregate {
	double area = 0, r = 0, g = 0, b = 0;  // area covered; area-weighted colour sums
	std::uint32_t count = 0;
	void add(const Item& it) {
		const double a = static_cast<double>(it.area);
		area += a;
		r += a * it.color.r;
		g += a * it.color.g;
		b += a * it.color.b;
		++count;
	}
	void sub(const Item& it) {
		const double a = static_cast<double>(it.area);
		area -= a;
		r -= a * it.color.r;
		g -= a * it.color.g;
		b -= a * it.color.b;
		if (--count == 0) *this = Aggregate{};  // no drift survives an empty cell
	}
};

struct Cell {
	std::vector<Slot> items;        // the small items whose centre is in this cell
	std::uint32_t smallNodes = 0;   // how many of `items` have a node
	Aggregate all;                  // every drawable item whose centre is in this cell (small and big)
	Aggregate withNode;             // ... the ones that have a node
	bool hasUnmaterialized() const { return smallNodes < items.size(); }
};

struct CellRange {
	std::int32_t cx0 = 0, cy0 = 0, cx1 = -1, cy1 = -1;  // inclusive
	bool empty() const { return cx0 > cx1 || cy0 > cy1; }
	std::uint64_t cellCount() const {
		return empty() ? 0 : static_cast<std::uint64_t>(static_cast<std::int64_t>(cx1) - cx0 + 1) * static_cast<std::uint64_t>(static_cast<std::int64_t>(cy1) - cy0 + 1);
	}
	bool contains(std::int32_t cx, std::int32_t cy) const { return cx >= cx0 && cx <= cx1 && cy >= cy0 && cy <= cy1; }
	bool operator==(const CellRange&) const = default;
};

struct UpsertResult {
	Slot slot = kNoSlot;
	bool created = false;
	bool changed = false;          // something a drawing depends on is different (always true when created)
	bool drawableChanged = false;  // whether the object can be drawn at all changed
};

struct IndexConfig {
	double cellSize = 120.0;  // level units
	double bigUnits = 240.0;  // an object whose bounding box is wider or taller than this is big
};

class ItemIndex {
public:
	using Config = IndexConfig;
	explicit ItemIndex(const Config& cfg = Config{});
	const Config& config() const { return cfg_; }

	// ---- items ----
	// Makes the item of `rec.rid` equal to what `rec` says (creating it if needed) and stamps it with `gen`. Nothing outside
	// the index is touched: a node the item has stays (and stays accounted for) wherever the item moves to.
	UpsertResult upsert(const gdtl::ObjectRecord& rec, const ColorTable& colors, const IObjectMetrics& metrics, std::uint32_t gen);
	Slot find(gdtl::ObjectId rid) const;
	// The caller releases the item's node first (an item with a node cannot be erased).
	void erase(Slot s);
	// Records that the item now has the node `node` (or none, when kNoNode) and was drawn for `lod`.
	void setNode(Slot s, NodeId node, Lod lod);

	Item& item(Slot s) { return items_[s]; }
	const Item& item(Slot s) const { return items_[s]; }
	std::size_t size() const { return count_; }
	std::size_t slotCount() const { return items_.size(); }  // slots ever used: a scan over every item goes over [0, slotCount())
	const std::vector<Slot>& bigItems() const { return big_; }

	// ---- cells ----
	static std::uint64_t cellKey(std::int32_t cx, std::int32_t cy) {
		return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(cx)) << 32) | static_cast<std::uint32_t>(cy);
	}
	static std::int32_t cellX(std::uint64_t key) { return static_cast<std::int32_t>(static_cast<std::uint32_t>(key >> 32)); }
	static std::int32_t cellY(std::uint64_t key) { return static_cast<std::int32_t>(static_cast<std::uint32_t>(key)); }

	std::int32_t cellOf(double v) const;
	CellRange rangeOf(const Rect& r) const;  // the cells that overlap `r` (clamped to what an int32 can name)
	Rect cellRect(std::int32_t cx, std::int32_t cy) const;
	Cell* findCell(std::int32_t cx, std::int32_t cy);
	Cell* findCellByKey(std::uint64_t key);
	const Cell* findCell(std::int32_t cx, std::int32_t cy) const;
	std::size_t occupiedCells() const { return cells_.size(); }
	// Cells that have at least one small item with a node.
	const std::unordered_set<std::uint64_t>& nodeCells() const { return nodeCells_; }

	// Calls f(cx, cy, Cell&) for every OCCUPIED cell in `range` (in no particular order). Costs min(cells in range, occupied cells).
	template <class F>
	void forEachCell(const CellRange& range, F&& f) {
		if (range.empty()) return;
		if (range.cellCount() <= cells_.size() * 2) {
			for (std::int32_t cy = range.cy0; cy <= range.cy1; ++cy) {
				for (std::int32_t cx = range.cx0; cx <= range.cx1; ++cx) {
					const auto it = cells_.find(cellKey(cx, cy));
					if (it != cells_.end()) f(cx, cy, it->second);
				}
			}
		} else {
			for (auto& [key, cell] : cells_) {
				const std::int32_t cx = cellX(key), cy = cellY(key);
				if (range.contains(cx, cy)) f(cx, cy, cell);
			}
		}
	}

	// The extent of the level in level units, to the precision of a cell, without the outermost `outlierFraction` of the
	// objects on each of the four sides (a few stray objects far away do not decide how far a "fit the whole level" zooms
	// out). Rect::nothing() when there is nothing to draw.
	Rect extent(double outlierFraction) const;

	// Rebuilds everything the index derives from its items and compares: returns "" when the index is consistent, else the
	// first thing that is wrong. O(items); for tests and debugging.
	std::string selfCheck() const;

private:
	struct Fresh;  // an item's fields computed from a record
	void attach(Slot s);
	void detach(Slot s);

	Config cfg_;
	std::vector<Item> items_;
	std::vector<Slot> free_;
	std::unordered_map<gdtl::ObjectId, Slot> slots_;
	std::unordered_map<std::uint64_t, Cell> cells_;
	std::unordered_set<std::uint64_t> nodeCells_;
	std::vector<Slot> big_;
	std::size_t count_ = 0;
};

// The same extent for the objects of a replay state, without an index: what ItemIndex::extent would say for an index that holds
// exactly these objects. One pass over the state; used when the index is about to be rebuilt and cannot be asked.
Rect stateExtent(const gdtl::State& st, const IndexConfig& cfg, double outlierFraction);

} // namespace ltl::view
