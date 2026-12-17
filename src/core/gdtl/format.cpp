#include "core/gdtl/format.hpp"
#include <algorithm>
#include "core/crc32.hpp"
#include "core/lz4_block.hpp"

namespace ltl::gdtl {

Bytes encodeTags(const MetaTags& t) {
	ByteWriter w;
	for (auto& [tag, value] : t.all()) {
		w.varint(tag);
		w.varint(value.size());
		w.bytes(ByteSpan(value));
	}
	return w.take();
}

Result<MetaTags> decodeTags(ByteSpan raw) {
	MetaTags t;
	ByteReader r(raw);
	while (!r.atEnd()) {
		const std::uint64_t tag = r.varint();
		const std::uint64_t len = r.varint();
		ByteSpan v = r.bytes64(len);
		if (!r.ok()) return fail(ErrorCode::Corrupt, "malformed metadata tag list");
		t.setBytes(tag, v);
	}
	return t;
}

Bytes encodeFileHeader(const HeaderInfo& h) {
	ByteWriter w;
	w.bytes(ByteSpan(kFileMagic));
	w.u16(h.versionMajor);
	w.u16(h.versionMinor);
	w.u32(0);  // headerSize, patched below
	w.u32(h.flags);
	w.u32(h.gdVersion);
	w.u64(h.createdUnixMs);
	w.bytes(ByteSpan(h.id));
	w.bytes(ByteSpan(h.parent));
	w.bytes(ByteSpan(h.fingerprint));
	w.bytes(ByteSpan(encodeTags(h.tags)));
	w.patchU32(12, static_cast<std::uint32_t>(w.size() + 4));
	const std::uint32_t crc = crc32(w.view());
	w.u32(crc);
	return w.take();
}

Result<std::uint32_t> peekHeaderSize(ByteSpan first16) {
	if (first16.size() < 16) return fail(ErrorCode::Truncated, "file is shorter than a .gdtl header");
	if (!std::equal(kFileMagic.begin(), kFileMagic.end(), first16.begin()))
		return fail(ErrorCode::NotAGdtl, "bad magic: not a .gdtl file");
	ByteReader r(first16.subspan(8));
	const std::uint16_t major = r.u16();
	r.u16();  // minor: always readable
	const std::uint32_t size = r.u32();
	if (major == 0 || major > kVersionMajor)
		return fail(ErrorCode::UnsupportedVersion, "file format major version " + std::to_string(major) +
			" is not supported (this build reads up to " + std::to_string(kVersionMajor) + ")");
	if (size < kMinFileHeaderSize || size > kMaxFileHeaderSize)
		return fail(ErrorCode::Corrupt, "implausible header size " + std::to_string(size));
	return size;
}

Result<HeaderInfo> decodeFileHeader(ByteSpan whole) {
	LTL_ASSIGN(const std::uint32_t declared, peekHeaderSize(whole.first((std::min)(whole.size(), std::size_t{16}))));
	if (whole.size() != declared) return fail(ErrorCode::Truncated, "header bytes do not match the declared header size");
	ByteReader tail(whole.subspan(whole.size() - 4));
	const std::uint32_t stored = tail.u32();
	if (crc32(whole.first(whole.size() - 4)) != stored) return fail(ErrorCode::ChecksumMismatch, "file header CRC mismatch");

	HeaderInfo h;
	ByteReader r(whole.subspan(8));
	h.versionMajor = r.u16();
	h.versionMinor = r.u16();
	r.u32();  // headerSize
	h.flags = r.u32();
	h.gdVersion = r.u32();
	h.createdUnixMs = r.u64();
	for (auto& b : h.id) b = r.u8();
	for (auto& b : h.parent) b = r.u8();
	for (auto& b : h.fingerprint) b = r.u8();
	if (!r.ok()) return fail(ErrorCode::Corrupt, "file header too short");
	LTL_ASSIGN(h.tags, decodeTags(whole.subspan(kFileHeaderFixedSize, whole.size() - kFileHeaderFixedSize - 4)));
	return h;
}

Bytes encodeChunkHeader(const ChunkHeader& h) {
	ByteWriter w(kChunkHeaderSize);
	w.u32(kChunkSync);
	w.u8(h.type);
	w.u8(h.codec);
	w.u16(h.flags);
	w.u32(h.storedSize);
	w.u32(h.rawSize);
	w.u32(h.payloadCrc);
	w.u32(h.count);
	w.u32(h.session);
	w.u32(0);  // reserved
	w.u64(h.tStart);
	w.u64(h.tEnd);
	w.u64(h.firstSeq);
	w.u32(0);  // reserved
	w.u32(crc32(w.view()));
	return w.take();
}

Result<ChunkHeader> decodeChunkHeader(ByteSpan raw) {
	if (raw.size() != kChunkHeaderSize) return fail(ErrorCode::Truncated, "chunk header is incomplete");
	ByteReader r(raw);
	if (r.u32() != kChunkSync) return fail(ErrorCode::Corrupt, "bad chunk sync marker");
	ChunkHeader h;
	h.type = r.u8();
	h.codec = r.u8();
	h.flags = r.u16();
	h.storedSize = r.u32();
	h.rawSize = r.u32();
	h.payloadCrc = r.u32();
	h.count = r.u32();
	h.session = r.u32();
	r.u32();  // reserved
	h.tStart = r.u64();
	h.tEnd = r.u64();
	h.firstSeq = r.u64();
	r.u32();  // reserved
	const std::uint32_t crc = r.u32();
	if (!r.ok()) return fail(ErrorCode::Truncated, "chunk header is incomplete");
	if (crc32(raw.first(kChunkHeaderSize - 4)) != crc) return fail(ErrorCode::ChecksumMismatch, "chunk header CRC mismatch");
	return h;
}

Bytes encodeFooter(const Footer& f) {
	ByteWriter w(kFooterSize);
	w.u64(f.indexOffset);
	w.u32(f.indexSize);
	w.u32(f.chunkCount);
	w.u64(f.eventCount);
	w.u64(f.recordedMs);
	w.u32(f.keyframeCount);
	w.u32(f.sessionCount);
	w.u32(f.flags);
	w.u32(f.indexPayloadCrc);
	w.u64(0);  // reserved
	w.u32(crc32(w.view()));
	w.u32(kFooterMagic);
	return w.take();
}

Result<Footer> decodeFooter(ByteSpan raw) {
	if (raw.size() != kFooterSize) return fail(ErrorCode::Truncated, "footer is incomplete");
	ByteReader r(raw);
	Footer f;
	f.indexOffset = r.u64();
	f.indexSize = r.u32();
	f.chunkCount = r.u32();
	f.eventCount = r.u64();
	f.recordedMs = r.u64();
	f.keyframeCount = r.u32();
	f.sessionCount = r.u32();
	f.flags = r.u32();
	f.indexPayloadCrc = r.u32();
	r.u64();  // reserved
	const std::uint32_t crc = r.u32();
	const std::uint32_t magic = r.u32();
	if (!r.ok()) return fail(ErrorCode::Truncated, "footer is incomplete");
	if (magic != kFooterMagic) return fail(ErrorCode::Corrupt, "footer end marker missing");
	if (crc32(raw.first(kFooterSize - 8)) != crc) return fail(ErrorCode::ChecksumMismatch, "footer CRC mismatch");
	return f;
}

Bytes compressPayload(Codec preferred, ByteSpan raw, Codec& used) {
	used = Codec::Stored;
	if (preferred == Codec::Lz4Block && raw.size() >= 64) {
		Bytes c = lz4Compress(raw);
		if (c.size() + raw.size() / 32 < raw.size()) { used = Codec::Lz4Block; return c; }
	}
	return Bytes(raw.begin(), raw.end());
}

Result<Bytes> decompressPayload(std::uint8_t codec, ByteSpan stored, std::uint32_t rawSize) {
	if (rawSize > kMaxChunkRawSize) return fail(ErrorCode::LimitExceeded, "chunk payload larger than the sanity limit");
	switch (codec) {
		case static_cast<std::uint8_t>(Codec::Stored):
			if (stored.size() != rawSize) return fail(ErrorCode::Corrupt, "stored chunk size mismatch");
			return Bytes(stored.begin(), stored.end());
		case static_cast<std::uint8_t>(Codec::Lz4Block):
			return lz4Decompress(stored, rawSize);
		default:
			return fail(ErrorCode::UnsupportedCodec, "unsupported chunk codec " + std::to_string(codec));
	}
}

bool chunkSizesPlausible(const ChunkHeader& h, std::size_t maxRawSize) {
	return h.rawSize <= maxRawSize && h.storedSize <= lz4MaxCompressedSize(h.rawSize);
}

} // namespace ltl::gdtl
