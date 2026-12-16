#include "core/view/highlights.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace ltl::view {

Rgb highlightColor(HighlightKind kind) {
	switch (kind) {
		case HighlightKind::Created: return Rgb{90, 230, 110};
		case HighlightKind::Pasted: return Rgb{90, 200, 255};
		case HighlightKind::Duplicated: return Rgb{160, 150, 255};
		case HighlightKind::Modified: return Rgb{255, 205, 70};
		case HighlightKind::Removed: return Rgb{255, 80, 80};
	}
	return Rgb{};
}

void HighlightTracker::setConfig(const HighlightConfig& cfg) {
	cfg_ = cfg;
	if (!cfg_.enabled) entries_.clear();
	if (entries_.size() > cfg_.maxActive) entries_.erase(entries_.begin(), entries_.end() - static_cast<std::ptrdiff_t>(cfg_.maxActive));
}

bool HighlightTracker::makeEntry(const gdtl::ObjectRecord& rec, HighlightKind kind, const IObjectMetrics& metrics, double nowMs, Entry& out) {
	if (!std::isfinite(rec.x) || !std::isfinite(rec.y) || !std::isfinite(rec.rotation) || !std::isfinite(rec.scaleX) || !std::isfinite(rec.scaleY)) return false;
	const Size nat = metrics.naturalSize(rec.key);
	out.rid = rec.rid;
	out.kind = kind;
	out.startMs = nowMs;
	out.x = static_cast<double>(rec.x);
	out.y = static_cast<double>(rec.y);
	out.w = (std::min)(nat.w * std::fabs(static_cast<double>(rec.scaleX)), 1.0e7);
	out.h = (std::min)(nat.h * std::fabs(static_cast<double>(rec.scaleY)), 1.0e7);
	out.rotation = static_cast<double>(rec.rotation);
	return true;
}

void HighlightTracker::note(const replay::ChangeSet& cs, const gdtl::State& st, const IObjectMetrics& metrics, double nowMs, const Rect& relevant, Vec2 centre) {
	if (!cfg_.enabled) return;
	if (cs.rebuild) {  // a jump: nothing "happened"
		entries_.clear();
		return;
	}
	std::vector<Entry> fresh;
	auto consider = [&](const gdtl::ObjectRecord& rec, HighlightKind kind) {
		Entry e;
		if (!makeEntry(rec, kind, metrics, nowMs, e)) return;
		const double reach = (std::max)(e.w, e.h);  // rotation can stretch the box up to its diagonal
		if (!relevant.intersects(Rect::around(Vec2{e.x, e.y}, reach, reach))) return;
		fresh.push_back(e);
	};
	// At most maxScan entries of each list are looked at. A longer list (a mass edit) is sampled evenly over its whole length, not
	// by its first entries, so a big paste lights up wherever it is. A mass TRANSFORM is not shown at all: a random few of fifty
	// thousand objects flashing would be noise, and everything moving is the picture already.
	const std::size_t cap = (std::max<std::size_t>)(1, cfg_.maxScan);
	const std::size_t nChanged = cs.changed.size();
	const bool mass = nChanged > cap;
	const std::size_t strideChanged = mass ? (nChanged + cap - 1) / cap : 1;
	for (std::size_t i = 0; i < nChanged; i += strideChanged) {
		const replay::ObjectChange& c = cs.changed[i];
		const bool created = (c.flags & replay::change::Created) != 0;
		if (mass && !created) continue;
		const auto it = st.objects.find(c.rid);
		if (it == st.objects.end()) continue;
		HighlightKind kind = HighlightKind::Modified;
		if (created) kind = (c.flags & replay::change::Pasted) ? HighlightKind::Pasted : (c.flags & replay::change::Duplicated) ? HighlightKind::Duplicated : HighlightKind::Created;
		consider(it->second, kind);
	}
	const std::size_t nRemoved = cs.removed.size();
	const std::size_t strideRemoved = nRemoved > cap ? (nRemoved + cap - 1) / cap : 1;
	for (std::size_t i = 0; i < nRemoved; i += strideRemoved) consider(cs.removed[i], HighlightKind::Removed);
	if (fresh.empty()) return;
	// too many: keep the ones nearest to the camera
	if (fresh.size() > cfg_.maxActive) {
		auto d2 = [&](const Entry& e) {
			const double dx = e.x - centre.x, dy = e.y - centre.y;
			return dx * dx + dy * dy;
		};
		std::nth_element(fresh.begin(), fresh.begin() + static_cast<std::ptrdiff_t>(cfg_.maxActive), fresh.end(), [&](const Entry& a, const Entry& b) { return d2(a) < d2(b); });
		fresh.resize(cfg_.maxActive);
	}
	// an object noted again replaces its older entry
	std::unordered_map<gdtl::ObjectId, bool> again;
	again.reserve(fresh.size());
	for (const Entry& e : fresh) again.emplace(e.rid, true);
	entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return again.count(e.rid) != 0; }), entries_.end());
	entries_.insert(entries_.end(), fresh.begin(), fresh.end());
	if (entries_.size() > cfg_.maxActive) entries_.erase(entries_.begin(), entries_.end() - static_cast<std::ptrdiff_t>(cfg_.maxActive));  // the oldest go
}

void HighlightTracker::emit(double nowMs, double zoom, std::vector<HighlightQuad>& out) {
	out.clear();
	entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return nowMs - e.startMs >= cfg_.durationMs; }), entries_.end());
	const double minUnits = zoom > 0.0 ? cfg_.minPx / zoom : cfg_.minPx;
	for (const Entry& e : entries_) {
		const double age = (std::max)(0.0, nowMs - e.startMs) / cfg_.durationMs;  // 0 .. 1
		const double fade = 1.0 - age;
		HighlightQuad q;
		q.x = static_cast<float>(e.x);
		q.y = static_cast<float>(e.y);
		q.w = static_cast<float>((std::max)(e.w + 2.0, minUnits));
		q.h = static_cast<float>((std::max)(e.h + 2.0, minUnits));
		q.rotation = static_cast<float>(e.rotation);
		q.color = highlightColor(e.kind);
		q.alpha = static_cast<float>(cfg_.peakAlpha * fade * fade);
		out.push_back(q);
	}
}

} // namespace ltl::view
