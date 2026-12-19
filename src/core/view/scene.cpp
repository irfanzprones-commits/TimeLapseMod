#include "core/view/scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ltl::view {

Lod chooseLod(Lod current, double px, double boxBelowPx, double cellBelowPx, double hysteresis) {
	const double up = 1.0 + (hysteresis > 0.0 ? hysteresis : 0.0);
	Lod lod = current;
	for (;;) {  // terminates: a step down needs px below a threshold, the step back up needs px above threshold * up
		Lod next = lod;
		switch (lod) {
			case Lod::Full:
				if (px < boxBelowPx) next = Lod::Box;
				break;
			case Lod::Box:
				if (px < cellBelowPx) next = Lod::Cell;
				else if (px >= boxBelowPx * up) next = Lod::Full;
				break;
			case Lod::Cell:
				if (px >= cellBelowPx * up) next = Lod::Box;
				break;
		}
		if (next == lod) return lod;
		lod = next;
	}
}

namespace {

double dist2(double ax, double ay, Vec2 b) {
	const double dx = ax - b.x, dy = ay - b.y;
	return dx * dx + dy * dy;
}

CellRange grown(CellRange r, std::int32_t by) {
	if (r.empty()) return r;
	auto clamp = [](std::int64_t v) { return static_cast<std::int32_t>((std::max)(static_cast<std::int64_t>(-2000000000), (std::min)(static_cast<std::int64_t>(2000000000), v))); };
	return CellRange{clamp(static_cast<std::int64_t>(r.cx0) - by), clamp(static_cast<std::int64_t>(r.cy0) - by), clamp(static_cast<std::int64_t>(r.cx1) + by),
		clamp(static_cast<std::int64_t>(r.cy1) + by)};
}

std::int32_t floorDiv(std::int32_t a, std::int32_t b) {
	std::int32_t q = a / b;
	if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
	return q;
}

// Removes the first `pos` entries of a queue that has been read that far (when that is worth the move).
void compact(std::vector<gdtl::ObjectId>& v, std::size_t& pos) {
	if (pos >= v.size()) {
		v.clear();
		pos = 0;
	} else if (pos > 65536 && pos * 2 > v.size()) {
		v.erase(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(pos));
		pos = 0;
	}
}

} // namespace

SceneController::SceneController(IScenePort& port, const IObjectMetrics& metrics, const SceneConfig& cfg, FrameBudget::NowFn now)
	: port_(port), metrics_(metrics), cfg_(cfg), budget_(std::move(now)), index_(cfg.index) {
	cfg_.index = index_.config();
}

void SceneController::setColors(const ColorTable& table) {
	const bool same = table.fingerprint() == colors_.fingerprint();
	colors_ = table;
	if (!same) wantRebuild();
}

void SceneController::setConfig(const SceneConfig& cfg) {
	const IndexConfig keep = cfg_.index;  // the cell size cannot change under the items
	cfg_ = cfg;
	cfg_.index = keep;
	wantDirty_ = true;
	releaseScan_ = true;
	cellsDirty_ = true;
	capped_ = false;
	if (nodes_ > cfg_.maxNodes) shedScan_ = true;
}

std::size_t SceneController::backlog() const {
	std::size_t n = pending(incoming_.size(), inPos_) + pending(lazy_.size(), lazyPos_) + pending(releases_.size(), relPos_) + lodStale_;
	if (rb_.active || rebuildRequested_) ++n;
	if (lod_ != Lod::Cell && !wantComplete_ && !capped_) n += wantDirty_ ? 1 : (want_.size() - (std::min)(wantCell_, want_.size())) + (wantBig_.size() - (std::min)(wantBigPos_, wantBig_.size()));
	return n;
}

std::string SceneController::debugState() const {
	char buf[512];
	std::snprintf(buf, sizeof buf,
		"lod=%d nodes=%zu items=%zu backlog=%zu wantDirty=%d wantComplete=%d capped=%d failedCreate=%d rebuild=%d/%d lodStale=%zu releaseScan=%d cellsDirty=%d "
		"want=%zu/%zu big=%zu/%zu keep=[%.1f %.1f %.1f %.1f]",
		static_cast<int>(lod_), nodes_, index_.size(), backlog(), wantDirty_, wantComplete_, capped_, failedCreate_, rebuildRequested_, rb_.active, lodStale_, releaseScan_, cellsDirty_, wantCell_,
		want_.size(), wantBigPos_, wantBig_.size(), keep_.x0, keep_.y0, keep_.x1, keep_.y1);
	return buf;
}

