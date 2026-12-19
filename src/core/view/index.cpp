#include "core/view/index.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace ltl::view {

namespace {

constexpr double kMaxCoord = 2.0e9;   // cell coordinates are clamped to this (an int32 holds +-2.1e9)
constexpr double kMaxExtent = 1.0e9;  // half extents are clamped to this (level units)

std::uint32_t bits(float f) { return std::bit_cast<std::uint32_t>(f); }

bool visuallyEqual(const Item& a, const Item& b) {
	return a.key == b.key && bits(a.x) == bits(b.x) && bits(a.y) == bits(b.y) && bits(a.rotation) == bits(b.rotation) &&
	       bits(a.scaleX) == bits(b.scaleX) && bits(a.scaleY) == bits(b.scaleY) && a.flags == b.flags && a.zLayer == b.zLayer &&
	       a.zOrder == b.zOrder && a.color == b.color && a.look == b.look && bits(a.halfW) == bits(b.halfW) && bits(a.halfH) == bits(b.halfH);
}

bool drawable(const gdtl::ObjectRecord& r) {
	return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.rotation) && std::isfinite(r.scaleX) && std::isfinite(r.scaleY);
}

} // namespace

ItemIndex::ItemIndex(const Config& cfg) : cfg_(cfg) {
	if (!(cfg_.cellSize > 0.0)) cfg_.cellSize = 120.0;
	if (!(cfg_.bigUnits > 0.0)) cfg_.bigUnits = 240.0;
}

std::int32_t ItemIndex::cellOf(double v) const {
	const double c = std::floor(v / cfg_.cellSize);
	if (!(c > -kMaxCoord)) return static_cast<std::int32_t>(-kMaxCoord);  // also NaN
	if (c > kMaxCoord) return static_cast<std::int32_t>(kMaxCoord);
	return static_cast<std::int32_t>(c);
}

CellRange ItemIndex::rangeOf(const Rect& r) const {
	if (r.isEmpty()) return CellRange{};
	return CellRange{cellOf(r.x0), cellOf(r.y0), cellOf(r.x1), cellOf(r.y1)};
}

Rect ItemIndex::cellRect(std::int32_t cx, std::int32_t cy) const {
	const double s = cfg_.cellSize;
	return Rect{cx * s, cy * s, (static_cast<double>(cx) + 1.0) * s, (static_cast<double>(cy) + 1.0) * s};
}

Cell* ItemIndex::findCell(std::int32_t cx, std::int32_t cy) { return findCellByKey(cellKey(cx, cy)); }
const Cell* ItemIndex::findCell(std::int32_t cx, std::int32_t cy) const {
	const auto it = cells_.find(cellKey(cx, cy));
	return it == cells_.end() ? nullptr : &it->second;
}
Cell* ItemIndex::findCellByKey(std::uint64_t key) {
	const auto it = cells_.find(key);
	return it == cells_.end() ? nullptr : &it->second;
}

Slot ItemIndex::find(gdtl::ObjectId rid) const {
	const auto it = slots_.find(rid);
	return it == slots_.end() ? kNoSlot : it->second;
}

// Puts an item that is not in the index (its `where` is Nowhere and it is in no list) into the cell / big list and the
// aggregates, using its current fields.
void ItemIndex::attach(Slot s) {
	Item& it = items_[s];
	if (!std::isfinite(it.x) || !std::isfinite(it.y) || !std::isfinite(it.rotation) || !std::isfinite(it.scaleX) || !std::isfinite(it.scaleY)) {
		it.where = Where::Nowhere;
		return;
	}
	it.cx = cellOf(it.x);
	it.cy = cellOf(it.y);
	Cell& c = cells_[cellKey(it.cx, it.cy)];
	const bool big = static_cast<double>(it.halfW) * 2.0 > cfg_.bigUnits || static_cast<double>(it.halfH) * 2.0 > cfg_.bigUnits;
	c.all.add(it);
	if (big) {
		it.where = Where::Big;
		it.listPos = static_cast<std::uint32_t>(big_.size());
		big_.push_back(s);
	} else {
		it.where = Where::Cell;
		it.listPos = static_cast<std::uint32_t>(c.items.size());
		c.items.push_back(s);
	}
	if (it.node != kNoNode) {
		c.withNode.add(it);
		if (it.where == Where::Cell && ++c.smallNodes == 1) nodeCells_.insert(cellKey(it.cx, it.cy));
	}
}

