// Pure logic: the recording index (chunk table, session table, bookmark table) and the builder that
// both the writer and crash recovery use to produce it. No GD headers.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "core/gdtl/format.hpp"
#include "core/gdtl/model.hpp"
#include "core/result.hpp"

namespace ltl::gdtl {

struct ChunkInfo {
	std::uint64_t offset = 0;  // file offset of the chunk header
	ChunkHeader h;
	std::uint64_t endOffset() const { return offset + kChunkHeaderSize + h.storedSize; }
	bool is(ChunkType t) const { return h.type == static_cast<std::uint8_t>(t); }
	bool operator==(const ChunkInfo&) const = default;
};

struct SessionInfo {
	std::uint32_t ordinal = 0;
	bool hasStart = false;            // a SessionStart event was seen
	std::int64_t wallStartUnixMs = 0;
	std::int32_t utcOffsetMinutes = 0;
	std::uint32_t gdVersion = 0;
	std::string modVersion;
	std::uint32_t recordingFlags = 0;
	std::uint64_t durationMs = 0;     // largest time seen in the session
	std::uint64_t eventCount = 0;
	std::uint32_t firstChunk = 0;     // index into Index::chunks of the session's first chunk
	std::uint32_t chunkCount = 0;     // Events + Keyframe chunks of this session
	bool hasEnd = false;              // a SessionEnd event was seen (a session without one was cut short)
	std::uint64_t endT = 0;
	std::int64_t wallEndUnixMs = 0;
	std::uint32_t endReason = 0;
	bool operator==(const SessionInfo&) const = default;
};

struct BookmarkInfo {
	std::uint32_t session = 0;
	std::uint64_t t = 0;
	std::string label;
	bool operator==(const BookmarkInfo&) const = default;
};

inline constexpr std::uint32_t kIndexFlagHasCosmetic = 1u << 0;

struct Index {
	std::vector<ChunkInfo> chunks;      // every data chunk in file order (never the Index chunk itself)
	std::vector<SessionInfo> sessions;
	std::vector<BookmarkInfo> bookmarks;
	std::uint32_t flags = 0;            // kIndexFlag*

	std::uint64_t eventCount() const;
	std::uint32_t keyframeCount() const;
	std::uint64_t recordedMs() const;   // sum of the session durations
	bool operator==(const Index&) const = default;
};

class IndexBuilder {
	Index idx_;
	SessionInfo* ensureSession(std::uint32_t ordinal);
public:
	IndexBuilder() = default;
	explicit IndexBuilder(Index existing) : idx_(std::move(existing)) {}
	// Data chunks only, in file order. Returns false if the chunk is inconsistent with what came
	// before (a session ordinal that skips ahead): recovery treats that as the end of the valid data.
	bool addChunk(const ChunkInfo& c);
	// Feeds session / bookmark tables. Call for every event of every Events chunk.
	void addEvent(std::uint32_t session, TimeMs t, const EventPayload& p);
	const Index& index() const { return idx_; }
	Index take() { return std::move(idx_); }
};

Bytes encodeIndex(const Index& idx);
Result<Index> decodeIndex(ByteSpan raw);

} // namespace ltl::gdtl