bool SceneController::idle() const { return backlog() == 0 && !wantDirty_ && !releaseScan_ && !shedScan_ && !cellsDirty_; }

void SceneController::ingest(const replay::ChangeSet& cs) {
	if (cs.rebuild) {
		wantRebuild();  // everything is read again anyway
		return;
	}
	if (rebuildRequested_) return;  // the rebuild will read what this change set changed
	incoming_.reserve(incoming_.size() + cs.changed.size() + cs.removed.size());
	for (const replay::ObjectChange& c : cs.changed) incoming_.push_back(c.rid);
	for (const gdtl::ObjectRecord& r : cs.removed) incoming_.push_back(r.rid);
	// a backlog bigger than the level itself is worth less than reading the level again
	if (pending(incoming_.size(), inPos_) + pending(lazy_.size(), lazyPos_) > (std::max<std::size_t>)(8192, 2 * index_.size())) wantRebuild();
}

void SceneController::startRebuild() {
	++gen_;
	incoming_.clear();
	inPos_ = 0;
	lazy_.clear();
	lazyPos_ = 0;
	rb_ = Rebuild{};
	rb_.active = true;
	wantDirty_ = true;
	releaseScan_ = true;
	cellsDirty_ = true;
	boundsDirty_ = true;
}

void SceneController::clear() {
	for (Slot s = 0; s < index_.slotCount(); ++s) {
		Item& it = index_.item(s);
		if (it.live && it.node != kNoNode) port_.destroyObject(it.node);
	}
	index_ = ItemIndex(cfg_.index);
	nodes_ = 0;
	incoming_.clear();
	lazy_.clear();
	inPos_ = lazyPos_ = 0;
	releases_.clear();
	relPos_ = 0;
	want_.clear();
	wantBig_.clear();
	wantSlots_.clear();
	wantEntered_ = false;
	wantCell_ = wantItem_ = wantBigPos_ = 0;
	rb_ = Rebuild{};
	rebuildRequested_ = false;
	evictable_.clear();
	evictPos_ = 0;
	++keepEpoch_;
	lodStale_ = 0;
	lodCursor_ = 0;
	wantDirty_ = true;
	wantComplete_ = false;
	capped_ = false;
	releaseScan_ = true;
	boundsDirty_ = true;
	cellsDirty_ = true;
	layerActive_ = false;
	cellQuads_.clear();
	if (cellsSent_) port_.setCells(nullptr, 0);
	cellsSent_ = false;
}

ObjectVisual SceneController::visualOf(const Item& it, Lod lod) const {
	ObjectVisual v;
	v.rid = it.rid;
	v.key = it.key;
	v.x = it.x;
	v.y = it.y;
	v.rotation = it.rotation;
	v.scaleX = it.scaleX;
	v.scaleY = it.scaleY;
	v.flipX = (it.flags & gdtl::obj_flag::kFlipX) != 0;
	v.flipY = (it.flags & gdtl::obj_flag::kFlipY) != 0;
	v.zLayer = it.zLayer;
	v.zOrder = it.zOrder;
	v.color = it.color;
	v.look = it.look;
	const Size nat = metrics_.naturalSize(it.key);
	v.width = static_cast<float>(nat.w);
	v.height = static_cast<float>(nat.h);
	v.lod = lod;
	return v;
}

// ---------------------------------------------------------------------------------------------
// nodes
// ---------------------------------------------------------------------------------------------

SceneController::Made SceneController::tryCreate(Slot s) {
	while (nodes_ >= cfg_.maxNodes) {  // at the cap: what is in view comes before what is only kept for the camera coming back
		const Ev e = evictOne();
		if (e == Ev::NoBudget) return Made::NoBudget;
		if (e == Ev::None) {
			capped_ = true;
			capSlot_ = s;
			capRid_ = index_.item(s).rid;
			return Made::AtCap;
		}
	}
	// (capped_ is not cleared here: an object that could not get a node earlier may still be waiting, and nothing else would look for
	// it again. capHolds() settles it at the end of the frame.)
	if (!budget_.allow()) return Made::NoBudget;
	Item& it = index_.item(s);
	const NodeId id = port_.createObject(visualOf(it, lod_));
	if (id == kNoNode) {
		++createFailures_;
		failedCreate_ = true;
		return Made::PortFailed;
	}
	index_.setNode(s, id, lod_);
	++nodes_;
	cellsDirty_ = true;
	return Made::Yes;
}

