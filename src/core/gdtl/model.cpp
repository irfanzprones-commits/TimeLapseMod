#include "core/gdtl/model.hpp"
#include <bit>
#include <type_traits>

namespace ltl::gdtl {
namespace {

inline bool same(float a, float b) { return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b); }

template <class T> struct TypeId;  // maps an event struct to its wire type id
#define LTL_TYPE_ID(T, id) template <> struct TypeId<T> { static constexpr std::uint64_t value = id; }
LTL_TYPE_ID(SessionStart, evt::kSessionStart);
LTL_TYPE_ID(SessionEnd, evt::kSessionEnd);
LTL_TYPE_ID(RecordingPaused, evt::kRecordingPaused);
LTL_TYPE_ID(RecordingResumed, evt::kRecordingResumed);
LTL_TYPE_ID(Bookmark, evt::kBookmark);
LTL_TYPE_ID(ObjectsCreated, evt::kObjectsCreated);
LTL_TYPE_ID(ObjectsDeleted, evt::kObjectsDeleted);
LTL_TYPE_ID(ObjectsTransformed, evt::kObjectsTransformed);
LTL_TYPE_ID(ObjectsPropertyChanged, evt::kObjectsPropertyChanged);
LTL_TYPE_ID(LevelSettingsChanged, evt::kLevelSettingsChanged);
LTL_TYPE_ID(UndoApplied, evt::kUndoApplied);
LTL_TYPE_ID(RedoApplied, evt::kRedoApplied);
LTL_TYPE_ID(CameraMoved, evt::kCameraMoved);
LTL_TYPE_ID(SelectionChanged, evt::kSelectionChanged);
LTL_TYPE_ID(CursorMoved, evt::kCursorMoved);
LTL_TYPE_ID(MouseClick, evt::kMouseClick);
LTL_TYPE_ID(LayerChanged, evt::kLayerChanged);
#undef LTL_TYPE_ID

bool eqSettings(const std::vector<SettingEntry>& a, const std::vector<SettingEntry>& b) {
	if (a.size() != b.size()) return false;
	for (std::size_t i = 0; i < a.size(); ++i)
		if (a[i].key != b[i].key || a[i].removed != b[i].removed || (!a[i].removed && a[i].value != b[i].value)) return false;
	return true;
}

bool eqObjects(const std::vector<ObjectRecord>& a, const std::vector<ObjectRecord>& b, std::uint32_t columns) {
	if (a.size() != b.size()) return false;
	for (std::size_t i = 0; i < a.size(); ++i)
		if (!exactlyEqual(a[i], b[i], columns)) return false;
	return true;
}

bool eqPayload(const EventPayload& pa, const EventPayload& pb) {
	if (pa.index() != pb.index()) return false;
	return std::visit([&](const auto& a) -> bool {
		using T = std::decay_t<decltype(a)>;
		const T& b = std::get<T>(pb);
		if constexpr (std::is_same_v<T, SessionStart>)
			return a.wallClockUnixMs == b.wallClockUnixMs && a.utcOffsetMinutes == b.utcOffsetMinutes &&
				a.gdVersion == b.gdVersion && a.modVersion == b.modVersion &&
				a.recordingFlags == b.recordingFlags && a.cosmeticSampleMs == b.cosmeticSampleMs;
		else if constexpr (std::is_same_v<T, SessionEnd>)
			return a.wallClockUnixMs == b.wallClockUnixMs && a.reason == b.reason;
		else if constexpr (std::is_same_v<T, RecordingPaused>)
			return a.wallClockUnixMs == b.wallClockUnixMs && a.reason == b.reason;
		else if constexpr (std::is_same_v<T, RecordingResumed>)
			return a.wallClockUnixMs == b.wallClockUnixMs;
		else if constexpr (std::is_same_v<T, Bookmark>)
			return a.label == b.label;
		else if constexpr (std::is_same_v<T, ObjectsCreated>)
			return a.origin == b.origin && eqObjects(a.objects, b.objects, col::kAll);
		else if constexpr (std::is_same_v<T, ObjectsDeleted>)
			return a.ids == b.ids;
		else if constexpr (std::is_same_v<T, ObjectsTransformed> || std::is_same_v<T, ObjectsPropertyChanged>)
			return a.columns == b.columns && eqObjects(a.objects, b.objects, a.columns);
		else if constexpr (std::is_same_v<T, LevelSettingsChanged>)
			return eqSettings(a.changes, b.changes);
		else if constexpr (std::is_same_v<T, UndoApplied> || std::is_same_v<T, RedoApplied>)
			return a.steps == b.steps;
		else if constexpr (std::is_same_v<T, CameraMoved>)
			return same(a.x, b.x) && same(a.y, b.y) && same(a.zoom, b.zoom);
		else if constexpr (std::is_same_v<T, SelectionChanged>)
			return a.ids == b.ids;
		else if constexpr (std::is_same_v<T, CursorMoved>)
			return same(a.x, b.x) && same(a.y, b.y);
		else if constexpr (std::is_same_v<T, MouseClick>)
			return same(a.x, b.x) && same(a.y, b.y) && a.button == b.button && a.pressed == b.pressed;
		else if constexpr (std::is_same_v<T, LayerChanged>)
			return a.editorLayer == b.editorLayer && same(a.gridSize, b.gridSize) && same(a.zoom, b.zoom);
		else if constexpr (std::is_same_v<T, UnknownEvent>)
			return a.type == b.type && a.payload == b.payload;  // `undecodable` is reader metadata
		else
			return false;
	}, pa);
}

} // namespace

