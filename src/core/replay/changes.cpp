#include "core/replay/changes.hpp"

#include <algorithm>
#include <bit>

namespace ltl::replay {

using namespace gdtl;

void ChangeSet::clear() {
	rebuild = settingsChanged = cameraChanged = selectionChanged = false;
	eventsApplied = 0;
	changed.clear();
	removed.clear();
	changedIndex_.clear();
	removedIds_.clear();
}

void ChangeSet::dropChanged(std::size_t index) {
	changedIndex_.erase(changed[index].rid);
	if (index + 1 != changed.size()) {
		changed[index] = changed.back();
		changedIndex_[changed[index].rid] = index;
	}
	changed.pop_back();
}

void ChangeSet::markCreated(ObjectId rid, std::uint8_t flags) {
	flags = static_cast<std::uint8_t>(flags | change::Created);
	const auto it = changedIndex_.find(rid);
	if (it != changedIndex_.end()) {
		changed[it->second].flags = static_cast<std::uint8_t>(changed[it->second].flags | flags);
		return;
	}
	changedIndex_[rid] = changed.size();
	changed.push_back(ObjectChange{rid, flags});
}

void ChangeSet::markModified(ObjectId rid, std::uint8_t flags) {
	if (flags == 0) return;
	const auto it = changedIndex_.find(rid);
	if (it != changedIndex_.end()) {
		changed[it->second].flags = static_cast<std::uint8_t>(changed[it->second].flags | flags);
		return;
	}
	changedIndex_[rid] = changed.size();
	changed.push_back(ObjectChange{rid, flags});
}

void ChangeSet::markDeleted(const ObjectRecord& rec) {
	const auto it = changedIndex_.find(rec.rid);
	if (it != changedIndex_.end()) {
		const bool newThisTime = (changed[it->second].flags & change::Created) != 0 && removedIds_.count(rec.rid) == 0;
		dropChanged(it->second);
		if (newThisTime) return;  // created and deleted since the last look: the consumer never has to know
	}
	if (removedIds_.insert(rec.rid).second) removed.push_back(rec);
}

void ChangeSet::noteEvent(const State& before, const Event& e) {
	++eventsApplied;
	std::visit([&](const auto& ev) {
		using T = std::decay_t<decltype(ev)>;
		if constexpr (std::is_same_v<T, ObjectsCreated>) {
			const std::uint8_t origin = ev.origin == CreateOrigin::Pasted ? change::Pasted : ev.origin == CreateOrigin::Duplicated ? change::Duplicated : 0;
			for (const ObjectRecord& rec : ev.objects) {
				const auto old = before.objects.find(rec.rid);
				if (old != before.objects.end()) markDeleted(old->second);  // replaced: the consumer drops the old one first
				markCreated(rec.rid, origin);
			}
		} else if constexpr (std::is_same_v<T, ObjectsDeleted>) {
			for (const ObjectId id : ev.ids) {
				const auto old = before.objects.find(id);
				if (old != before.objects.end()) markDeleted(old->second);
			}
		} else if constexpr (std::is_same_v<T, ObjectsTransformed> || std::is_same_v<T, ObjectsPropertyChanged>) {
			std::uint8_t flags = 0;
			if (ev.columns & col::kTransform) flags |= change::Transformed;
			if (ev.columns & col::kProperty) flags |= change::PropsChanged;
			for (const ObjectRecord& rec : ev.objects)
				if (before.objects.count(rec.rid) != 0) markModified(rec.rid, flags);
		} else if constexpr (std::is_same_v<T, LevelSettingsChanged>) {
			settingsChanged = true;
		} else if constexpr (std::is_same_v<T, CameraMoved>) {
			cameraChanged = true;
		} else if constexpr (std::is_same_v<T, SelectionChanged>) {
			selectionChanged = true;
		}
	}, e.payload);
}

void ChangeSet::merge(const ChangeSet& later) {
	eventsApplied += later.eventsApplied;
	settingsChanged = settingsChanged || later.settingsChanged;
	cameraChanged = cameraChanged || later.cameraChanged;
	selectionChanged = selectionChanged || later.selectionChanged;
	if (later.rebuild) rebuild = true;
	if (rebuild) return;  // the consumer rebuilds from the state: the lists no longer matter
	for (const ObjectRecord& rec : later.removed) markDeleted(rec);
	for (const ObjectChange& c : later.changed) {
		if (c.flags & change::Created) markCreated(c.rid, static_cast<std::uint8_t>(c.flags & ~change::Created));
		else markModified(c.rid, c.flags);
	}
}

namespace {

bool sameBits(float a, float b) { return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b); }

std::uint8_t differenceFlags(const ObjectRecord& a, const ObjectRecord& b) {
	std::uint8_t flags = 0;
	if (!sameBits(a.x, b.x) || !sameBits(a.y, b.y) || !sameBits(a.rotation, b.rotation) || !sameBits(a.scaleX, b.scaleX) ||
		!sameBits(a.scaleY, b.scaleY) || a.flags != b.flags)
		flags |= change::Transformed;
	if (a.key != b.key || a.zLayer != b.zLayer || a.zOrder != b.zOrder || a.colorBase != b.colorBase || a.colorDetail != b.colorDetail ||
		!exactlyEqual(a, b, col::kProps))
		flags |= change::PropsChanged;
	return flags;
}

bool sameCamera(const std::optional<CameraState>& a, const std::optional<CameraState>& b) {
	if (a.has_value() != b.has_value()) return false;
	return !a || (sameBits(a->x, b->x) && sameBits(a->y, b->y) && sameBits(a->zoom, b->zoom));
}

} // namespace

void diffStates(const State& from, const State& to, ChangeSet& out) {
	out.clear();
	auto a = from.objects.begin();
	auto b = to.objects.begin();
	while (a != from.objects.end() || b != to.objects.end()) {
		if (b == to.objects.end() || (a != from.objects.end() && a->first < b->first)) {
			out.removed.push_back(a->second);
			++a;
		} else if (a == from.objects.end() || b->first < a->first) {
			out.changed.push_back(ObjectChange{b->first, change::Created});
			++b;
		} else {
			if (!exactlyEqual(a->second, b->second)) {
				const std::uint8_t flags = differenceFlags(a->second, b->second);
				out.changed.push_back(ObjectChange{b->first, flags != 0 ? flags : change::PropsChanged});
			}
			++a;
			++b;
		}
	}
	out.settingsChanged = from.settings != to.settings;
	out.cameraChanged = !sameCamera(from.camera, to.camera);
	out.selectionChanged = from.selection != to.selection;
	out.rebuild = out.changed.size() + out.removed.size() > (std::max)(std::size_t{1024}, from.objects.size() / 2);
}

} // namespace ltl::replay