void SceneController::releaseNode(Slot s, Wake wake) {
	Item& it = index_.item(s);
	if (it.node == kNoNode) return;
	if (it.nodeLod != lod_ && lodStale_ > 0) --lodStale_;
	port_.destroyObject(it.node);
	index_.setNode(s, kNoNode, it.nodeLod);
	--nodes_;
	cellsDirty_ = true;
	if (wake == Wake::Wanted || (wake == Wake::Capped && capped_)) {  // room again / an object in view without a node
		capped_ = false;
		wantDirty_ = true;
	}
}

// Makes the list of nodes outside the keep zone current and steps over the entries that are no longer one (the object is gone,
// has no node any more, or is back in view). True if an entry is left.
bool SceneController::evictAvailable() {
	if (evictEpoch_ != keepEpoch_) {  // the keep zone has moved since the list was made
		evictable_.clear();
		evictPos_ = 0;
		evictEpoch_ = keepEpoch_;
		for (const std::uint64_t key : index_.nodeCells()) {
			const Cell* cell = index_.findCellByKey(key);
			if (cell == nullptr) continue;
			for (const Slot s : cell->items) {
				const Item& it = index_.item(s);
				if (it.node != kNoNode && !it.rect().intersects(keep_)) evictable_.push_back({s, it.rid});
			}
		}
		for (const Slot s : index_.bigItems()) {
			const Item& it = index_.item(s);
			if (it.node != kNoNode && !it.rect().intersects(keep_)) evictable_.push_back({s, it.rid});
		}
	}
	while (evictPos_ < evictable_.size()) {
		const Release r = evictable_[evictPos_];
		const Item& it = index_.item(r.slot);
		if (!it.live || it.rid != r.rid || it.node == kNoNode || it.rect().intersects(keep_)) {  // gone, or back in view
			++evictPos_;
			continue;
		}
		return true;
	}
	evictable_.clear();
	evictPos_ = 0;
	return false;
}

// Gives back one node that is outside the keep zone, if there is one (see evictable_).
SceneController::Ev SceneController::evictOne() {
	if (!evictAvailable()) return Ev::None;
	if (!budget_.allow()) return Ev::NoBudget;
	const Release r = evictable_[evictPos_++];
	releaseNode(r.slot, Wake::No);
	return Ev::Done;
}

bool SceneController::capHolds() {
	if (nodes_ < cfg_.maxNodes || capSlot_ >= index_.slotCount()) return false;
	if (evictAvailable()) return false;  // something outside the keep zone can be given back: the cap is not what stops it
	const Item& it = index_.item(capSlot_);
	return it.live && it.rid == capRid_ && it.where != Where::Nowhere && it.node == kNoNode && it.rect().intersects(keep_);
}

void SceneController::noteHysteresis(Slot s) {
	if (evictEpoch_ == keepEpoch_) evictable_.push_back({s, index_.item(s).rid});
}

// The node of the item shows its current data at the current level of detail (or is released when that level has no nodes).
void SceneController::refreshNode(Slot s) {
	Item& it = index_.item(s);
	if (lod_ == Lod::Cell) {
		releaseNode(s);
		return;
	}
	if (it.nodeLod != lod_ && lodStale_ > 0) --lodStale_;
	port_.updateObject(it.node, visualOf(it, lod_));
	index_.setNode(s, it.node, lod_);
	cellsDirty_ = true;
}

void SceneController::removeItem(Slot s) {
	releaseNode(s);
	index_.erase(s);
	boundsDirty_ = true;
	cellsDirty_ = true;
}

// ---------------------------------------------------------------------------------------------
// synchronising items with the state
// ---------------------------------------------------------------------------------------------

