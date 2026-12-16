#include <bit>
#include <cfloat>
#include "harness.hpp"
#include "gen.hpp"
#include "core/gdtl/codec.hpp"

using namespace ltl;
using namespace ltl::gdtl;

namespace {

std::vector<ObjectRecord> roundtripTable(const std::vector<ObjectRecord>& in, std::uint32_t columns, std::uint32_t* outCols = nullptr) {
	ByteWriter w;
	auto enc = encodeObjectTable(w, in, columns);
	CHECK_OK(enc);
	ByteReader r(w.view());
	std::vector<ObjectRecord> out;
	std::uint32_t cols = 0;
	CHECK(decodeObjectTable(r, out, cols));
	CHECK(r.atEnd());
	if (outCols) *outCols = cols;
	return out;
}

Event roundtripEvent(const Event& e, TimeMs prevT = 0) {
	ByteWriter out, scratch;
	auto enc = encodeEventRecord(out, scratch, prevT, e);
	CHECK_OK(enc);
	ByteReader r(out.view());
	TimeMs t = prevT;
	auto dec = decodeEventRecord(r, t);
	REQUIRE_OK(dec);
	CHECK(r.atEnd());
	return *dec;
}

} // namespace

// ---- coordinate columns ---------------------------------------------------------------------------
TEST(float_column_is_bit_exact_for_every_float_class) {
	Rng rng(1234);
	for (int kind = 0; kind < 5; ++kind) {
		std::vector<float> in;
		for (int i = 0; i < 20000; ++i) in.push_back(gen::floatOfKind(rng, kind));
		ByteWriter w;
		FloatColumnEncoder enc(w);
		for (float f : in) enc.put(f);
		ByteReader r(w.view());
		FloatColumnDecoder dec(r);
		std::size_t bad = 0;
		for (float f : in) bad += std::bit_cast<std::uint32_t>(dec.get()) != std::bit_cast<std::uint32_t>(f);
		CHECK_EQ(bad, 0u);
		CHECK(r.ok());
		CHECK(r.atEnd());
	}
}

TEST(float_column_every_random_bit_pattern_roundtrips) {
	Rng rng(77);
	std::vector<float> in;
	for (int i = 0; i < 300000; ++i) in.push_back(std::bit_cast<float>(rng.u32()));
	ByteWriter w;
	FloatColumnEncoder enc(w);
	for (float f : in) enc.put(f);
	ByteReader r(w.view());
	FloatColumnDecoder dec(r);
	std::size_t bad = 0;
	for (float f : in) bad += std::bit_cast<std::uint32_t>(dec.get()) != std::bit_cast<std::uint32_t>(f);
	CHECK_EQ(bad, 0u);
}

TEST(float_column_delta_coding_is_compact_for_grid_positions) {
	ByteWriter w;
	FloatColumnEncoder enc(w);
	const int n = 10000;
	for (int i = 0; i < n; ++i) enc.put(15.0f + 30.0f * static_cast<float>(i));  // a row of blocks, 30 apart
	// raw floats would be 4 bytes + tag; a +30 step is a 3-byte varint delta (30000 milli-units)
	CHECK(w.size() <= static_cast<std::size_t>(n) * 3 + 4);
	ByteWriter w2;
	FloatColumnEncoder enc2(w2);
	for (int i = 0; i < n; ++i) enc2.put(15.0f);  // identical values: one byte each
	CHECK(w2.size() <= static_cast<std::size_t>(n) + 4);
}

TEST(float_column_specials_use_the_raw_form) {
	std::int64_t q = 0;
	CHECK(!floatToFixed(-0.0f, q));                       // +0.0 would not be bit-identical
	CHECK(!floatToFixed(std::numeric_limits<float>::quiet_NaN(), q));
	CHECK(!floatToFixed(std::numeric_limits<float>::infinity(), q));
	CHECK(!floatToFixed(FLT_MAX, q));
	CHECK(!floatToFixed(0.0005f, q));                     // rounds to 0.001 or 0.000: not exact
	CHECK(floatToFixed(0.0f, q) && q == 0);
	CHECK(floatToFixed(7.5f, q) && q == 7500);
	CHECK(floatToFixed(-12.345f, q) && q == -12345);
	CHECK(floatToFixed(3.75f, q) && q == 3750);
}

