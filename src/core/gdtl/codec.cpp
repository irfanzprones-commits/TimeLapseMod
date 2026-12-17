#include "core/gdtl/codec.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <type_traits>

namespace ltl::gdtl {
namespace {

constexpr double kFixedScale = 1000.0;
constexpr double kMaxFixedMagnitude = 9.0e15;  // < 2^53: integers are exact in a double
constexpr std::size_t kReserveCap = 1u << 16;  // never pre-allocate more than this from untrusted counts

inline std::uint32_t bitsOf(float f) { return std::bit_cast<std::uint32_t>(f); }
inline const std::uint32_t kOneBits = std::bit_cast<std::uint32_t>(1.0f);

// varints that must fit in 32 bits / int32
inline std::uint32_t u32v(ByteReader& r) {
	const std::uint64_t v = r.varint();
	if (v > std::numeric_limits<std::uint32_t>::max()) { r.fail(); return 0; }
	return static_cast<std::uint32_t>(v);
}
inline std::int32_t i32v(ByteReader& r) {
	const std::int64_t v = r.svarint();
	if (v < std::numeric_limits<std::int32_t>::min() || v > std::numeric_limits<std::int32_t>::max()) { r.fail(); return 0; }
	return static_cast<std::int32_t>(v);
}

// ---- property values ----
void putPropValue(ByteWriter& w, const PropValue& v) {
	switch (v.index()) {
		case 0: w.u8(0); break;
		case 1: w.u8(1); w.svarint(std::get<1>(v)); break;
		case 2: w.u8(2); w.f32(std::get<2>(v)); break;
		case 3: w.u8(3); w.string(std::get<3>(v)); break;
		case 4: {
			w.u8(4);
			const auto& l = std::get<4>(v);
			w.varint(l.size());
			for (std::int64_t x : l) w.svarint(x);
			break;
		}
		default: break;
	}
}

bool getPropValue(ByteReader& r, PropValue& out) {
	switch (r.u8()) {
		case 0: out.emplace<0>(); break;
		case 1: out.emplace<1>(r.svarint()); break;
		case 2: out.emplace<2>(r.f32()); break;
		case 3: out.emplace<3>(r.string()); break;
		case 4: {
			const std::size_t n = r.count(1);
			std::vector<std::int64_t> l;
			l.reserve((std::min)(n, kReserveCap));
			for (std::size_t i = 0; i < n && r.ok(); ++i) l.push_back(r.svarint());
			out.emplace<4>(std::move(l));
			break;
		}
		default: r.fail(); return false;
	}
	return r.ok();
}

void putProps(ByteWriter& w, const std::vector<Prop>& props) {
	w.varint(props.size());
	for (const Prop& p : props) { w.varint(p.key); putPropValue(w, p.value); }
}

bool getProps(ByteReader& r, std::vector<Prop>& out) {
	const std::size_t n = r.count(2);
	if (!r.ok() || n > kMaxPropsPerObject) { r.fail(); return false; }
	out.reserve(n);
	for (std::size_t i = 0; i < n; ++i) {
		Prop p;
		p.key = u32v(r);
		if (!getPropValue(r, p.value)) return false;
		out.push_back(std::move(p));
	}
	return r.ok();
}

// ---- id lists / settings ----
void putIds(ByteWriter& w, const std::vector<ObjectId>& ids) {
	w.varint(ids.size());
	ObjectId prev = 0;
	for (ObjectId id : ids) { w.svarint(static_cast<std::int64_t>(id - prev)); prev = id; }
}

bool getIds(ByteReader& r, std::vector<ObjectId>& out) {
	const std::size_t n = r.count(1);
	out.clear();
	out.reserve((std::min)(n, kReserveCap));
	ObjectId prev = 0;
	for (std::size_t i = 0; i < n && r.ok(); ++i) { prev += static_cast<ObjectId>(r.svarint()); out.push_back(prev); }
	return r.ok();
}

void putSettings(ByteWriter& w, const std::vector<SettingEntry>& v) {
	w.varint(v.size());
	for (const SettingEntry& s : v) {
		w.string(s.key);
		w.u8(s.removed ? 1 : 0);
		if (!s.removed) w.string(s.value);
	}
}

bool getSettings(ByteReader& r, std::vector<SettingEntry>& out) {
	const std::size_t n = r.count(2);
	if (!r.ok() || n > kMaxSettingEntries) { r.fail(); return false; }
	out.clear();
	out.reserve((std::min)(n, kReserveCap));
	for (std::size_t i = 0; i < n && r.ok(); ++i) {
		SettingEntry e;
		e.key = r.string();
		e.removed = (r.u8() & 1u) != 0;
		if (!e.removed) e.value = r.string();
		out.push_back(std::move(e));
	}
	return r.ok();
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Float columns
// ---------------------------------------------------------------------------------------------
float floatFromFixed(std::int64_t q) { return static_cast<float>(static_cast<double>(q) / kFixedScale); }

bool floatToFixed(float v, std::int64_t& q) {
	if (!std::isfinite(v)) return false;
	const double d = static_cast<double>(v) * kFixedScale;
	if (!(std::fabs(d) < kMaxFixedMagnitude)) return false;
	const std::int64_t cand = std::llround(d);
	if (bitsOf(floatFromFixed(cand)) != bitsOf(v)) return false;  // not exactly representable: use raw
	q = cand;
	return true;
}

void FloatColumnEncoder::put(float v) {
	std::int64_t q = 0;
	if (floatToFixed(v, q)) {
		const auto dq = static_cast<std::int64_t>(static_cast<std::uint64_t>(q) - static_cast<std::uint64_t>(prevQ_));
		w_.varint(zigzagEncode(dq) << 1);  // |dq| < 2e16, so this cannot overflow
		prevQ_ = q;
	} else {
		w_.varint(1);
		w_.f32(v);
	}
}

float FloatColumnDecoder::get() {
	const std::uint64_t t = r_.varint();
	if (!r_.ok()) return 0.0f;
	if (t & 1u) {
		if (t != 1) { r_.fail(); return 0.0f; }  // other odd tags are reserved
		return r_.f32();
	}
	const std::int64_t dq = zigzagDecode(t >> 1);
	const auto q = static_cast<std::int64_t>(static_cast<std::uint64_t>(prevQ_) + static_cast<std::uint64_t>(dq));
	// The encoder never produces |q| > 9e15, so anything beyond is corruption (this also keeps the
	// double -> float conversion below comfortably inside float range).
	if (q > static_cast<std::int64_t>(kMaxFixedMagnitude) || q < -static_cast<std::int64_t>(kMaxFixedMagnitude)) {
		r_.fail();
		return 0.0f;
	}
	prevQ_ = q;
	return floatFromFixed(q);
}

// ---------------------------------------------------------------------------------------------
// Object tables
// ---------------------------------------------------------------------------------------------
std::uint32_t autoColumns(std::span<const ObjectRecord> objs) {
	std::uint32_t c = col::kKey | col::kX | col::kY;
	for (const ObjectRecord& o : objs) {
		if (bitsOf(o.rotation) != 0) c |= col::kRotation;
		if (bitsOf(o.scaleX) != kOneBits) c |= col::kScaleX;
		if (bitsOf(o.scaleY) != kOneBits) c |= col::kScaleY;
		if (o.flags != 0) c |= col::kFlags;
		if (o.zLayer != 0) c |= col::kZLayer;
		if (o.zOrder != 0) c |= col::kZOrder;
		if (o.colorBase != 0) c |= col::kColorBase;
		if (o.colorDetail != 0) c |= col::kColorDetail;
		if (!o.props.empty()) c |= col::kProps;
	}
	return c;
}

Result<void> encodeObjectTable(ByteWriter& w, std::span<const ObjectRecord> objs, std::uint32_t columns) {
	if (columns & ~col::kAll) return fail(ErrorCode::InvalidArgument, "unknown object table column bits");
	if (objs.size() > kMaxObjectsPerTable) return fail(ErrorCode::LimitExceeded, "too many objects in one table");
	w.varint(objs.size());
	w.varint(columns);
	ObjectId prev = 0;
	for (const ObjectRecord& o : objs) { w.svarint(static_cast<std::int64_t>(o.rid - prev)); prev = o.rid; }
	if (columns & col::kKey) for (const auto& o : objs) w.varint(o.key);
	if (columns & col::kX) { FloatColumnEncoder c(w); for (const auto& o : objs) c.put(o.x); }
	if (columns & col::kY) { FloatColumnEncoder c(w); for (const auto& o : objs) c.put(o.y); }
	if (columns & col::kRotation) { FloatColumnEncoder c(w); for (const auto& o : objs) c.put(o.rotation); }
	if (columns & col::kScaleX) { FloatColumnEncoder c(w); for (const auto& o : objs) c.put(o.scaleX); }
	if (columns & col::kScaleY) { FloatColumnEncoder c(w); for (const auto& o : objs) c.put(o.scaleY); }
	if (columns & col::kFlags) for (const auto& o : objs) w.varint(o.flags);
	if (columns & col::kZLayer) for (const auto& o : objs) w.svarint(o.zLayer);
	if (columns & col::kZOrder) for (const auto& o : objs) w.svarint(o.zOrder);
	if (columns & col::kColorBase) for (const auto& o : objs) w.varint(o.colorBase);
	if (columns & col::kColorDetail) for (const auto& o : objs) w.varint(o.colorDetail);
	if (columns & col::kProps) for (const auto& o : objs) putProps(w, o.props);
	return {};
}

bool decodeObjectTable(ByteReader& r, std::vector<ObjectRecord>& out, std::uint32_t& columns) {
	out.clear();
	columns = 0;
	const std::uint64_t n64 = r.varint();
	const std::uint64_t cols64 = r.varint();
	if (!r.ok() || (cols64 & ~static_cast<std::uint64_t>(col::kAll)) != 0 || n64 > kMaxObjectsPerTable) { r.fail(); return false; }
	columns = static_cast<std::uint32_t>(cols64);
	const std::size_t n = static_cast<std::size_t>(n64);
	// every object costs at least one byte per present column plus its id delta
	const std::size_t perObject = 1 + static_cast<std::size_t>(std::popcount(columns));
	if (n > r.remaining() / perObject) { r.fail(); return false; }
	out.assign(n, ObjectRecord{});

	ObjectId prev = 0;
	for (auto& o : out) { prev += static_cast<ObjectId>(r.svarint()); o.rid = prev; }
	if (columns & col::kKey) for (auto& o : out) o.key = u32v(r);
	if (columns & col::kX) { FloatColumnDecoder c(r); for (auto& o : out) o.x = c.get(); }
	if (columns & col::kY) { FloatColumnDecoder c(r); for (auto& o : out) o.y = c.get(); }
	if (columns & col::kRotation) { FloatColumnDecoder c(r); for (auto& o : out) o.rotation = c.get(); }
	if (columns & col::kScaleX) { FloatColumnDecoder c(r); for (auto& o : out) o.scaleX = c.get(); }
	if (columns & col::kScaleY) { FloatColumnDecoder c(r); for (auto& o : out) o.scaleY = c.get(); }
	if (columns & col::kFlags) for (auto& o : out) o.flags = u32v(r);
	if (columns & col::kZLayer) for (auto& o : out) o.zLayer = i32v(r);
	if (columns & col::kZOrder) for (auto& o : out) o.zOrder = i32v(r);
	if (columns & col::kColorBase) for (auto& o : out) o.colorBase = u32v(r);
	if (columns & col::kColorDetail) for (auto& o : out) o.colorDetail = u32v(r);
	if (columns & col::kProps) {
		for (auto& o : out) if (!getProps(r, o.props)) break;
	}
	if (!r.ok()) { out.clear(); return false; }
	return true;
}

// ---------------------------------------------------------------------------------------------
// Event payloads
// ---------------------------------------------------------------------------------------------
Result<void> encodeEventPayload(ByteWriter& w, const EventPayload& p) {
	return std::visit([&](const auto& e) -> Result<void> {
		using T = std::decay_t<decltype(e)>;
		if constexpr (std::is_same_v<T, SessionStart>) {
			w.svarint(e.wallClockUnixMs);
			w.svarint(e.utcOffsetMinutes);
			w.varint(e.gdVersion);
			w.string(e.modVersion);
			w.varint(e.recordingFlags);
			w.varint(e.cosmeticSampleMs);
		} else if constexpr (std::is_same_v<T, SessionEnd>) {
			w.svarint(e.wallClockUnixMs);
			w.varint(static_cast<std::uint32_t>(e.reason));
		} else if constexpr (std::is_same_v<T, RecordingPaused>) {
			w.svarint(e.wallClockUnixMs);
			w.varint(static_cast<std::uint32_t>(e.reason));
		} else if constexpr (std::is_same_v<T, RecordingResumed>) {
			w.svarint(e.wallClockUnixMs);
		} else if constexpr (std::is_same_v<T, Bookmark>) {
			w.string(e.label);
		} else if constexpr (std::is_same_v<T, ObjectsCreated>) {
			w.u8(static_cast<std::uint8_t>(e.origin));
			return encodeObjectTable(w, e.objects, autoColumns(e.objects));
		} else if constexpr (std::is_same_v<T, ObjectsDeleted>) {
			putIds(w, e.ids);
		} else if constexpr (std::is_same_v<T, ObjectsTransformed> || std::is_same_v<T, ObjectsPropertyChanged>) {
			return encodeObjectTable(w, e.objects, e.columns);
		} else if constexpr (std::is_same_v<T, LevelSettingsChanged>) {
			putSettings(w, e.changes);
		} else if constexpr (std::is_same_v<T, UndoApplied> || std::is_same_v<T, RedoApplied>) {
			w.varint(e.steps);
		} else if constexpr (std::is_same_v<T, CameraMoved>) {
			w.f32(e.x); w.f32(e.y); w.f32(e.zoom);
		} else if constexpr (std::is_same_v<T, SelectionChanged>) {
			putIds(w, e.ids);
		} else if constexpr (std::is_same_v<T, CursorMoved>) {
			w.f32(e.x); w.f32(e.y);
		} else if constexpr (std::is_same_v<T, MouseClick>) {
			w.f32(e.x); w.f32(e.y); w.u8(e.button); w.u8(e.pressed ? 1 : 0);
		} else if constexpr (std::is_same_v<T, LayerChanged>) {
			w.svarint(e.editorLayer); w.f32(e.gridSize); w.f32(e.zoom);
		} else if constexpr (std::is_same_v<T, UnknownEvent>) {
			w.bytes(ByteSpan(e.payload));
		}
		return {};
	}, p);
}

PayloadOutcome decodeEventPayload(std::uint64_t type, ByteSpan payload, EventPayload& out) {
	ByteReader r(payload);
	switch (type) {
		case evt::kSessionStart: {
			SessionStart e;
			e.wallClockUnixMs = r.svarint();
			e.utcOffsetMinutes = i32v(r);
			e.gdVersion = u32v(r);
			e.modVersion = r.string();
			e.recordingFlags = u32v(r);
			e.cosmeticSampleMs = u32v(r);
			if (!r.ok()) return PayloadOutcome::Malformed;
			out = std::move(e);
			return PayloadOutcome::Ok;
		}
		case evt::kSessionEnd: {
			SessionEnd e;
			e.wallClockUnixMs = r.svarint();
			e.reason = static_cast<SessionEndReason>(u32v(r));
			if (!r.ok()) return PayloadOutcome::Malformed;
			out = e;
			return PayloadOutcome::Ok;
		}
		case evt::kRecordingPaused: {
			RecordingPaused e;
			e.wallClockUnixMs = r.svarint();
			e.reason = static_cast<PauseReason>(u32v(r));
			if (!r.ok()) return PayloadOutcome::Malformed;
			out = e;
			return PayloadOutcome::Ok;
		}
		case evt::kRecordingResumed: {
			RecordingResumed e;
			e.wallClockUnixMs = r.svarint();
			if (!r.ok()) return PayloadOutcome::Malformed;
			out = e;
			return PayloadOutcome::Ok;
		}
		case evt::kBookmark: {
			Bookmark e;
			e.label = r.string();
			if (!r.ok()) return PayloadOutcome::Malformed;
			out = std::move(e);
			return PayloadOutcome::Ok;
		}
		case evt::kObjectsCreated: {
			ObjectsCreated e;
			e.origin = static_cast<CreateOrigin>(r.u8());
			std::uint32_t cols = 0;
			if (!decodeObjectTable(r, e.objects, cols)) return PayloadOutcome::Malformed;
			out = std::move(e);
			return PayloadOutcome::Ok;
		}
		case evt::kObjectsDeleted: {
			ObjectsDeleted e;
			if (!getIds(r, e.ids)) return PayloadOutcome::Malformed;
			out = std::move(e);
			return PayloadOutcome::Ok;
		}
		case evt::kObjectsTransformed: {
			ObjectsTransformed e;
			if (!decodeObjectTable(r, e.objects, e.columns)) return PayloadOutcome::Malformed;
			out = std::move(e);
			return PayloadOutcome::Ok;
		}
		case evt::kObjectsPropertyChanged: {
			ObjectsPropertyChanged e;
			if (!decodeObjectTable(r, e.objects, e.columns)) return PayloadOutcome::Malformed;
			out = std::move(e);
			return PayloadOutcome::Ok;
		}
		case evt::kLevelSettingsChanged: {
			LevelSettingsChanged e;
			if (!getSettings(r, e.changes)) return PayloadOutcome::Malformed;
			out = std::move(e);
			return PayloadOutcome::Ok;
		}
		case evt::kUndoApplied: {
			UndoApplied e;
			e.steps = u32v(r);
			if (!r.ok()) return PayloadOutcome::Malformed;
			out = e;
			return PayloadOutcome::Ok;
		}
		case evt::kRedoApplied: {
			RedoApplied e;
			e.steps = u32v(r);
			if (!r.ok()) return PayloadOutcome::Malformed;
			out = e;
			return PayloadOutcome::Ok;
		}
		case evt::kCameraMoved: {
			CameraMoved e;
			e.x = r.f32(); e.y = r.f32(); e.zoom = r.f32();
			if (!r.ok()) return PayloadOutcome::Malformed;
			out = e;
			return PayloadOutcome::Ok;
		}
		case evt::kSelectionChanged: {
			SelectionChanged e;
			if (!getIds(r, e.ids)) return PayloadOutcome::Malformed;
			out = std::move(e);
			return PayloadOutcome::Ok;
		}
		case evt::kCursorMoved: {
			CursorMoved e;
			e.x = r.f32(); e.y = r.f32();
			if (!r.ok()) return PayloadOutcome::Malformed;
			out = e;
			return PayloadOutcome::Ok;
		}
		case evt::kMouseClick: {
			MouseClick e;
			e.x = r.f32(); e.y = r.f32();
			e.button = r.u8();
			e.pressed = r.u8() != 0;
			if (!r.ok()) return PayloadOutcome::Malformed;
			out = e;
			return PayloadOutcome::Ok;
		}
		case evt::kLayerChanged: {
			LayerChanged e;
			e.editorLayer = i32v(r);
			e.gridSize = r.f32();
			e.zoom = r.f32();
			if (!r.ok()) return PayloadOutcome::Malformed;
			out = e;
			return PayloadOutcome::Ok;
		}
		default:
			return PayloadOutcome::UnknownType;
	}
}

bool isValidEventType(std::uint64_t type) { return type < (std::uint64_t{1} << 62); }

void writeEventEnvelope(ByteWriter& out, TimeMs dt, std::uint64_t type, std::uint64_t action, ByteSpan payload) {
	out.varint(dt);
	out.varint((type << 1) | (action != 0 ? 1u : 0u));
	if (action != 0) out.varint(action);
	out.varint(payload.size());
	out.bytes(payload);
}

Result<void> encodeEventRecord(ByteWriter& out, ByteWriter& scratch, TimeMs prevT, const Event& e) {
	if (e.t < prevT) return fail(ErrorCode::InvalidArgument, "event time goes backwards");
	const std::uint64_t type = eventTypeId(e.payload);
	if (!isValidEventType(type)) return fail(ErrorCode::InvalidArgument, "event type id too large");
	scratch.clear();
	LTL_TRY(encodeEventPayload(scratch, e.payload));
	writeEventEnvelope(out, e.t - prevT, type, e.action, scratch.view());
	return {};
}

Result<Event> decodeEventRecord(ByteReader& r, TimeMs& prevT) {
	const std::uint64_t dt = r.varint();
	const std::uint64_t typeAndFlag = r.varint();
	const std::uint64_t action = (typeAndFlag & 1u) ? r.varint() : 0;
	const std::uint64_t len = r.varint();
	ByteSpan payload = r.bytes64(len);
	if (!r.ok()) return fail(ErrorCode::Corrupt, "event record is truncated or malformed");
	if (dt > std::numeric_limits<std::uint64_t>::max() - prevT) return fail(ErrorCode::Corrupt, "event time overflows");
	prevT += dt;

	Event e;
	e.t = prevT;
	e.action = action;
	const std::uint64_t type = typeAndFlag >> 1;
	const PayloadOutcome outcome = decodeEventPayload(type, payload, e.payload);
	if (outcome != PayloadOutcome::Ok) {
		UnknownEvent u;
		u.type = type;
		u.payload.assign(payload.begin(), payload.end());
		u.undecodable = (outcome == PayloadOutcome::Malformed);
		e.payload = std::move(u);
	}
	return e;
}

Result<std::vector<Event>> decodeEventChunk(ByteSpan raw, const ChunkHeader& h) {
	ByteReader r(raw);
	TimeMs prevT = h.tStart;
	std::vector<Event> events;
	events.reserve((std::min<std::size_t>)(h.count, kReserveCap));
	for (std::uint32_t i = 0; i < h.count; ++i) {
		LTL_ASSIGN(Event e, decodeEventRecord(r, prevT));
		events.push_back(std::move(e));
	}
	if (!r.atEnd()) return fail(ErrorCode::Corrupt, "bytes left over after the last event of the chunk");
	if (!events.empty() && prevT != h.tEnd) return fail(ErrorCode::Corrupt, "chunk end time does not match its events");
	return events;
}

// ---------------------------------------------------------------------------------------------
// Snapshots
// ---------------------------------------------------------------------------------------------
Result<Bytes> encodeSnapshot(const Snapshot& s, KeyframeReason reason) {
	ByteWriter w(s.objects.size() * 12 + 64);
	w.u8(static_cast<std::uint8_t>(reason));
	w.varint(s.nextRid);
	putSettings(w, s.settings);
	w.u8(s.camera ? 1 : 0);
	if (s.camera) { w.f32(s.camera->x); w.f32(s.camera->y); w.f32(s.camera->zoom); }
	putIds(w, s.selection);
	LTL_TRY(encodeObjectTable(w, s.objects, autoColumns(s.objects)));
	return w.take();
}

Result<void> decodeSnapshot(ByteSpan raw, KeyframeReason& reason, Snapshot& out) {
	ByteReader r(raw);
	out = Snapshot{};
	reason = static_cast<KeyframeReason>(r.u8());
	out.nextRid = r.varint();
	getSettings(r, out.settings);
	if (r.u8() & 1u) {
		CameraState c;
		c.x = r.f32(); c.y = r.f32(); c.zoom = r.f32();
		out.camera = c;
	}
	getIds(r, out.selection);
	std::uint32_t cols = 0;
	decodeObjectTable(r, out.objects, cols);
	if (!r.ok()) return fail(ErrorCode::Corrupt, "keyframe payload is malformed");
	return {};  // bytes after the known fields are ignored (forward compatibility)
}

} // namespace ltl::gdtl