bool SceneController::inKeepZone(const gdtl::ObjectRecord& rec) const {
	const double m = cfg_.index.bigUnits * 0.5;  // a small object reaches at most this far from its centre
	const double x = static_cast<double>(rec.x), y = static_cast<double>(rec.y);
	return x >= keep_.x0 - m && x <= keep_.x1 + m && y >= keep_.y0 - m && y <= keep_.y1 + m;
}

// Whether the item's node is to be given back: it is out of the release zone (see releaseZone() / releaseCells()). Both measures
// only change when the release range of cells does, which is what makes the scan for such nodes (releaseScan_) sufficient.
bool SceneController::outsideRelease(const Item& it) const {
	return it.where == Where::Big ? !it.rect().intersects(releaseHull_) : !releaseRange_.contains(it.cx, it.cy);
}

// Makes the item of `rec` equal to the record and brings its node (if any, or if it should have one now) up to date.
void SceneController::syncRecord(const gdtl::ObjectRecord& rec) {
	const UpsertResult up = index_.upsert(rec, colors_, metrics_, gen_);
	if (!up.changed) return;
	boundsDirty_ = true;
	cellsDirty_ = true;
	Item& it = index_.item(up.slot);
	if (it.node != kNoNode) {
		if (it.where == Where::Nowhere || lod_ == Lod::Cell || outsideRelease(it)) releaseNode(up.slot);
		else {
			refreshNode(up.slot);
			if (!it.rect().intersects(keep_)) noteHysteresis(up.slot);  // still drawn, but only for the camera coming back
		}
	} else if (lod_ != Lod::Cell && it.where != Where::Nowhere && it.rect().intersects(keep_)) {
		const Made m = tryCreate(up.slot);
		if (m == Made::NoBudget) wantDirty_ = true;  // the want pass will make it
	}
}

void SceneController::syncRid(gdtl::ObjectId rid, const gdtl::State& st, bool urgentOnly) {
	const auto it = st.objects.find(rid);
	if (it == st.objects.end()) {
		const Slot s = index_.find(rid);
		if (s != kNoSlot) removeItem(s);
		return;
	}
	const gdtl::ObjectRecord& rec = it->second;
	if (urgentOnly) {
		const Slot s = index_.find(rid);
		const bool hasNode = s != kNoSlot && index_.item(s).node != kNoNode;
		if (!hasNode && !inKeepZone(rec)) {
			lazy_.push_back(rid);
			return;
		}
	}
	syncRecord(rec);
}

void SceneController::drainIncoming(const gdtl::State& st) {
	while (inPos_ < incoming_.size()) {
		if (!budget_.allow()) {
			compact(incoming_, inPos_);
			return;
		}
		syncRid(incoming_[inPos_++], st, true);
	}
	incoming_.clear();
	inPos_ = 0;
}

void SceneController::drainLazy(const gdtl::State& st) {
	while (lazyPos_ < lazy_.size()) {
		if (!budget_.allow()) {
			compact(lazy_, lazyPos_);
			return;
		}
		syncRid(lazy_[lazyPos_++], st, false);
	}
	lazy_.clear();
	lazyPos_ = 0;
}

// The first phase of a rebuild: every record of the state is either synchronised now (it is in view, or has a node) or
// queued for later. Resumes by rid, so the state may change between frames.
void SceneController::stepClassify(const gdtl::State& st) {
	if (!rb_.active || rb_.phase != Rebuild::Phase::Classify) return;
	auto it = st.objects.lower_bound(rb_.cursor);
	while (it != st.objects.end()) {
		if (!budget_.allow()) {
			rb_.cursor = it->first;
			return;
		}
		const gdtl::ObjectRecord& rec = it->second;
		const Slot s = index_.find(rec.rid);
		const bool hasNode = s != kNoSlot && index_.item(s).node != kNoNode;
		if (hasNode || inKeepZone(rec)) syncRecord(rec);
		else lazy_.push_back(rec.rid);
		++it;
	}
	rb_.phase = Rebuild::Phase::Drain;
}