// The inverse of attach(): takes the item out of its list and its cell's aggregates (using the fields it was attached with).
void ItemIndex::detach(Slot s) {
	Item& it = items_[s];
	if (it.where == Where::Nowhere) return;
	const std::uint64_t key = cellKey(it.cx, it.cy);
	const auto cit = cells_.find(key);
	Cell& c = cit->second;
	if (it.node != kNoNode) {
		c.withNode.sub(it);
		if (it.where == Where::Cell && --c.smallNodes == 0) nodeCells_.erase(key);
	}
	c.all.sub(it);
	std::vector<Slot>& list = it.where == Where::Cell ? c.items : big_;
	const Slot last = list.back();
	list[it.listPos] = last;
	items_[last].listPos = it.listPos;
	list.pop_back();
	it.where = Where::Nowhere;
	if (c.items.empty() && c.all.count == 0) cells_.erase(cit);
}

UpsertResult ItemIndex::upsert(const gdtl::ObjectRecord& rec, const ColorTable& colors, const IObjectMetrics& metrics, std::uint32_t gen) {
	// the item's fields as the record says them
	Item n;
	n.rid = rec.rid;
	n.key = rec.key;
	n.x = rec.x;
	n.y = rec.y;
	n.rotation = rec.rotation;
	n.scaleX = rec.scaleX;
	n.scaleY = rec.scaleY;
	n.flags = rec.flags;
	n.zLayer = rec.zLayer;
	n.zOrder = rec.zOrder;
	n.colorBase = rec.colorBase;
	n.look = lookOf(rec, colors, metrics.traits(rec.key));
	n.color = n.look.base.tint ? n.look.base.color : Rgb{};
	const bool canDraw = drawable(rec);
	if (canDraw) {
		const Size nat = metrics.naturalSize(rec.key);
		double w = nat.w * std::fabs(static_cast<double>(rec.scaleX));
		const double h = nat.h * std::fabs(static_cast<double>(rec.scaleY));
		// a text object is as wide as what it says (roughly), not as its type
		if (n.look.text) w = (std::max)(w, 10.0 * static_cast<double>(n.look.text->size()) * std::fabs(static_cast<double>(rec.scaleX)));
		const double rad = static_cast<double>(rec.rotation) * 3.14159265358979323846 / 180.0;
		const double ca = std::fabs(std::cos(rad)), sa = std::fabs(std::sin(rad));
		n.halfW = static_cast<float>((std::min)((w * ca + h * sa) * 0.5, kMaxExtent));
		n.halfH = static_cast<float>((std::min)((w * sa + h * ca) * 0.5, kMaxExtent));
		n.area = static_cast<float>((std::min)(w * h, 1.0e18));
	}

	UpsertResult out;
	const auto found = slots_.find(rec.rid);
	if (found == slots_.end()) {
		Slot s;
		if (!free_.empty()) {
			s = free_.back();
			free_.pop_back();
		} else {
			s = static_cast<Slot>(items_.size());
			items_.emplace_back();
		}
		items_[s] = n;
		items_[s].live = true;
		items_[s].gen = gen;
		slots_.emplace(rec.rid, s);
		++count_;
		attach(s);
		out.slot = s;
		out.created = out.changed = true;
		out.drawableChanged = canDraw;
		return out;
	}
	const Slot s = found->second;
	Item& cur = items_[s];
	out.slot = s;
	cur.gen = gen;
	// an item whose drawable-ness differs is "not equal" even when every number is: NaN != NaN in the comparison below, but
	// compare the bit patterns so the same NaN twice is "no change"
	const bool wasDrawable = cur.where != Where::Nowhere;
	if (visuallyEqual(cur, n) && wasDrawable == canDraw) {
		cur.colorBase = n.colorBase;  // another channel that resolves to the same colour: nothing to redraw, but the item keeps saying what the record says
		return out;
	}
	out.changed = true;
	out.drawableChanged = wasDrawable != canDraw;
	detach(s);
	cur.key = n.key;
	cur.x = n.x;
	cur.y = n.y;
	cur.rotation = n.rotation;
	cur.scaleX = n.scaleX;
	cur.scaleY = n.scaleY;
	cur.flags = n.flags;
	cur.zLayer = n.zLayer;
	cur.zOrder = n.zOrder;
	cur.colorBase = n.colorBase;
	cur.color = n.color;
	cur.look = std::move(n.look);
	cur.halfW = n.halfW;
	cur.halfH = n.halfH;
	cur.area = n.area;
	attach(s);
	return out;
}

