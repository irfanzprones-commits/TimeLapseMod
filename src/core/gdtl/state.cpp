#include "core/gdtl/state.hpp"

#include <algorithm>
#include <bit>
#include <type_traits>

namespace ltl::gdtl {

namespace {

bool sameBits(float a, float b) { return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b); }

bool keyLess(const Prop& a, const Prop& b) { return a.key < b.key; }

} // namespace

bool propsAreNormalized(const std::vector<Prop>& props) {
	for (std::size_t i = 0; i < props.size(); ++i) {
		if (props[i].value.index() == 0) return false;
		if (i != 0 && !(props[i - 1].key < props[i].key)) return false;
	}
	return true;
}

void normalizeProps(std::vector<Prop>& props) {
	if (propsAreNormalized(props)) return;
	// stable sort keeps the original order among equal keys, so "the last duplicate wins" is the back of each run
	std::stable_sort(props.begin(), props.end(), keyLess);
	std::vector<Prop> out;
	out.reserve(props.size());
	for (std::size_t i = 0; i < props.size(); ++i) {
		const bool lastOfRun = i + 1 == props.size() || props[i + 1].key != props[i].key;
		if (lastOfRun && props[i].value.index() != 0) out.push_back(std::move(props[i]));
	}
	props = std::move(out);
}

ObjectDelta diffObjects(const ObjectRecord& a, const ObjectRecord& b) {
	ObjectDelta d;
	if (!sameBits(a.x, b.x)) d.transformCols |= col::kX;
	if (!sameBits(a.y, b.y)) d.transformCols |= col::kY;
	if (!sameBits(a.rotation, b.rotation)) d.transformCols |= col::kRotation;
	if (!sameBits(a.scaleX, b.scaleX)) d.transformCols |= col::kScaleX;
	if (!sameBits(a.scaleY, b.scaleY)) d.transformCols |= col::kScaleY;
	if (a.flags != b.flags) d.transformCols |= col::kFlags;

	if (a.key != b.key) d.propertyCols |= col::kKey;
	if (a.zLayer != b.zLayer) d.propertyCols |= col::kZLayer;
	if (a.zOrder != b.zOrder) d.propertyCols |= col::kZOrder;
	if (a.colorBase != b.colorBase) d.propertyCols |= col::kColorBase;
	if (a.colorDetail != b.colorDetail) d.propertyCols |= col::kColorDetail;

	std::size_t i = 0, j = 0;
	while (i < a.props.size() || j < b.props.size()) {
		if (j == b.props.size() || (i < a.props.size() && a.props[i].key < b.props[j].key)) {
			d.props.push_back(Prop{a.props[i].key, std::monostate{}});  // removed
			++i;
		} else if (i == a.props.size() || b.props[j].key < a.props[i].key) {
			d.props.push_back(b.props[j]);  // added
			++j;
		} else {
			if (!exactlyEqual(a.props[i].value, b.props[j].value)) d.props.push_back(b.props[j]);
			++i;
			++j;
		}
	}
	return d;
}

std::vector<SettingEntry> diffSettings(const std::map<std::string, std::string>& before, const std::vector<SettingEntry>& after) {
	std::vector<SettingEntry> out;
	std::map<std::string, const SettingEntry*> next;
	for (const SettingEntry& e : after) {
		if (!e.removed) next[e.key] = &e;
	}
	auto bi = before.begin();
	auto ni = next.begin();
	while (bi != before.end() || ni != next.end()) {
		if (ni == next.end() || (bi != before.end() && bi->first < ni->first)) {
			out.push_back(SettingEntry{bi->first, std::string{}, true});
			++bi;
		} else if (bi == before.end() || ni->first < bi->first) {
			out.push_back(SettingEntry{ni->first, ni->second->value, false});
			++ni;
		} else {
			if (bi->second != ni->second->value) out.push_back(SettingEntry{ni->first, ni->second->value, false});
			++bi;
			++ni;
		}
	}
	return out;
}