// The last phase of a rebuild: what was not touched since the rebuild began is not in the state any more.
void SceneController::stepSweep() {
	if (!rb_.active || rb_.phase == Rebuild::Phase::Classify) return;
	if (rb_.phase == Rebuild::Phase::Drain) {
		if (pending(incoming_.size(), inPos_) > 0 || pending(lazy_.size(), lazyPos_) > 0) return;
		rb_.phase = Rebuild::Phase::Sweep;
		rb_.sweep = 0;
	}
	std::size_t scanned = 0;
	while (rb_.sweep < index_.slotCount()) {
		const Slot s = static_cast<Slot>(rb_.sweep);
		const Item& it = index_.item(s);
		if (it.live && it.gen != gen_) {
			if (!budget_.allow()) return;
			removeItem(s);
		}
		++rb_.sweep;
		if (++scanned >= 16384) return;  // a frame's scan stays bounded; the rest comes next frame
	}
	rb_.active = false;
}

// ---------------------------------------------------------------------------------------------
// level of detail, node creation and release
// ---------------------------------------------------------------------------------------------

void SceneController::updateLod(double zoom) {
	const Lod next = chooseLod(lod_, cfg_.nominalObjectUnits * zoom, cfg_.boxBelowPx, cfg_.cellBelowPx, cfg_.lodHysteresis);
	if (next == lod_) return;
	lod_ = next;
	lodStale_ = nodes_;  // every node was made for another level of detail
	lodCursor_ = 0;
	wantDirty_ = true;
	cellsDirty_ = true;
	capped_ = false;
}

// Brings the nodes that were made for another level of detail up to date (or releases them, for Cell). The count is a hint;
// a full scan that finds nothing resets it.
void SceneController::convertStale() {
	if (lodStale_ == 0) return;
	const std::size_t slots = index_.slotCount();
	std::size_t scanned = 0;
	while (lodStale_ > 0 && scanned < slots) {
		if (lodCursor_ >= slots) lodCursor_ = 0;
		const Slot s = static_cast<Slot>(lodCursor_);
		const Item& it = index_.item(s);
		if (it.live && it.node != kNoNode && it.nodeLod != lod_) {
			if (!budget_.allow()) return;
			refreshNode(s);
		}
		++lodCursor_;
		++scanned;
	}
	if (scanned >= slots) lodStale_ = 0;
}

// Makes nodes for the objects that are in view and have none, nearest to the camera first, as far as the budget and the
// node cap allow. The list of what to make is rebuilt when something that changes it happened and kept (as a cursor) while
// the budget runs out, so a big arrival is worked off over several frames without starting again from the nearest cell.
void SceneController::materialize() {
	if (lod_ == Lod::Cell) {
		wantDirty_ = false;
		wantComplete_ = true;
		return;
	}
	if (wantDirty_) {
		wantDirty_ = false;
		wantComplete_ = false;
		failedCreate_ = false;
		capped_ = false;  // found out again by the first node that cannot be made
		want_.clear();
		wantBig_.clear();
		wantSlots_.clear();
		wantEntered_ = false;
		wantCell_ = wantItem_ = wantBigPos_ = 0;
		const double spill = cfg_.index.bigUnits * 0.5;
		const double C = cfg_.index.cellSize;
		index_.forEachCell(keepRange_, [&](std::int32_t cx, std::int32_t cy, Cell& cell) {
			if (!cell.hasUnmaterialized()) return;
			if (!index_.cellRect(cx, cy).grown(spill, spill).intersects(keep_)) return;
			want_.push_back({dist2((static_cast<double>(cx) + 0.5) * C, (static_cast<double>(cy) + 0.5) * C, cam_.center), ItemIndex::cellKey(cx, cy)});
		});
		std::sort(want_.begin(), want_.end(), [](const Want& a, const Want& b) { return a.dist2 < b.dist2 || (a.dist2 == b.dist2 && a.key < b.key); });
		for (const Slot s : index_.bigItems()) {
			const Item& it = index_.item(s);
			if (it.node == kNoNode && it.rect().intersects(keep_)) wantBig_.push_back(s);
		}
		std::sort(wantBig_.begin(), wantBig_.end(), [&](Slot a, Slot b) {
			const Item &ia = index_.item(a), &ib = index_.item(b);
			const double da = dist2(ia.x, ia.y, cam_.center), db = dist2(ib.x, ib.y, cam_.center);
			return da < db || (da == db && a < b);
		});
	}
	if (wantComplete_) return;
	while (wantBigPos_ < wantBig_.size()) {
		const Slot s = wantBig_[wantBigPos_];
		const Item& it = index_.item(s);
		if (it.live && it.where == Where::Big && it.node == kNoNode && it.rect().intersects(keep_)) {
			const Made m = tryCreate(s);
			if (m == Made::NoBudget || m == Made::AtCap) return;
		}
		++wantBigPos_;
	}
	while (wantCell_ < want_.size()) {
		if (!wantEntered_) {
			wantEntered_ = true;
			wantItem_ = 0;
			wantSlots_.clear();
			if (const Cell* cell = index_.findCellByKey(want_[wantCell_].key)) wantSlots_ = cell->items;
		}
		// Objects that changed since the copy was made were synchronised on their own (an object that is in view gets its node
		// there), so a slot that now holds something else or nothing is simply looked at as what it is.
		while (wantItem_ < wantSlots_.size()) {
			const Slot s = wantSlots_[wantItem_];
			const Item& it = index_.item(s);
			if (it.live && it.where != Where::Nowhere && it.node == kNoNode && it.rect().intersects(keep_)) {
				const Made m = tryCreate(s);
				if (m == Made::NoBudget || m == Made::AtCap) return;
			}
			++wantItem_;
		}
		++wantCell_;
		wantEntered_ = false;
	}
	wantSlots_.clear();
	wantComplete_ = true;
}