void ItemIndex::erase(Slot s) {
	Item& it = items_[s];
	if (!it.live) return;
	detach(s);
	slots_.erase(it.rid);
	it = Item{};  // live = false
	free_.push_back(s);
	--count_;
}

void ItemIndex::setNode(Slot s, NodeId node, Lod lod) {
	Item& it = items_[s];
	const bool had = it.node != kNoNode, will = node != kNoNode;
	it.node = node;
	it.nodeLod = lod;
	if (had == will || it.where == Where::Nowhere) return;
	const std::uint64_t key = cellKey(it.cx, it.cy);
	Cell& c = cells_.find(key)->second;
	if (will) {
		c.withNode.add(it);
		if (it.where == Where::Cell && ++c.smallNodes == 1) nodeCells_.insert(key);
	} else {
		c.withNode.sub(it);
		if (it.where == Where::Cell && --c.smallNodes == 0) nodeCells_.erase(key);
	}
}

namespace {

using Counts = std::vector<std::pair<std::int32_t, std::uint64_t>>;

// `xs` / `ys`: (cell coordinate, number of objects) pairs, any order, duplicates allowed. Sorts them.
Rect extentOfCounts(Counts& xs, Counts& ys, std::uint64_t total, double cellSize, double outlierFraction) {
	if (total == 0 || xs.empty() || ys.empty()) return Rect::nothing();
	std::sort(xs.begin(), xs.end());
	std::sort(ys.begin(), ys.end());
	std::uint64_t skip = 0;
	if (outlierFraction > 0.0) skip = static_cast<std::uint64_t>(std::floor(static_cast<double>(total) * (std::min)(outlierFraction, 0.49)));
	// the first coordinate where more than `skip` objects lie at or before it (from the low end), and from the high end
	auto lowEnd = [&](const Counts& v) {
		std::uint64_t seen = 0;
		for (const auto& [c, n] : v) {
			seen += n;
			if (seen > skip) return c;
		}
		return v.back().first;
	};
	auto highEnd = [&](const Counts& v) {
		std::uint64_t seen = 0;
		for (auto it = v.rbegin(); it != v.rend(); ++it) {
			seen += it->second;
			if (seen > skip) return it->first;
		}
		return v.front().first;
	};
	return Rect{lowEnd(xs) * cellSize, lowEnd(ys) * cellSize, (static_cast<double>(highEnd(xs)) + 1.0) * cellSize, (static_cast<double>(highEnd(ys)) + 1.0) * cellSize};
}

} // namespace

Rect ItemIndex::extent(double outlierFraction) const {
	Counts xs, ys;
	std::uint64_t total = 0;
	xs.reserve(cells_.size());
	ys.reserve(cells_.size());
	for (const auto& [key, c] : cells_) {
		if (c.all.count == 0) continue;
		xs.emplace_back(cellX(key), c.all.count);
		ys.emplace_back(cellY(key), c.all.count);
		total += c.all.count;
	}
	return extentOfCounts(xs, ys, total, cfg_.cellSize, outlierFraction);
}