State State::fromSnapshot(const Snapshot& s) {
	State st;
	st.nextRid = s.nextRid;
	for (const SettingEntry& e : s.settings) {
		if (!e.removed) st.settings[e.key] = e.value;
	}
	st.camera = s.camera;
	st.selection = s.selection;
	// A snapshot lists its objects by ascending rid, so each record goes after the one before it: with a hint that is O(1)
	// instead of a search of the whole tree (a keyframe of a 50,000-object level is restored on every backward seek).
	// Anything out of order (a snapshot that did not come from this code) still ends up exactly where operator[] puts it.
	ObjectId last = 0;
	for (const ObjectRecord& o : s.objects) {
		if (o.rid > last) st.objects.emplace_hint(st.objects.end(), o.rid, o);
		else st.objects[o.rid] = o;
		last = (std::max)(last, o.rid);
		st.nextRid = (std::max)(st.nextRid, o.rid + 1);
	}
	return st;
}

Snapshot State::toSnapshot() const {
	Snapshot s;
	s.nextRid = nextRid;
	s.settings.reserve(settings.size());
	for (const auto& [k, v] : settings) s.settings.push_back(SettingEntry{k, v, false});
	s.camera = camera;
	s.selection = selection;
	s.objects.reserve(objects.size());
	for (const auto& [rid, o] : objects) s.objects.push_back(o);
	return s;
}

void State::applyPropChanges(std::vector<Prop>& props, const std::vector<Prop>& changes) {
	for (const Prop& c : changes) {
		auto it = std::lower_bound(props.begin(), props.end(), c.key, [](const Prop& p, std::uint32_t k) { return p.key < k; });
		const bool present = it != props.end() && it->key == c.key;
		if (c.value.index() == 0) {
			if (present) props.erase(it);
		} else if (present) {
			it->value = c.value;
		} else {
			props.insert(it, c);
		}
	}
}

void State::applyColumns(ObjectRecord& dst, const ObjectRecord& src, std::uint32_t c) {
	if (c & col::kKey) dst.key = src.key;
	if (c & col::kX) dst.x = src.x;
	if (c & col::kY) dst.y = src.y;
	if (c & col::kRotation) dst.rotation = src.rotation;
	if (c & col::kScaleX) dst.scaleX = src.scaleX;
	if (c & col::kScaleY) dst.scaleY = src.scaleY;
	if (c & col::kFlags) dst.flags = src.flags;
	if (c & col::kZLayer) dst.zLayer = src.zLayer;
	if (c & col::kZOrder) dst.zOrder = src.zOrder;
	if (c & col::kColorBase) dst.colorBase = src.colorBase;
	if (c & col::kColorDetail) dst.colorDetail = src.colorDetail;
	if (c & col::kProps) applyPropChanges(dst.props, src.props);
}

void State::apply(const Event& e) {
	std::visit([&](const auto& ev) {
		using T = std::decay_t<decltype(ev)>;
		if constexpr (std::is_same_v<T, ObjectsCreated>) {
			for (const ObjectRecord& o : ev.objects) {
				objects[o.rid] = o;
				nextRid = (std::max)(nextRid, o.rid + 1);
			}
		} else if constexpr (std::is_same_v<T, ObjectsDeleted>) {
			for (ObjectId id : ev.ids) objects.erase(id);
		} else if constexpr (std::is_same_v<T, ObjectsTransformed> || std::is_same_v<T, ObjectsPropertyChanged>) {
			for (const ObjectRecord& rec : ev.objects) {
				const auto it = objects.find(rec.rid);
				if (it != objects.end()) applyColumns(it->second, rec, ev.columns);
			}
		} else if constexpr (std::is_same_v<T, LevelSettingsChanged>) {
			for (const SettingEntry& c : ev.changes) {
				if (c.removed) settings.erase(c.key);
				else settings[c.key] = c.value;
			}
		} else if constexpr (std::is_same_v<T, CameraMoved>) {
			camera = CameraState{ev.x, ev.y, ev.zoom};
		} else if constexpr (std::is_same_v<T, SelectionChanged>) {
			selection = ev.ids;
		}
		// everything else carries no replay state
	}, e.payload);
}

} // namespace ltl::gdtl