// The cap was lowered below the number of nodes: the nodes farthest from the camera are queued for release, so that what the
// viewer looks at stays drawn with sprites and the rest moves to the aggregate layer.
void SceneController::shedToCap() {
	// Releases that are queued but not forced may be dropped (the object is back inside the release zone by then), so only the
	// forced ones count as already done.
	std::unordered_set<Slot> queued;
	for (std::size_t i = relPos_; i < releases_.size(); ++i)
		if (releases_[i].force) queued.insert(releases_[i].slot);
	std::vector<std::pair<double, Slot>> farItems;
	const Vec2 c = keep_.center();
	auto consider = [&](Slot s) {
		const Item& it = index_.item(s);
		if (it.node == kNoNode || queued.count(s) != 0) return;
		const double dx = static_cast<double>(it.x) - c.x, dy = static_cast<double>(it.y) - c.y;
		farItems.emplace_back(dx * dx + dy * dy, s);
	};
	for (const std::uint64_t key : index_.nodeCells()) {
		const Cell* cell = index_.findCellByKey(key);
		if (cell == nullptr) continue;
		for (const Slot s : cell->items) consider(s);
	}
	for (const Slot s : index_.bigItems()) consider(s);
	if (farItems.size() <= cfg_.maxNodes) return;
	const std::size_t excess = farItems.size() - cfg_.maxNodes;
	const auto farther = [](const std::pair<double, Slot>& a, const std::pair<double, Slot>& b) { return a.first > b.first || (a.first == b.first && a.second < b.second); };
	std::nth_element(farItems.begin(), farItems.begin() + static_cast<std::ptrdiff_t>(excess), farItems.end(), farther);
	for (std::size_t i = 0; i < excess; ++i) releases_.push_back({farItems[i].second, index_.item(farItems[i].second).rid, true});
	wantDirty_ = true;  // objects in view are about to be without a node: the want pass must find that out (and the layer must show them)
	cellsDirty_ = true;
}

void SceneController::drainReleases() {
	if (shedScan_) {
		shedScan_ = false;
		shedToCap();
	}
	if (releaseScan_) {
		releaseScan_ = false;
		// the nodes outside the release zone: whole cells that left the range, and big items that left the zone
		std::vector<std::uint64_t> keys(index_.nodeCells().begin(), index_.nodeCells().end());
		for (const std::uint64_t key : keys) {
			if (releaseRange_.contains(ItemIndex::cellX(key), ItemIndex::cellY(key))) continue;
			const Cell* cell = index_.findCellByKey(key);
			if (cell == nullptr) continue;
			for (const Slot s : cell->items) {
				const Item& it = index_.item(s);
				if (it.node != kNoNode) releases_.push_back({s, it.rid});
			}
		}
		for (const Slot s : index_.bigItems()) {
			const Item& it = index_.item(s);
			if (it.node != kNoNode && outsideRelease(it)) releases_.push_back({s, it.rid});
		}
	}
	while (relPos_ < releases_.size()) {
		if (!budget_.allow()) return;
		const Release r = releases_[relPos_++];
		const Item& it = index_.item(r.slot);
		if (!it.live || it.rid != r.rid || it.node == kNoNode) continue;
		// the camera may have come back since the node was queued
		const bool stillOutside = outsideRelease(it);
		if (stillOutside) releaseNode(r.slot);
		else if (r.force) releaseNode(r.slot, Wake::Wanted);
	}
	releases_.clear();
	relPos_ = 0;
	if (nodes_ > cfg_.maxNodes) shedScan_ = true;  // a safety net: tryCreate and shedToCap keep the cap, but if it is ever above, say so again next frame
}