std::uint64_t eventTypeId(const EventPayload& p) {
	return std::visit([](const auto& e) -> std::uint64_t {
		using T = std::decay_t<decltype(e)>;
		if constexpr (std::is_same_v<T, UnknownEvent>) return e.type;
		else return TypeId<T>::value;
	}, p);
}

const char* eventName(std::uint64_t id) {
	switch (id) {
		case evt::kSessionStart: return "SessionStart";
		case evt::kSessionEnd: return "SessionEnd";
		case evt::kRecordingPaused: return "RecordingPaused";
		case evt::kRecordingResumed: return "RecordingResumed";
		case evt::kBookmark: return "Bookmark";
		case evt::kObjectsCreated: return "ObjectsCreated";
		case evt::kObjectsDeleted: return "ObjectsDeleted";
		case evt::kObjectsTransformed: return "ObjectsTransformed";
		case evt::kObjectsPropertyChanged: return "ObjectsPropertyChanged";
		case evt::kLevelSettingsChanged: return "LevelSettingsChanged";
		case evt::kUndoApplied: return "UndoApplied";
		case evt::kRedoApplied: return "RedoApplied";
		case evt::kCameraMoved: return "CameraMoved";
		case evt::kSelectionChanged: return "SelectionChanged";
		case evt::kCursorMoved: return "CursorMoved";
		case evt::kMouseClick: return "MouseClick";
		case evt::kLayerChanged: return "LayerChanged";
		default: return "Unknown";
	}
}

bool isCosmetic(const Event& e) { return isCosmeticType(eventTypeId(e.payload)); }

bool exactlyEqual(const PropValue& a, const PropValue& b) {
	if (a.index() != b.index()) return false;
	switch (a.index()) {
		case 0: return true;
		case 1: return std::get<1>(a) == std::get<1>(b);
		case 2: return same(std::get<2>(a), std::get<2>(b));
		case 3: return std::get<3>(a) == std::get<3>(b);
		case 4: return std::get<4>(a) == std::get<4>(b);
	}
	return false;
}

bool exactlyEqual(const ObjectRecord& a, const ObjectRecord& b, std::uint32_t c) {
	if (a.rid != b.rid) return false;
	if ((c & col::kKey) && a.key != b.key) return false;
	if ((c & col::kX) && !same(a.x, b.x)) return false;
	if ((c & col::kY) && !same(a.y, b.y)) return false;
	if ((c & col::kRotation) && !same(a.rotation, b.rotation)) return false;
	if ((c & col::kScaleX) && !same(a.scaleX, b.scaleX)) return false;
	if ((c & col::kScaleY) && !same(a.scaleY, b.scaleY)) return false;
	if ((c & col::kFlags) && a.flags != b.flags) return false;
	if ((c & col::kZLayer) && a.zLayer != b.zLayer) return false;
	if ((c & col::kZOrder) && a.zOrder != b.zOrder) return false;
	if ((c & col::kColorBase) && a.colorBase != b.colorBase) return false;
	if ((c & col::kColorDetail) && a.colorDetail != b.colorDetail) return false;
	if (c & col::kProps) {
		if (a.props.size() != b.props.size()) return false;
		for (std::size_t i = 0; i < a.props.size(); ++i)
			if (a.props[i].key != b.props[i].key || !exactlyEqual(a.props[i].value, b.props[i].value)) return false;
	}
	return true;
}

bool exactlyEqual(const ObjectRecord& a, const ObjectRecord& b) { return exactlyEqual(a, b, col::kAll); }

bool exactlyEqual(const Event& a, const Event& b) {
	return a.t == b.t && a.action == b.action && eqPayload(a.payload, b.payload);
}

bool exactlyEqual(const Snapshot& a, const Snapshot& b) {
	if (a.nextRid != b.nextRid || !eqSettings(a.settings, b.settings) || a.selection != b.selection) return false;
	if (a.camera.has_value() != b.camera.has_value()) return false;
	if (a.camera && !(same(a.camera->x, b.camera->x) && same(a.camera->y, b.camera->y) && same(a.camera->zoom, b.camera->zoom)))
		return false;
	return eqObjects(a.objects, b.objects, col::kAll);
}

} // namespace ltl::gdtl