Rect stateExtent(const gdtl::State& st, const IndexConfig& cfg, double outlierFraction) {
	const ItemIndex helper(cfg);  // only for its cell arithmetic: the same cells as the index would use
	Counts xs, ys;
	xs.reserve(st.objects.size());
	ys.reserve(st.objects.size());
	for (const auto& [rid, rec] : st.objects) {
		if (!drawable(rec)) continue;
		xs.emplace_back(helper.cellOf(static_cast<double>(rec.x)), 1);
		ys.emplace_back(helper.cellOf(static_cast<double>(rec.y)), 1);
	}
	const std::uint64_t total = xs.size();
	return extentOfCounts(xs, ys, total, helper.config().cellSize, outlierFraction);
}

std::string ItemIndex::selfCheck() const {
	auto approxEqual = [](double a, double b) { return std::fabs(a - b) <= 1e-6 * (1.0 + std::fabs(a) + std::fabs(b)); };
	std::size_t live = 0;
	std::unordered_map<std::uint64_t, Cell> want;  // what the cells must hold, derived from the items alone
	std::unordered_set<std::uint64_t> wantNodeCells;
	std::size_t wantBig = 0;
	for (Slot s = 0; s < items_.size(); ++s) {
		const Item& it = items_[s];
		if (!it.live) continue;
		++live;
		const auto f = slots_.find(it.rid);
		if (f == slots_.end() || f->second != s) return "slot map does not point at item " + std::to_string(it.rid);
		if (it.where == Where::Nowhere) {
			if (it.node != kNoNode) return "an undrawable item has a node: " + std::to_string(it.rid);
			continue;
		}
		const std::uint64_t key = cellKey(it.cx, it.cy);
		if (it.cx != cellOf(it.x) || it.cy != cellOf(it.y)) return "item " + std::to_string(it.rid) + " is in the wrong cell";
		Cell& w = want[key];
		w.all.add(it);
		if (it.node != kNoNode) w.withNode.add(it);
		if (it.where == Where::Cell) {
			w.items.push_back(s);
			if (it.node != kNoNode) {
				++w.smallNodes;
				wantNodeCells.insert(key);
			}
		} else {
			++wantBig;
			if (it.listPos >= big_.size() || big_[it.listPos] != s) return "big list does not point at item " + std::to_string(it.rid);
		}
	}
	if (live != count_ || live != slots_.size()) return "item count differs from the slots";
	if (wantBig != big_.size()) return "big list has the wrong size";
	if (want.size() != cells_.size()) return "cell count: " + std::to_string(cells_.size()) + " but items say " + std::to_string(want.size());
	for (const auto& [key, w] : want) {
		const auto it = cells_.find(key);
		if (it == cells_.end()) return "a cell is missing";
		const Cell& c = it->second;
		if (c.items.size() != w.items.size()) return "a cell's item list has the wrong size";
		for (std::size_t i = 0; i < c.items.size(); ++i) {
			const Item& m = items_[c.items[i]];
			if (!m.live || m.where != Where::Cell || m.listPos != i || cellKey(m.cx, m.cy) != key) return "a cell's item list entry is wrong";
		}
		if (c.smallNodes != w.smallNodes) return "a cell's node count is wrong";
		if (c.all.count != w.all.count || c.withNode.count != w.withNode.count) return "aggregate counts are wrong";
		if (!approxEqual(c.all.area, w.all.area) || !approxEqual(c.all.r, w.all.r) || !approxEqual(c.all.g, w.all.g) || !approxEqual(c.all.b, w.all.b)) return "an aggregate drifted";
		if (!approxEqual(c.withNode.area, w.withNode.area) || !approxEqual(c.withNode.r, w.withNode.r) || !approxEqual(c.withNode.g, w.withNode.g) ||
		    !approxEqual(c.withNode.b, w.withNode.b))
			return "a node aggregate drifted";
	}
	if (nodeCells_ != wantNodeCells) return "the set of cells with nodes is wrong";
	return {};
}

} // namespace ltl::view
