#include "core/gdtl/writer.hpp"
#include "core/crc32.hpp"

namespace ltl::gdtl {

Result<std::unique_ptr<Writer>> Writer::create(std::unique_ptr<IFile> file, const HeaderInfo& header, const WriterOptions& opt) {
	if (!file) return fail(ErrorCode::InvalidArgument, "null file");
	std::unique_ptr<Writer> w(new Writer(std::move(file), opt));
	HeaderInfo h = header;
	h.versionMajor = kVersionMajor;
	h.versionMinor = kVersionMinor;
	const Bytes hb = encodeFileHeader(h);
	if (hb.size() > kMaxFileHeaderSize) return fail(ErrorCode::LimitExceeded, "file header is too large");
	LTL_TRY(w->file_->truncate(0));
	LTL_TRY(w->file_->writeAt(0, hb));
	w->endOffset_ = hb.size();
	return w;
}

Result<std::unique_ptr<Writer>> Writer::openForAppend(std::unique_ptr<IFile> file, const WriterOptions& opt, OpenReport* report) {
	if (!file) return fail(ErrorCode::InvalidArgument, "null file");
	std::unique_ptr<Writer> w(new Writer(std::move(file), opt));
	{
		LTL_ASSIGN(Reader r, Reader::open(*w->file_));
		if (report) *report = r.report();
		w->builder_ = IndexBuilder(r.index());
		w->endOffset_ = r.report().validEnd;
		w->sessionCount_ = static_cast<std::uint32_t>(r.index().sessions.size());
		w->totalEvents_ = r.index().eventCount();
	}
	// The index and footer are derived data: dropping them (or a torn tail) never loses events.
	LTL_TRY(w->file_->truncate(w->endOffset_));
	return w;
}

Result<void> Writer::ready() const {
	if (failed_) return unexpected(*failed_);
	if (closed_) return fail(ErrorCode::InvalidState, "writer is closed");
	return {};
}

Result<ChunkInfo> Writer::emitChunk(ChunkType type, std::uint32_t session, std::uint32_t count, TimeMs tStart, TimeMs tEnd,
	std::uint64_t firstSeq, ByteSpan raw) {
	if (raw.size() > kMaxChunkRawSize) return fail(ErrorCode::LimitExceeded, "chunk payload exceeds the size limit");
	Codec used = Codec::Stored;
	const Bytes stored = compressPayload(opt_.codec, raw, used);

	ChunkHeader h;
	h.type = static_cast<std::uint8_t>(type);
	h.codec = static_cast<std::uint8_t>(used);
	h.storedSize = static_cast<std::uint32_t>(stored.size());
	h.rawSize = static_cast<std::uint32_t>(raw.size());
	h.payloadCrc = crc32(stored);
	h.count = count;
	h.session = session;
	h.tStart = tStart;
	h.tEnd = tEnd;
	h.firstSeq = firstSeq;

	ByteWriter buf(kChunkHeaderSize + stored.size());
	buf.bytes(ByteSpan(encodeChunkHeader(h)));
	buf.bytes(ByteSpan(stored));
	auto wrote = file_->writeAt(endOffset_, buf.view());  // one contiguous write keeps the torn-write window small
	if (!wrote) { failed_ = wrote.error(); return unexpected(*failed_); }

	const ChunkInfo ci{endOffset_, h};
	endOffset_ += buf.size();
	if (type != ChunkType::Index) {
		++stats_.chunks;
		stats_.rawBytes += raw.size();
		stats_.storedBytes += stored.size();
	}
	return ci;
}

Result<void> Writer::flushEventChunk() {
	if (pendingCount_ == 0) return {};
	LTL_ASSIGN(const ChunkInfo ci, emitChunk(ChunkType::Events, pendingSession_, pendingCount_, pendingStart_, pendingPrevT_,
		pendingFirstSeq_, pending_.view()));
	builder_.addChunk(ci);
	pending_.clear();
	pendingCount_ = 0;
	return {};
}

Result<void> Writer::appendEvent(const Event& e) {
	LTL_TRY(ready());
	const std::uint64_t type = eventTypeId(e.payload);
	if (!isValidEventType(type)) return fail(ErrorCode::InvalidArgument, "event type id too large");
	const bool isStart = std::holds_alternative<SessionStart>(e.payload);
	if (!isStart && !sessionOpen_) return fail(ErrorCode::InvalidState, "appendEvent before SessionStart");

	scratch_.clear();
	LTL_TRY(encodeEventPayload(scratch_, e.payload));  // validates the event before any state changes
	if (scratch_.size() > kMaxChunkRawSize - 64) return fail(ErrorCode::LimitExceeded, "event payload exceeds the size limit");

	if (pendingCount_ > 0 && (isStart || pending_.size() + scratch_.size() + 64 > kMaxChunkRawSize))
		LTL_TRY(flushEventChunk());

	TimeMs t = e.t;
	if (isStart) {
		curSession_ = sessionCount_++;
		sessionOpen_ = true;
	} else if (t < lastT_) {
		t = lastT_;
		++stats_.clampedTimestamps;
	}
	lastT_ = t;

	if (pendingCount_ == 0) {
		pendingSession_ = curSession_;
		pendingStart_ = t;
		pendingPrevT_ = t;
		pendingFirstSeq_ = totalEvents_;
	}
	writeEventEnvelope(pending_, t - pendingPrevT_, type, e.action, scratch_.view());
	pendingPrevT_ = t;
	++pendingCount_;
	++totalEvents_;
	++stats_.events;
	builder_.addEvent(curSession_, t, e.payload);

	if (pendingCount_ >= opt_.maxEventsPerChunk || pending_.size() >= opt_.maxChunkRawBytes) LTL_TRY(flushEventChunk());
	return {};
}

Result<void> Writer::appendKeyframe(TimeMs t, KeyframeReason reason, const Snapshot& snapshot) {
	LTL_TRY(ready());
	if (!sessionOpen_) return fail(ErrorCode::InvalidState, "appendKeyframe before SessionStart");
	LTL_ASSIGN(const Bytes raw, encodeSnapshot(snapshot, reason));  // validates before any state changes
	if (raw.size() > kMaxChunkRawSize) return fail(ErrorCode::LimitExceeded, "keyframe exceeds the size limit");
	LTL_TRY(flushEventChunk());
	if (t < lastT_) { t = lastT_; ++stats_.clampedTimestamps; }
	lastT_ = t;
	LTL_ASSIGN(const ChunkInfo ci, emitChunk(ChunkType::Keyframe, curSession_, static_cast<std::uint32_t>(snapshot.objects.size()),
		t, t, totalEvents_, ByteSpan(raw)));
	builder_.addChunk(ci);
	++stats_.keyframes;
	return {};
}

Result<void> Writer::appendMeta(const MetaTags& tags) {
	LTL_TRY(ready());
	LTL_TRY(flushEventChunk());
	const Bytes raw = encodeTags(tags);
	LTL_ASSIGN(const ChunkInfo ci, emitChunk(ChunkType::Meta, 0, static_cast<std::uint32_t>(tags.all().size()), 0, 0, 0, ByteSpan(raw)));
	builder_.addChunk(ci);
	return {};
}

Result<void> Writer::flush(Durability how) {
	LTL_TRY(ready());
	LTL_TRY(flushEventChunk());
	auto r = how == Durability::Device ? file_->sync() : file_->flush();
	if (!r) { failed_ = r.error(); return unexpected(*failed_); }
	return {};
}

Result<bool> Writer::closeDanglingSession() {
	LTL_TRY(ready());
	if (sessionOpen_) return false;
	const auto& sessions = builder_.index().sessions;
	if (sessions.empty() || sessions.back().hasEnd) return false;
	const std::uint32_t ordinal = sessions.back().ordinal;
	const TimeMs duration = sessions.back().durationMs;
	SessionEnd end;
	end.wallClockUnixMs = sessions.back().hasStart ? sessions.back().wallStartUnixMs + static_cast<std::int64_t>(duration) : 0;
	end.reason = SessionEndReason::Recovered;
	// Reopen that session for exactly one event; appendEvent() would otherwise refuse an event without a session.
	curSession_ = ordinal;
	sessionOpen_ = true;
	lastT_ = duration;
	const auto appended = appendEvent(Event{duration, 0, end});
	sessionOpen_ = false;
	if (!appended) return unexpected(appended.error());
	LTL_TRY(flushEventChunk());
	return true;
}

Result<void> Writer::close() {
	if (closed_) return {};
	if (failed_) return unexpected(*failed_);
	LTL_TRY(flushEventChunk());

	const Index& idx = builder_.index();
	const Bytes raw = encodeIndex(idx);
	LTL_ASSIGN(const ChunkInfo ic, emitChunk(ChunkType::Index, 0, static_cast<std::uint32_t>(idx.chunks.size()), 0, 0, 0, ByteSpan(raw)));

	Footer f;
	f.indexOffset = ic.offset;
	f.indexSize = static_cast<std::uint32_t>(kChunkHeaderSize + ic.h.storedSize);
	f.chunkCount = static_cast<std::uint32_t>(idx.chunks.size());
	f.eventCount = idx.eventCount();
	f.recordedMs = idx.recordedMs();
	f.keyframeCount = idx.keyframeCount();
	f.sessionCount = static_cast<std::uint32_t>(idx.sessions.size());
	f.flags = (idx.flags & kIndexFlagHasCosmetic) ? kFooterFlagHasCosmetic : 0u;
	f.indexPayloadCrc = ic.h.payloadCrc;
	auto wrote = file_->writeAt(endOffset_, ByteSpan(encodeFooter(f)));
	if (!wrote) { failed_ = wrote.error(); return unexpected(*failed_); }
	endOffset_ += kFooterSize;
	auto flushed = opt_.syncOnClose ? file_->sync() : file_->flush();
	if (!flushed) { failed_ = flushed.error(); return unexpected(*failed_); }
	closed_ = true;
	return {};
}

} // namespace ltl::gdtl
