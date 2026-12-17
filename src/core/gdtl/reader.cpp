#include "core/gdtl/reader.hpp"
#include <algorithm>
#include <utility>
#include "core/crc32.hpp"

namespace ltl::gdtl {

Result<Reader> Reader::open(IFile& file, const ReaderOptions& opt) {
	Reader r;
	r.file_ = &file;
	r.opt_ = opt;
	LTL_ASSIGN(const std::uint64_t size, file.size());
	r.report_.fileSize = size;
	if (size < 16) return fail(ErrorCode::Truncated, "file is shorter than a .gdtl header");

	Bytes first(16);
	LTL_TRY(file.readAt(0, first));
	LTL_ASSIGN(const std::uint32_t hsize, peekHeaderSize(first));
	if (hsize > size) return fail(ErrorCode::Truncated, "file ends inside the header");
	Bytes hdr(hsize);
	LTL_TRY(file.readAt(0, hdr));
	LTL_ASSIGN(r.header_, decodeFileHeader(hdr));
	r.headerSize_ = hsize;
	r.tags_ = r.header_.tags;

	std::string why;
	if (opt.forceRebuild) {
		why = "rebuild forced by the caller";
	} else {
		auto fast = r.loadFromFooter();
		if (!fast) why = describe(fast.error());
	}
	if (!r.report_.usedFooter) { LTL_TRY(r.rebuild(std::move(why))); }

	r.indexKeyframes();
	LTL_TRY(r.loadMeta());
	return r;
}

Result<Reader> Reader::open(std::unique_ptr<IFile> file, const ReaderOptions& opt) {
	if (!file) return fail(ErrorCode::InvalidArgument, "null file");
	std::unique_ptr<IFile> holder = std::move(file);
	LTL_ASSIGN(Reader r, open(*holder, opt));
	r.owned_ = std::move(holder);  // the pointee does not move, so r.file_ stays valid
	return r;
}

Fingerprint Reader::fingerprint() const {
	if (const Bytes* b = tags_.getBytes(meta_tag::kFingerprint); b && b->size() == 32) {
		Fingerprint f{};
		std::copy(b->begin(), b->end(), f.begin());
		return f;
	}
	return header_.fingerprint;
}

// ---- fast path ----------------------------------------------------------------------------------
Result<void> Reader::loadFromFooter() {
	const std::uint64_t size = report_.fileSize;
	if (size < headerSize_ + kFooterSize + kChunkHeaderSize) return fail(ErrorCode::Truncated, "too small to hold a footer");

	Bytes fb(kFooterSize);
	LTL_TRY(file_->readAt(size - kFooterSize, fb));
	LTL_ASSIGN(const Footer f, decodeFooter(fb));
	if (f.indexOffset < headerSize_ || f.indexOffset > size || f.indexSize < kChunkHeaderSize ||
		f.indexOffset + f.indexSize + kFooterSize != size)
		return fail(ErrorCode::Corrupt, "footer does not point at a valid index position");

	Bytes ib(f.indexSize);
	LTL_TRY(file_->readAt(f.indexOffset, ib));
	LTL_ASSIGN(const ChunkHeader ih, decodeChunkHeader(ByteSpan(ib).first(kChunkHeaderSize)));
	if (ih.type != static_cast<std::uint8_t>(ChunkType::Index) || ih.storedSize + kChunkHeaderSize != f.indexSize)
		return fail(ErrorCode::Corrupt, "index chunk header is inconsistent with the footer");
	ByteSpan stored = ByteSpan(ib).subspan(kChunkHeaderSize);
	const std::uint32_t crc = crc32(stored);
	if (crc != ih.payloadCrc || crc != f.indexPayloadCrc) return fail(ErrorCode::ChecksumMismatch, "index payload CRC mismatch");
	LTL_ASSIGN(Bytes raw, decompressPayload(ih.codec, stored, ih.rawSize));
	LTL_ASSIGN(Index idx, decodeIndex(raw));

	if (idx.chunks.size() != f.chunkCount || idx.eventCount() != f.eventCount || idx.keyframeCount() != f.keyframeCount ||
		idx.sessions.size() != f.sessionCount || idx.recordedMs() != f.recordedMs)
		return fail(ErrorCode::Corrupt, "index totals disagree with the footer");
	std::uint64_t pos = headerSize_;
	for (const ChunkInfo& c : idx.chunks) {
		if (c.offset != pos || !chunkSizesPlausible(c.h, opt_.maxChunkRawSize) || c.endOffset() > f.indexOffset)
			return fail(ErrorCode::Corrupt, "chunk table is not contiguous", c.offset);
		pos = c.endOffset();
	}
	if (pos != f.indexOffset) return fail(ErrorCode::Corrupt, "chunk table does not end at the index");

	index_ = std::move(idx);
	report_.usedFooter = true;
	report_.validEnd = f.indexOffset;
	return {};
}

// ---- recovery: scan the chunks ------------------------------------------------------------------
Result<void> Reader::rebuild(std::string why) {
	report_.recovered = true;
	report_.reason = std::move(why);
	const std::uint64_t size = report_.fileSize;
	IndexBuilder builder;
	std::uint64_t pos = headerSize_;
	std::uint64_t validEnd = headerSize_;
	Bytes hb(kChunkHeaderSize);

	while (size - pos >= kChunkHeaderSize) {
		LTL_TRY(file_->readAt(pos, hb));
		auto parsed = decodeChunkHeader(hb);
		if (!parsed) break;  // not a chunk: torn tail or garbage
		const ChunkHeader& h = *parsed;
		const std::uint64_t end = pos + kChunkHeaderSize + h.storedSize;
		if (end > size) break;  // the last chunk was only partly written

		if (h.type == static_cast<std::uint8_t>(ChunkType::Index)) {  // derived data: skip, never trust
			pos = end;
			continue;
		}
		if (!chunkSizesPlausible(h, opt_.maxChunkRawSize)) break;
		Bytes payload(h.storedSize);
		LTL_TRY(file_->readAt(pos + kChunkHeaderSize, payload));
		if (crc32(payload) != h.payloadCrc) break;  // torn or corrupt

		const ChunkInfo ci{pos, h};
		if (h.type == static_cast<std::uint8_t>(ChunkType::Events)) {
			auto raw = decompressPayload(h.codec, payload, h.rawSize);
			if (!raw) break;
			auto events = decodeEventChunk(*raw, h);
			if (!events) break;
			if (!builder.addChunk(ci)) break;
			for (const Event& e : *events) builder.addEvent(h.session, e.t, e.payload);
		} else if (!builder.addChunk(ci)) {
			break;
		}
		validEnd = end;
		pos = end;
	}
	index_ = builder.take();
	report_.validEnd = validEnd;
	report_.discardedBytes = size - validEnd;
	return {};
}

Result<void> Reader::loadMeta() {
	for (std::size_t i = 0; i < index_.chunks.size(); ++i) {
		if (!index_.chunks[i].is(ChunkType::Meta)) continue;
		auto raw = readChunkPayload(i);
		auto tags = raw ? decodeTags(*raw) : Result<MetaTags>(unexpected(raw.error()));
		if (!tags) { ++report_.skippedMetaChunks; continue; }  // metadata is auxiliary: never fatal
		tags_.merge(*tags);
	}
	return {};
}

void Reader::indexKeyframes() {
	keyframes_.clear();
	for (std::size_t i = 0; i < index_.chunks.size(); ++i)
		if (index_.chunks[i].is(ChunkType::Keyframe)) keyframes_.push_back(static_cast<std::uint32_t>(i));
}

// ---- chunk access -------------------------------------------------------------------------------
Result<Bytes> Reader::readChunkPayload(std::size_t i) const {
	if (i >= index_.chunks.size()) return fail(ErrorCode::InvalidArgument, "chunk index out of range");
	const ChunkInfo& ci = index_.chunks[i];
	if (!chunkSizesPlausible(ci.h, opt_.maxChunkRawSize)) return fail(ErrorCode::LimitExceeded, "implausible chunk size", ci.offset);
	Bytes buf(kChunkHeaderSize + static_cast<std::size_t>(ci.h.storedSize));
	LTL_TRY(file_->readAt(ci.offset, buf));
	LTL_ASSIGN(const ChunkHeader onDisk, decodeChunkHeader(ByteSpan(buf).first(kChunkHeaderSize)));
	if (!(onDisk == ci.h)) return fail(ErrorCode::Corrupt, "chunk header on disk differs from the index", ci.offset);
	ByteSpan stored = ByteSpan(buf).subspan(kChunkHeaderSize);
	if (crc32(stored) != ci.h.payloadCrc) return fail(ErrorCode::ChecksumMismatch, "chunk payload CRC mismatch", ci.offset);
	return decompressPayload(ci.h.codec, stored, ci.h.rawSize);
}

Result<std::vector<Event>> Reader::readEvents(std::size_t i, bool skipUnknown) const {
	if (i >= index_.chunks.size() || !index_.chunks[i].is(ChunkType::Events))
		return fail(ErrorCode::InvalidArgument, "chunk is not an events chunk");
	LTL_ASSIGN(Bytes raw, readChunkPayload(i));
	LTL_ASSIGN(std::vector<Event> events, decodeEventChunk(raw, index_.chunks[i].h));
	if (skipUnknown)
		std::erase_if(events, [](const Event& e) { return std::holds_alternative<UnknownEvent>(e.payload); });
	return events;
}

Result<Keyframe> Reader::readKeyframe(std::size_t i) const {
	if (i >= index_.chunks.size() || !index_.chunks[i].is(ChunkType::Keyframe))
		return fail(ErrorCode::InvalidArgument, "chunk is not a keyframe");
	LTL_ASSIGN(Bytes raw, readChunkPayload(i));
	const ChunkHeader& h = index_.chunks[i].h;
	Keyframe k;
	k.session = h.session;
	k.t = h.tStart;
	k.eventSeq = h.firstSeq;
	LTL_TRY(decodeSnapshot(raw, k.reason, k.snapshot));
	if (k.snapshot.objects.size() != h.count) return fail(ErrorCode::Corrupt, "keyframe object count differs from its chunk header", index_.chunks[i].offset);
	return k;
}

Result<KeyframeReason> Reader::readKeyframeReason(std::size_t i) const {
	if (i >= index_.chunks.size() || !index_.chunks[i].is(ChunkType::Keyframe))
		return fail(ErrorCode::InvalidArgument, "chunk is not a keyframe");
	LTL_ASSIGN(Bytes raw, readChunkPayload(i));
	if (raw.empty()) return fail(ErrorCode::Corrupt, "keyframe payload is empty", index_.chunks[i].offset);
	return static_cast<KeyframeReason>(raw[0]);  // (decodeSnapshot reads the same byte first)
}

std::optional<std::size_t> Reader::findKeyframe(std::uint32_t session, TimeMs t) const {
	const std::pair<std::uint32_t, TimeMs> key{session, t};
	auto it = std::upper_bound(keyframes_.begin(), keyframes_.end(), key,
		[&](const std::pair<std::uint32_t, TimeMs>& k, std::uint32_t chunk) {
			const ChunkHeader& h = index_.chunks[chunk].h;
			return k < std::pair<std::uint32_t, TimeMs>{h.session, h.tStart};
		});
	if (it == keyframes_.begin()) return std::nullopt;
	return static_cast<std::size_t>(*std::prev(it));
}

Result<void> Reader::forEachEvent(std::size_t firstChunk, std::size_t endChunk,
	const std::function<bool(const Event&, std::uint32_t)>& fn, bool skipUnknown) const {
	endChunk = (std::min)(endChunk, index_.chunks.size());
	for (std::size_t i = firstChunk; i < endChunk; ++i) {
		if (!index_.chunks[i].is(ChunkType::Events)) continue;
		LTL_ASSIGN(std::vector<Event> events, readEvents(i, skipUnknown));
		for (const Event& e : events)
			if (!fn(e, index_.chunks[i].h.session)) return {};
	}
	return {};
}

Result<void> Reader::verify() const {
	for (std::size_t i = 0; i < index_.chunks.size(); ++i) {
		const ChunkInfo& c = index_.chunks[i];
		if (c.is(ChunkType::Events)) { LTL_TRY(readEvents(i)); }
		else if (c.is(ChunkType::Keyframe)) { LTL_TRY(readKeyframe(i)); }
		else { LTL_TRY(readChunkPayload(i)); }
	}
	return {};
}

} // namespace ltl::gdtl