// ---------------------------------------------------------------------------------------------
// the aggregate layer
// ---------------------------------------------------------------------------------------------

// Sends the aggregate layer to the port if it is needed and something changed. Returns whether it called the port.
bool SceneController::regenerateCells(double zoom) {
	// when every object in view has a node, the layer is empty
	const bool needed = lod_ == Lod::Cell || (cfg_.aggregateWhileBuilding && !wantComplete_) || capped_ || failedCreate_;
	if (!needed) {
		layerActive_ = false;
		cellsDirty_ = false;
		if (!cellsSent_) return false;
		cellQuads_.clear();
		port_.setCells(nullptr, 0);
		cellsSent_ = false;
		return true;
	}
	if (!cellsDirty_ && layerActive_) return false;
	layerActive_ = true;
	cellsDirty_ = false;
	cellQuads_.clear();
	const double C = cfg_.index.cellSize;
	const std::uint64_t occupied = index_.occupiedCells();
	const std::uint64_t estimate = (std::min)(viewRange_.cellCount(), occupied);
	std::int32_t m = 1;
	while (m < (1 << 20) && (C * zoom * m < cfg_.minCellPx || estimate / (static_cast<std::uint64_t>(m) * static_cast<std::uint64_t>(m)) > cfg_.maxCellQuads)) m *= 2;

	// the quad of what a cell (or a group of m x m cells) has that no node draws
	auto emit = [&](double area, double r, double g, double b, double side, double cx, double cy) {
		if (!(area > 1e-9)) return;
		CellQuad q;
		q.x = static_cast<float>(cx);
		q.y = static_cast<float>(cy);
		q.size = static_cast<float>(side);
		auto channel = [&](double sum) { return static_cast<std::uint8_t>((std::min)(255.0, (std::max)(0.0, sum / area + 0.5))); };
		q.color = Rgb{channel(r), channel(g), channel(b)};
		const double coverage = area / (side * side);
		q.alpha = static_cast<float>((std::min)(1.0, (std::max)(cfg_.cellMinAlpha, coverage * cfg_.cellAlphaGain)));
		cellQuads_.push_back(q);
	};
	if (m == 1) {
		index_.forEachCell(viewRange_, [&](std::int32_t cx, std::int32_t cy, Cell& cell) {
			if (cell.all.count == cell.withNode.count) return;  // everything in it is drawn by nodes
			emit(cell.all.area - cell.withNode.area, cell.all.r - cell.withNode.r, cell.all.g - cell.withNode.g, cell.all.b - cell.withNode.b, C,
				(static_cast<double>(cx) + 0.5) * C, (static_cast<double>(cy) + 0.5) * C);
		});
	} else {
		groups_.clear();
		index_.forEachCell(viewRange_, [&](std::int32_t cx, std::int32_t cy, Cell& cell) {
			if (cell.all.count == cell.withNode.count) return;
			Acc& a = groups_[ItemIndex::cellKey(floorDiv(cx, m), floorDiv(cy, m))];
			a.area += cell.all.area - cell.withNode.area;
			a.r += cell.all.r - cell.withNode.r;
			a.g += cell.all.g - cell.withNode.g;
			a.b += cell.all.b - cell.withNode.b;
			++a.count;
		});
		const double side = C * m;
		for (const auto& [key, a] : groups_) {
			emit(a.area, a.r, a.g, a.b, side, (static_cast<double>(ItemIndex::cellX(key)) + 0.5) * side, (static_cast<double>(ItemIndex::cellY(key)) + 0.5) * side);
		}
	}
	// deterministic order for the port (and for tests)
	std::sort(cellQuads_.begin(), cellQuads_.end(), [](const CellQuad& a, const CellQuad& b) { return a.y < b.y || (a.y == b.y && a.x < b.x); });
	port_.setCells(cellQuads_.data(), cellQuads_.size());
	cellsSent_ = !cellQuads_.empty();
	return true;
}

