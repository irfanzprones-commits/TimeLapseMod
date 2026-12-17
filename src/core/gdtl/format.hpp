// Pure logic: .gdtl container structures (file header, chunk header, footer, metadata tags) and
// their exact byte layouts. The normative description is docs/gdtl-format.md. No GD headers.
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include "core/bytes.hpp"
#include "core/result.hpp"

namespace ltl::gdtl {

inline constexpr std::uint16_t kVersionMajor = 1;  // bumped only for incompatible changes
inline constexpr std::uint16_t kVersionMinor = 0;  // bumped for compatible additions

inline constexpr std::array<Byte, 8> kFileMagic = {0x89, 'G', 'D', 'T', 'L', 0x0D, 0x0A, 0x1A};
inline constexpr std::uint32_t kChunkSync = 0x4B434447u;    // bytes 47 44 43 4B  "GDCK"
inline constexpr std::uint32_t kFooterMagic = 0x45544447u;  // bytes 47 44 54 45  "GDTE"

inline constexpr std::size_t kFileHeaderFixedSize = 96;
inline constexpr std::size_t kMinFileHeaderSize = kFileHeaderFixedSize + 4;  // fixed part + CRC
inline constexpr std::size_t kMaxFileHeaderSize = 1u << 20;
inline constexpr std::size_t kChunkHeaderSize = 64;
inline constexpr std::size_t kFooterSize = 64;
// Sanity limit for one chunk's uncompressed payload (a keyframe of ~1M objects is ~10-25 MB).
inline constexpr std::size_t kMaxChunkRawSize = 32u << 20;

enum class ChunkType : std::uint8_t { Events = 1, Keyframe = 2, Index = 3, Meta = 4 };
enum class Codec : std::uint8_t { Stored = 0, Lz4Block = 1 };  // 2 is reserved for zlib/deflate

inline constexpr std::uint32_t kFooterFlagHasCosmetic = 1u << 0;

using Uuid = std::array<Byte, 16>;
using Fingerprint = std::array<Byte, 32>;

// Metadata tags (TLV: varint tag, varint length, bytes). Unknown tags are preserved.
namespace meta_tag {
inline constexpr std::uint64_t kLevelName = 1;     // string
inline constexpr std::uint64_t kModVersion = 2;    // string
inline constexpr std::uint64_t kPlatform = 3;      // string, e.g. "windows"
inline constexpr std::uint64_t kDisplayName = 4;   // string, user-chosen recording name
inline constexpr std::uint64_t kLevelCreated = 5;  // string, GD's level creation stamp (opaque)
inline constexpr std::uint64_t kNote = 6;          // string
inline constexpr std::uint64_t kFingerprint = 7;   // 32 bytes, fingerprint at the last save
// Phase 3 (identity). Added as new tag ids, so older readers keep them untouched (docs/storage.md).
inline constexpr std::uint64_t kGdLocalId = 8;     // string, the game's own per-level id when it has one (never the online level id)
inline constexpr std::uint64_t kSketch = 9;        // bytes, bottom-k sample of the objects at the last save (src/core/store/identity.hpp)
} // namespace meta_tag

class MetaTags {
	std::map<std::uint64_t, Bytes> tags_;
public:
	void setBytes(std::uint64_t tag, ByteSpan v) { tags_[tag] = Bytes(v.begin(), v.end()); }
	void setString(std::uint64_t tag, std::string_view v) { setBytes(tag, asBytes(v)); }
	void setU64(std::uint64_t tag, std::uint64_t v) {
		ByteWriter w; w.varint(v);
		tags_[tag] = w.take();
	}
	const Bytes* getBytes(std::uint64_t tag) const {
		auto it = tags_.find(tag);
		return it == tags_.end() ? nullptr : &it->second;
	}
	std::optional<std::string> getString(std::uint64_t tag) const {
		auto* b = getBytes(tag);
		if (!b) return std::nullopt;
		return std::string(reinterpret_cast<const char*>(b->data()), b->size());
	}
	std::optional<std::uint64_t> getU64(std::uint64_t tag) const {
		auto* b = getBytes(tag);
		if (!b) return std::nullopt;
		ByteReader r{ByteSpan(*b)};
		auto v = r.varint();
		if (!r.ok()) return std::nullopt;
		return v;
	}
	// Tags in `newer` replace tags with the same id (later Meta chunks override earlier values).
	void merge(const MetaTags& newer) { for (auto& [k, v] : newer.tags_) tags_[k] = v; }
	bool empty() const { return tags_.empty(); }
	const std::map<std::uint64_t, Bytes>& all() const { return tags_; }
	bool operator==(const MetaTags&) const = default;
};

struct HeaderInfo {
	std::uint16_t versionMajor = kVersionMajor;
	std::uint16_t versionMinor = kVersionMinor;
	std::uint32_t flags = 0;
	std::uint32_t gdVersion = 0;       // e.g. 2091 for GD 2.2091; 0 = unknown
	std::uint64_t createdUnixMs = 0;   // when this recording file was created
	Uuid id{};                         // "timelapse id" (UUID v4)
	Uuid parent{};                     // all zero = no parent
	Fingerprint fingerprint{};         // all zero = none (fingerprint when the recording was created)
	MetaTags tags;
};

struct ChunkHeader {
	std::uint8_t type = 0;       // ChunkType value; unknown values are kept and skipped
	std::uint8_t codec = 0;      // Codec value
	std::uint16_t flags = 0;     // reserved, 0
	std::uint32_t storedSize = 0;
	std::uint32_t rawSize = 0;
	std::uint32_t payloadCrc = 0;  // CRC-32 of the stored (possibly compressed) payload bytes
	std::uint32_t count = 0;       // Events: events; Keyframe: objects; Index: chunk entries; Meta: tags
	std::uint32_t session = 0;     // 0-based session ordinal (0 for Index/Meta)
	std::uint64_t tStart = 0;      // ms since the session start: first event / keyframe time
	std::uint64_t tEnd = 0;        // last event time (== tStart for a keyframe)
	std::uint64_t firstSeq = 0;    // global 0-based ordinal of the first event (Keyframe: events before it)
	bool operator==(const ChunkHeader&) const = default;
};

struct Footer {
	std::uint64_t indexOffset = 0;    // file offset of the Index chunk header
	std::uint32_t indexSize = 0;      // Index chunk total bytes (header + stored payload)
	std::uint32_t chunkCount = 0;     // data chunks (everything except the Index chunk)
	std::uint64_t eventCount = 0;
	std::uint64_t recordedMs = 0;     // sum over sessions of the session duration
	std::uint32_t keyframeCount = 0;
	std::uint32_t sessionCount = 0;
	std::uint32_t flags = 0;          // kFooterFlag*
	std::uint32_t indexPayloadCrc = 0;
	bool operator==(const Footer&) const = default;
};

Bytes encodeTags(const MetaTags& t);
Result<MetaTags> decodeTags(ByteSpan raw);

Bytes encodeFileHeader(const HeaderInfo& h);
// First 16 bytes of a file: checks magic + major version, returns the full header size.
Result<std::uint32_t> peekHeaderSize(ByteSpan first16);
Result<HeaderInfo> decodeFileHeader(ByteSpan whole);

Bytes encodeChunkHeader(const ChunkHeader& h);  // exactly kChunkHeaderSize bytes
Result<ChunkHeader> decodeChunkHeader(ByteSpan raw64);

Bytes encodeFooter(const Footer& f);  // exactly kFooterSize bytes
Result<Footer> decodeFooter(ByteSpan raw64);

// Chunk payload compression. compressPayload falls back to Stored when compression would not save
// at least ~3% (or the payload is tiny); `used` reports the codec actually applied.
Bytes compressPayload(Codec preferred, ByteSpan raw, Codec& used);
// Checks rawSize against kMaxChunkRawSize; Stored requires stored.size() == rawSize.
Result<Bytes> decompressPayload(std::uint8_t codec, ByteSpan stored, std::uint32_t rawSize);
// Plausibility bound for a chunk header read from disk (guards allocations).
bool chunkSizesPlausible(const ChunkHeader& h, std::size_t maxRawSize = kMaxChunkRawSize);

} // namespace ltl::gdtl
