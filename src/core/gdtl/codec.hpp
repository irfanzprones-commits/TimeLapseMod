// Pure logic: binary forms of object tables, events and snapshots (payload level, no file I/O).
// The normative byte layouts are in docs/gdtl-format.md. No GD headers.
#pragma once
#include <cstdint>
#include <span>
#include <vector>
#include "core/bytes.hpp"
#include "core/gdtl/format.hpp"
#include "core/gdtl/model.hpp"
#include "core/result.hpp"

namespace ltl::gdtl {

// Decoder safety limits (a corrupt or hostile file can never make a decoder allocate more).
inline constexpr std::size_t kMaxObjectsPerTable = 4'000'000;
inline constexpr std::size_t kMaxSettingEntries = 1u << 20;
inline constexpr std::size_t kMaxPropsPerObject = 1024;

// ---- coordinate columns: lossless float32 with deltas -----------------------------------------
// A value that survives round(v*1000)/1000 bit-exactly is sent as a zigzag varint delta of
// round(v*1000) against the previous fixed value of the same column (tag bit 0). Any other value
// (arbitrary floats, NaN, -0.0, huge values) is sent as the raw 4 bytes (tag value 1).
// Every float32 bit pattern therefore round-trips exactly.
bool floatToFixed(float v, std::int64_t& q);
float floatFromFixed(std::int64_t q);

class FloatColumnEncoder {
	ByteWriter& w_;
	std::int64_t prevQ_ = 0;
public:
	explicit FloatColumnEncoder(ByteWriter& w) : w_(w) {}
	void put(float v);
};
class FloatColumnDecoder {
	ByteReader& r_;
	std::int64_t prevQ_ = 0;
public:
	explicit FloatColumnDecoder(ByteReader& r) : r_(r) {}
	float get();  // on a malformed value: marks the reader failed and returns 0
};

// ---- object tables (columnar) -----------------------------------------------------------------
// Columns present in a creation event / keyframe: kKey|kX|kY always, the others only if at least
// one object deviates from the default (rotation 0, scale 1, flags 0, z 0, colours 0, no props).
std::uint32_t autoColumns(std::span<const ObjectRecord> objs);
Result<void> encodeObjectTable(ByteWriter& w, std::span<const ObjectRecord> objs, std::uint32_t columns);
// Returns false (and marks the reader failed) on malformed input. Absent columns decode as defaults.
bool decodeObjectTable(ByteReader& r, std::vector<ObjectRecord>& out, std::uint32_t& columns);

// ---- events --------------------------------------------------------------------------------------
enum class PayloadOutcome { Ok, UnknownType, Malformed };
Result<void> encodeEventPayload(ByteWriter& w, const EventPayload& p);
// Trailing bytes after the fields this build knows are ignored (forward compatibility).
PayloadOutcome decodeEventPayload(std::uint64_t type, ByteSpan payload, EventPayload& out);

// One event record: varint dt, varint (type<<1 | hasAction), [varint action], varint len, payload.
// `prevT` is the previous event's time in the chunk (the chunk's tStart for the first event).
// `scratch` is a reusable buffer. e.t must be >= prevT.
bool isValidEventType(std::uint64_t type);  // type ids must fit in 62 bits
void writeEventEnvelope(ByteWriter& out, TimeMs dt, std::uint64_t type, std::uint64_t action, ByteSpan payload);
Result<void> encodeEventRecord(ByteWriter& out, ByteWriter& scratch, TimeMs prevT, const Event& e);
// Unknown types and undecodable known types come back as UnknownEvent; only a broken envelope is an error.
Result<Event> decodeEventRecord(ByteReader& r, TimeMs& prevT);
Result<std::vector<Event>> decodeEventChunk(ByteSpan raw, const ChunkHeader& h);

// ---- snapshots (keyframe payloads) ---------------------------------------------------------------
Result<Bytes> encodeSnapshot(const Snapshot& s, KeyframeReason reason);
Result<void> decodeSnapshot(ByteSpan raw, KeyframeReason& reason, Snapshot& out);

} // namespace ltl::gdtl