bool SceneController::indexCurrent() const {
	return !rb_.active && !rebuildRequested_ && pending(incoming_.size(), inPos_) == 0 && pending(lazy_.size(), lazyPos_) == 0;
}

Rect SceneController::levelBounds(double nowMs, const gdtl::State& st) {
	// What was worked out is kept for boundsRefreshMs while the level changes, and thrown away at once when the replay jumped.
	if (boundsEpoch_ == epoch_ && !(boundsDirty_ && nowMs - boundsAt_ >= cfg_.boundsRefreshMs)) return bounds_;
	// The index says how big the level is only when it has caught up with the state. Until then (a rebuild is under way, changes
	// are waiting) it still holds the level as it was, so the state itself is asked: one pass over it, at most once per refresh
	// interval. That is what makes the camera land on the new level straight after a seek instead of drifting to where the old
	// level was and coming back.
	bounds_ = indexCurrent() ? index_.extent(cfg_.outlierFraction) : stateExtent(st, cfg_.index, cfg_.outlierFraction);
	boundsEpoch_ = epoch_;
	boundsAt_ = nowMs;
	boundsDirty_ = false;
	return bounds_;
}

// ---------------------------------------------------------------------------------------------
// one frame
// ---------------------------------------------------------------------------------------------

SceneFrame SceneController::update(const gdtl::State& st, const Camera& camera, Size viewport) {
	SceneFrame fr;
	if (viewport.w > 0.0 && viewport.h > 0.0) vp_ = viewport;
	cam_ = camera;
	if (!(cam_.zoom > 0.0) || !std::isfinite(cam_.zoom)) cam_.zoom = 1.0;
	if (!std::isfinite(cam_.center.x) || !std::isfinite(cam_.center.y)) cam_.center = Vec2{};

	const Rect view = visibleRect(cam_, vp_);
	keep_ = view.grown(view.width() * cfg_.keepMargin, view.height() * cfg_.keepMargin);
	release_ = view.grown(view.width() * cfg_.releaseMargin, view.height() * cfg_.releaseMargin);
	updateLod(cam_.zoom);
	if (!(keep_ == prevKeep_)) {  // objects at the edge may have come inside the zone even when no whole cell did
		prevKeep_ = keep_;
		wantDirty_ = true;
		++keepEpoch_;  // the nodes that are outside the zone are not the same ones
	}
	const auto spill = static_cast<std::int32_t>(std::ceil(cfg_.index.bigUnits * 0.5 / cfg_.index.cellSize));
	const CellRange plainRelease = index_.rangeOf(release_);
	const CellRange kr = grown(index_.rangeOf(keep_), spill), rr = grown(plainRelease, spill), vr = index_.rangeOf(view);
	if (!(kr == keepRange_)) {
		keepRange_ = kr;
		wantDirty_ = true;
	}
	if (!(rr == releaseRange_)) {
		releaseRange_ = rr;
		const Rect lo = index_.cellRect(plainRelease.cx0, plainRelease.cy0), hi = index_.cellRect(plainRelease.cx1, plainRelease.cy1);
		releaseHull_ = Rect{lo.x0, lo.y0, hi.x1, hi.y1};
		releaseScan_ = true;
	}
	if (!(vr == viewRange_)) {
		viewRange_ = vr;
		cellsDirty_ = true;
	}
	if (rebuildRequested_) {
		rebuildRequested_ = false;
		startRebuild();
	}

	budget_.begin(cfg_.frameBudgetMs, cfg_.minOpsPerFrame);
	drainIncoming(st);
	stepClassify(st);
	convertStale();
	materialize();
	drainLazy(st);
	drainReleases();
	stepSweep();
	if (capped_ && !capHolds()) {  // room appeared, or what was waiting for it is gone: look at what is in view again next frame
		capped_ = false;
		wantDirty_ = true;
	}
	fr.cellsChanged = regenerateCells(cam_.zoom);
	fr.ops = budget_.ops();
	fr.spentMs = budget_.spentMs();
	fr.backlog = backlog();
	fr.idle = idle();
	return fr;
}

} // namespace ltl::view