TEST(float_column_decoder_rejects_reserved_and_out_of_range_values) {
	{  // odd tags other than 1 are reserved
		ByteWriter w; w.varint(3);
		ByteReader r(w.view());
		FloatColumnDecoder d(r);
		d.get();
		CHECK(!r.ok());
	}
	{  // a fixed-point value beyond the encoder's range (|q| <= 9e15) is corruption
		ByteWriter w; w.varint(zigzagEncode(std::int64_t{9'100'000'000'000'000}) << 1);
		ByteReader r(w.view());
		FloatColumnDecoder d(r);
		d.get();
		CHECK(!r.ok());
	}
	{  // the largest legal value is accepted
		ByteWriter w; w.varint(zigzagEncode(std::int64_t{9'000'000'000'000'000}) << 1);
		ByteReader r(w.view());
		FloatColumnDecoder d(r);
		d.get();
		CHECK(r.ok());
	}
}

// ---- object tables ----------------------------------------------------------------------------------
TEST(object_table_roundtrip_is_exact) {
	for (std::uint64_t seed : {1ull, 2ull, 3ull, 4ull}) {
		for (std::size_t n : {std::size_t{0}, std::size_t{1}, std::size_t{2}, std::size_t{100}, std::size_t{3000}}) {
			for (int style = 0; style < 2; ++style) {
				Rng rng(seed * 100 + n);
				auto in = gen::objects(rng, n, style);
				const std::uint32_t cols = autoColumns(in);
				std::uint32_t got = 0;
				auto out = roundtripTable(in, cols, &got);
				CHECK_EQ(got, cols);
				REQUIRE_EQ(out.size(), in.size());
				for (std::size_t i = 0; i < in.size(); ++i)
					if (!exactlyEqual(in[i], out[i])) { CHECK(false); break; }
			}
		}
	}
}

TEST(object_table_elides_default_columns) {
	std::vector<ObjectRecord> v;
	for (ObjectId i = 1; i <= 10; ++i) { ObjectRecord o; o.rid = i; o.key = 1; o.x = 15.0f * static_cast<float>(i); o.y = 15; v.push_back(o); }
	CHECK_EQ(autoColumns(v), col::kKey | col::kX | col::kY);
	v[3].rotation = 90;
	CHECK_EQ(autoColumns(v), col::kKey | col::kX | col::kY | col::kRotation);
	v[4].scaleY = -1;
	v[5].props.push_back(Prop{57, std::vector<std::int64_t>{1, 2}});
	CHECK_EQ(autoColumns(v), col::kKey | col::kX | col::kY | col::kRotation | col::kScaleY | col::kProps);
	v[6].rotation = -0.0f;  // negative zero is not the default: must survive
	auto out = roundtripTable(v, autoColumns(v));
	REQUIRE_EQ(out.size(), v.size());
	CHECK(exactlyEqual(v[6], out[6]));
	CHECK(std::bit_cast<std::uint32_t>(out[6].rotation) == std::bit_cast<std::uint32_t>(-0.0f));
	CHECK(std::bit_cast<std::uint32_t>(out[0].rotation) == 0u);
	// a plain table is small: id delta + key + two coordinate columns, one to three bytes each
	std::vector<ObjectRecord> plain(v.begin(), v.begin() + 3);
	ByteWriter w;
	CHECK_OK(encodeObjectTable(w, plain, autoColumns(plain)));
	CHECK(w.size() < 3 * 8 + 4);
}

TEST(object_table_partial_columns_roundtrip_only_those_columns) {
	Rng rng(9);
	auto in = gen::objects(rng, 200, 1);
	const std::uint32_t cols = col::kX | col::kY | col::kRotation;
	std::uint32_t got = 0;
	auto out = roundtripTable(in, cols, &got);
	CHECK_EQ(got, cols);
	REQUIRE_EQ(out.size(), in.size());
	for (std::size_t i = 0; i < in.size(); ++i) {
		CHECK(exactlyEqual(in[i], out[i], cols));
		CHECK_EQ(out[i].key, 0u);          // columns that were not sent decode as defaults
		CHECK_EQ(out[i].zOrder, 0);
		CHECK(out[i].props.empty());
	}
	// a rid-only table (no columns) is valid: ObjectsTransformed with nothing but identity
	auto out0 = roundtripTable(in, 0, &got);
	CHECK_EQ(got, 0u);
	REQUIRE_EQ(out0.size(), in.size());
	CHECK_EQ(out0[17].rid, in[17].rid);
}

TEST(object_table_rejects_bad_input) {
	ByteWriter w;
	std::vector<ObjectRecord> v(1);
	CHECK_ERR(encodeObjectTable(w, v, col::kAll + 1), ErrorCode::InvalidArgument);
	CHECK_ERR(encodeObjectTable(w, v, 1u << 31), ErrorCode::InvalidArgument);
	{  // count larger than the bytes available
		ByteWriter b; b.varint(1000); b.varint(col::kKey | col::kX | col::kY); b.zeros(10);
		ByteReader r(b.view());
		std::vector<ObjectRecord> out; std::uint32_t c = 0;
		CHECK(!decodeObjectTable(r, out, c));
		CHECK(out.empty());
	}
	{  // unknown column bit
		ByteWriter b; b.varint(1); b.varint(1u << 20); b.zeros(10);
		ByteReader r(b.view());
		std::vector<ObjectRecord> out; std::uint32_t c = 0;
		CHECK(!decodeObjectTable(r, out, c));
	}
	{  // truncated
		Rng rng(4);
		auto objs = gen::objects(rng, 50, 0);
		ByteWriter e; CHECK_OK(encodeObjectTable(e, objs, autoColumns(objs)));
		for (std::size_t cut : {std::size_t{0}, std::size_t{1}, e.size() / 2, e.size() - 1}) {
			ByteReader r(e.view().first(cut));
			std::vector<ObjectRecord> out; std::uint32_t c = 0;
			CHECK(!decodeObjectTable(r, out, c));
		}
	}
}

// ---- events -------------------------------------------------------------------------------------------
namespace {
std::vector<Event> oneOfEach() {
	Rng rng(31);
	std::vector<Event> v;
	TimeMs t = 0;
	auto add = [&](EventPayload p, std::uint64_t action = 0) { t += 17; v.push_back(Event{t, action, std::move(p)}); };

	add(SessionStart{1'700'000'000'123, -330, 2091, "v0.1.0-alpha", rec_flag::kCinematic | rec_flag::kCamera | rec_flag::kCursor, 50});
	add(RecordingPaused{1'700'000'100'000, PauseReason::Playtest});
	add(RecordingResumed{1'700'000'400'000});
	add(Bookmark{"before the drop"});
	add(Bookmark{""});
	ObjectsCreated c; c.origin = CreateOrigin::Pasted; c.objects = gen::objects(rng, 40, 0);
	add(c, 5);
	ObjectsCreated c2; c2.origin = CreateOrigin::Duplicated; c2.objects = gen::objects(rng, 7, 1);
	add(c2, 5);
	add(ObjectsDeleted{{3, 4, 5, 90, 2, 1'000'000'000'000ull}}, 6);
	ObjectsTransformed tr; tr.columns = col::kTransform; tr.objects = gen::objects(rng, 25, 1);
	add(tr, 7);
	ObjectsTransformed tr2; tr2.columns = col::kX | col::kY; tr2.objects = gen::objects(rng, 25, 0);
	add(tr2);
	ObjectsPropertyChanged pc; pc.columns = col::kProperty; pc.objects = gen::objects(rng, 12, 1);
	add(pc, 9);
	LevelSettingsChanged ls; ls.changes = {{"kA13", "0.5", false}, {"kS38", "1_40_2_125_3_255|", false}, {"kA6", "", true}, {"empty", "", false}};
	add(ls);
	add(UndoApplied{1});
	add(RedoApplied{3});
	add(CameraMoved{1234.5f, -77.25f, 0.8f});
	add(SelectionChanged{{10, 11, 12, 13, 99, 5}});
	add(SelectionChanged{});
	add(CursorMoved{15.5f, 30.0f});
	add(MouseClick{15.5f, 30.0f, 1, false});
	add(LayerChanged{-1, 7.5f, 1.25f});
	add(SessionEnd{1'700'000'900'000, SessionEndReason::SavedAndExited});
	return v;
}
} // namespace

TEST(event_roundtrip_every_type) {
	const auto events = oneOfEach();
	for (const Event& e : events) {
		Event back = roundtripEvent(e, e.t - 17);
		CHECK(exactlyEqual(e, back));
		CHECK_EQ(eventTypeId(e.payload), eventTypeId(back.payload));
	}
}

TEST(event_types_are_stable_wire_numbers) {
	// These numbers are part of the file format. Changing one breaks every existing recording.
	CHECK_EQ(evt::kSessionStart, 1u);
	CHECK_EQ(evt::kSessionEnd, 2u);
	CHECK_EQ(evt::kRecordingPaused, 3u);
	CHECK_EQ(evt::kRecordingResumed, 4u);
	CHECK_EQ(evt::kBookmark, 5u);
	CHECK_EQ(evt::kObjectsCreated, 16u);
	CHECK_EQ(evt::kObjectsDeleted, 17u);
	CHECK_EQ(evt::kObjectsTransformed, 18u);
	CHECK_EQ(evt::kObjectsPropertyChanged, 19u);
	CHECK_EQ(evt::kLevelSettingsChanged, 20u);
	CHECK_EQ(evt::kUndoApplied, 21u);
	CHECK_EQ(evt::kRedoApplied, 22u);
	CHECK_EQ(evt::kCameraMoved, 64u);
	CHECK_EQ(evt::kSelectionChanged, 65u);
	CHECK_EQ(evt::kCursorMoved, 66u);
	CHECK_EQ(evt::kMouseClick, 67u);
	CHECK_EQ(evt::kLayerChanged, 68u);
	for (const Event& e : oneOfEach()) {
		const std::uint64_t id = eventTypeId(e.payload);
		CHECK(std::string(eventName(id)) != "Unknown");
		const bool cosmetic = id >= 64;
		CHECK_EQ(isCosmetic(e), cosmetic);
	}
	CHECK(isCosmeticType(100));
	CHECK(!isCosmeticType(128));
	CHECK(!isCosmeticType(63));
}

TEST(event_wire_bytes_of_a_small_event_are_exactly_as_documented) {
	// dt=5, ObjectsDeleted (type 17) in action 3, ids {1,2,4}: documented in docs/gdtl-format.md
	Event e{105, 3, ObjectsDeleted{{1, 2, 4}}};
	ByteWriter out, scratch;
	CHECK_OK(encodeEventRecord(out, scratch, 100, e));
	const Byte expect[] = {
		0x05,        // dt = 5 ms
		0x23,        // (17 << 1) | 1 : type 17, action present
		0x03,        // action 3
		0x04,        // payload length 4
		0x03,        // id count 3
		0x02, 0x02, 0x04,  // zigzag deltas: +1, +1, +2
	};
	REQUIRE_EQ(out.size(), sizeof(expect));
	for (std::size_t i = 0; i < sizeof(expect); ++i) CHECK_EQ(out.data()[i], expect[i]);
}

TEST(event_time_deltas_and_actions) {
	ByteWriter out, scratch;
	std::vector<Event> evs = {
		{1000, 0, Bookmark{"a"}}, {1000, 0, Bookmark{"b"}}, {1001, 42, Bookmark{"c"}},
		{86'400'000, 42, Bookmark{"d"}}, {(1ull << 40), 0, Bookmark{"e"}},
	};
	TimeMs prev = 1000;
	for (const Event& e : evs) { CHECK_OK(encodeEventRecord(out, scratch, prev, e)); prev = e.t; }
	ByteReader r(out.view());
	TimeMs t = 1000;
	for (const Event& e : evs) {
		auto d = decodeEventRecord(r, t);
		REQUIRE_OK(d);
		CHECK(exactlyEqual(e, *d));
	}
	CHECK(r.atEnd());
	// time may not go backwards at the codec level (the Writer clamps before it gets here)
	ByteWriter o2;
	CHECK_ERR(encodeEventRecord(o2, scratch, 500, Event{499, 0, Bookmark{}}), ErrorCode::InvalidArgument);
}

TEST(event_unknown_types_are_preserved_and_skippable) {
	UnknownEvent u; u.type = 777; u.payload = {1, 2, 3, 250, 0, 9};
	Event e{500, 8, u};
	Event back = roundtripEvent(e, 400);
	CHECK(exactlyEqual(e, back));
	auto* ub = std::get_if<UnknownEvent>(&back.payload);
	REQUIRE(ub != nullptr);
	CHECK_EQ(ub->type, 777u);
	CHECK(!ub->undecodable);
	CHECK(ub->payload == u.payload);
	// a future type inside the cosmetic range stays cosmetic
	UnknownEvent c; c.type = 90;
	CHECK(isCosmetic(Event{0, 0, c}));
	// type ids are limited to 62 bits so (type << 1) cannot overflow
	UnknownEvent huge; huge.type = 1ull << 62;
	ByteWriter o, s;
	CHECK_ERR(encodeEventRecord(o, s, 0, Event{0, 0, huge}), ErrorCode::InvalidArgument);
}

TEST(event_known_type_with_unreadable_payload_becomes_undecodable_unknown) {
	// ObjectsDeleted claiming a million ids but carrying two bytes
	ByteWriter payload; payload.varint(1'000'000); payload.u8(1);
	ByteWriter out;
	writeEventEnvelope(out, 3, evt::kObjectsDeleted, 0, payload.view());
	ByteReader r(out.view());
	TimeMs t = 10;
	auto d = decodeEventRecord(r, t);
	REQUIRE_OK(d);
	CHECK_EQ(d->t, 13u);
	auto* u = std::get_if<UnknownEvent>(&d->payload);
	REQUIRE(u != nullptr);
	CHECK_EQ(u->type, evt::kObjectsDeleted);
	CHECK(u->undecodable);
	CHECK(u->payload.size() == payload.size());
}

TEST(event_trailing_bytes_in_a_known_payload_are_ignored_for_forward_compat) {
	// A newer writer appended a field to Bookmark: this reader must still read the fields it knows.
	ByteWriter payload; payload.string("future-proof"); payload.u32(0xDEADBEEF); payload.varint(12345);
	ByteWriter out;
	writeEventEnvelope(out, 0, evt::kBookmark, 0, payload.view());
	ByteReader r(out.view());
	TimeMs t = 0;
	auto d = decodeEventRecord(r, t);
	REQUIRE_OK(d);
	auto* b = std::get_if<Bookmark>(&d->payload);
	REQUIRE(b != nullptr);
	CHECK_EQ(b->label, std::string("future-proof"));
}

TEST(event_envelope_errors_are_reported) {
	ByteWriter out;
	out.varint(0);       // dt
	out.varint(5 << 1);  // type 5
	out.varint(100);     // length larger than what follows
	out.u8(1);
	ByteReader r(out.view());
	TimeMs t = 0;
	CHECK_ERR(decodeEventRecord(r, t), ErrorCode::Corrupt);
	// time overflow
	ByteWriter o2;
	o2.varint(std::numeric_limits<std::uint64_t>::max()); o2.varint(5 << 1); o2.varint(0);
	ByteReader r2(o2.view());
	TimeMs t2 = 10;
	CHECK_ERR(decodeEventRecord(r2, t2), ErrorCode::Corrupt);
}

TEST(event_payload_decoders_survive_random_bytes) {
	Rng rng(2024);
	for (int iter = 0; iter < 6000; ++iter) {
		Bytes junk(rng.below(80));
		for (auto& b : junk) b = static_cast<Byte>(rng.below(3) == 0 ? rng.u32() : rng.below(6));
		const std::uint64_t type = rng.below(80);
		EventPayload out;
		(void)decodeEventPayload(type, junk, out);  // must neither crash nor allocate absurd amounts
	}
	CHECK(true);
}

TEST(event_object_tables_in_events_survive_mutation) {
	Rng rng(8);
	Event e{0, 0, ObjectsCreated{CreateOrigin::Placed, gen::objects(rng, 60, 0)}};
	ByteWriter payload;
	CHECK_OK(encodeEventPayload(payload, e.payload));
	for (int iter = 0; iter < 4000; ++iter) {
		Bytes b = payload.data();
		for (auto n = 1 + rng.below(3); n > 0; --n) b[rng.below(b.size())] = static_cast<Byte>(rng.u32());
		EventPayload out;
		(void)decodeEventPayload(evt::kObjectsCreated, b, out);
	}
	CHECK(true);
}

// ---- snapshots ------------------------------------------------------------------------------------------
TEST(snapshot_roundtrip_is_exact) {
	Rng rng(55);
	Snapshot s;
	s.nextRid = 123456;
	s.settings = {{"kA13", "0", false}, {"kS38", "1_40_2_125|2_0_3_0", false}, {"kA2", "1", false}};
	s.camera = CameraState{3000.5f, 150.0f, 0.75f};
	s.selection = {5, 6, 7, 100, 3};
	s.objects = gen::objects(rng, 2500, 0);
	for (auto reason : {KeyframeReason::SessionStart, KeyframeReason::EditorSave, KeyframeReason::Resume, KeyframeReason::Manual}) {
		auto bytes = encodeSnapshot(s, reason);
		REQUIRE_OK(bytes);
		Snapshot back; KeyframeReason rr{};
		CHECK_OK(decodeSnapshot(*bytes, rr, back));
		CHECK_EQ(static_cast<int>(rr), static_cast<int>(reason));
		CHECK(exactlyEqual(s, back));
	}
	Snapshot empty;
	auto eb = encodeSnapshot(empty, KeyframeReason::SessionStart);
	REQUIRE_OK(eb);
	Snapshot eback; KeyframeReason er{};
	CHECK_OK(decodeSnapshot(*eb, er, eback));
	CHECK(exactlyEqual(empty, eback));
	CHECK(!eback.camera.has_value());
}

TEST(snapshot_decoder_rejects_damage_and_tolerates_trailing_fields) {
	Rng rng(56);
	Snapshot s; s.objects = gen::objects(rng, 100, 0);
	auto bytes = encodeSnapshot(s, KeyframeReason::Manual);
	REQUIRE_OK(bytes);
	for (std::size_t cut : {std::size_t{0}, std::size_t{1}, std::size_t{5}, bytes->size() / 2, bytes->size() - 1}) {
		Snapshot out; KeyframeReason rr{};
		CHECK_ERR(decodeSnapshot(ByteSpan(*bytes).first(cut), rr, out), ErrorCode::Corrupt);
	}
	Bytes extended = *bytes;
	extended.push_back(0xAB); extended.push_back(0xCD);  // a field appended by a newer version
	Snapshot out; KeyframeReason rr{};
	CHECK_OK(decodeSnapshot(extended, rr, out));
	CHECK(exactlyEqual(s, out));
}
