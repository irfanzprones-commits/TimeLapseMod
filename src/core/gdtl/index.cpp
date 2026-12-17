#include "core/gdtl/index.hpp"
#include <algorithm>

namespace ltl::gdtl {

std::uint64_t Index::eventCount() const {
	std::uint64_t n = 0;
	for (const ChunkInfo& c : chunks) if (c.is(ChunkType::Events)) n += c.h.count;
	return n;
}
std::uint32_t Index::keyframeCount() const {
	std::uint32_t n = 0;
	for (const ChunkInfo& c : chunks) if (c.is(ChunkType::Keyframe)) ++n;
	return n;
}
std::uint64_t Index::recordedMs() const {
	std::uint64_t n = 0;
	for (const SessionInfo& s : sessions) n += s.durationMs;
	return n;
}

SessionInfo* IndexBuilder::ensureSession(std::uint32_t ordinal) {
	if (ordinal > idx_.sessions.size()) return nullptr;  // sessions are numbered 0,1,2,... without gaps
	if (ordinal == idx_.sessions.size()) {
		SessionInfo s;
		s.ordinal = ordinal;
		idx_.sessions.push_back(s);
	}
	return &idx_.sessions[ordinal];
}

bool IndexBuilder::addChunk(const ChunkInfo& c) {
	const bool isEvents = c.is(ChunkType::Events);
	if (isEvents || c.is(ChunkType::Keyframe)) {
		SessionInfo* s = ensureSession(c.h.session);
		if (!s) return false;
		if (s->chunkCount == 0) s->firstChunk = static_cast<std::uint32_t>(idx_.chunks.size());
		++s->chunkCount;
		if (isEvents) s->eventCount += c.h.count;
		s->durationMs = (std::max)(s->durationMs, c.h.tEnd);
	}
	idx_.chunks.push_back(c);
	return true;
}

void IndexBuilder::addEvent(std::uint32_t session, TimeMs t, const EventPayload& p) {
	SessionInfo* s = ensureSession(session);
	if (!s) return;
	s->durationMs = (std::max)(s->durationMs, t);
	if (isCosmeticType(eventTypeId(p))) idx_.flags |= kIndexFlagHasCosmetic;
	if (auto* st = std::get_if<SessionStart>(&p)) {
		s->hasStart = true;
		s->wallStartUnixMs = st->wallClockUnixMs;
		s->utcOffsetMinutes = st->utcOffsetMinutes;
		s->gdVersion = st->gdVersion;
		s->modVersion = st->modVersion;
		s->recordingFlags = st->recordingFlags;
	} else if (auto* en = std::get_if<SessionEnd>(&p)) {
		s->hasEnd = true;
		s->endT = t;
		s->wallEndUnixMs = en->wallClockUnixMs;
		s->endReason = static_cast<std::uint32_t>(en->reason);
	} else if (auto* bm = std::get_if<Bookmark>(&p)) {
		idx_.bookmarks.push_back(BookmarkInfo{session, t, bm->label});
	}
}

// Index payload = a list of sections: u8 id, varint length, bytes. Unknown sections are skipped.
//   1 chunk table   2 session table   3 bookmark table   4 flags
namespace {
constexpr std::uint8_t kSecChunks = 1, kSecSessions = 2, kSecBookmarks = 3, kSecFlags = 4;

void putSection(ByteWriter& w, std::uint8_t id, const ByteWriter& body) {
	w.u8(id);
	w.varint(body.size());
	w.bytes(body.view());
}
}

Bytes encodeIndex(const Index& idx) {
	ByteWriter out(idx.chunks.size() * (8 + kChunkHeaderSize) + 256);

	ByteWriter chunks(idx.chunks.size() * (8 + kChunkHeaderSize) + 8);
	chunks.varint(idx.chunks.size());
	for (const ChunkInfo& c : idx.chunks) {
		chunks.u64(c.offset);
		chunks.bytes(ByteSpan(encodeChunkHeader(c.h)));
	}
	putSection(out, kSecChunks, chunks);

	ByteWriter sessions;
	sessions.varint(idx.sessions.size());
	for (const SessionInfo& s : idx.sessions) {
		sessions.varint(s.ordinal);
		sessions.u8(static_cast<std::uint8_t>((s.hasStart ? 1 : 0) | (s.hasEnd ? 2 : 0)));
		sessions.svarint(s.wallStartUnixMs);
		sessions.svarint(s.utcOffsetMinutes);
		sessions.varint(s.gdVersion);
		sessions.string(s.modVersion);
		sessions.varint(s.recordingFlags);
		sessions.varint(s.durationMs);
		sessions.varint(s.eventCount);
		sessions.varint(s.firstChunk);
		sessions.varint(s.chunkCount);
		sessions.varint(s.endT);
		sessions.svarint(s.wallEndUnixMs);
		sessions.varint(s.endReason);
	}
	putSection(out, kSecSessions, sessions);

	ByteWriter marks;
	marks.varint(idx.bookmarks.size());
	for (const BookmarkInfo& b : idx.bookmarks) {
		marks.varint(b.session);
		marks.varint(b.t);
		marks.string(b.label);
	}
	putSection(out, kSecBookmarks, marks);

	ByteWriter flags;
	flags.varint(idx.flags);
	putSection(out, kSecFlags, flags);
	return out.take();
}

Result<Index> decodeIndex(ByteSpan raw) {
	Index idx;
	bool haveChunks = false;
	ByteReader top(raw);
	while (!top.atEnd()) {
		const std::uint8_t id = top.u8();
		const std::uint64_t len = top.varint();
		ByteSpan body = top.bytes64(len);
		if (!top.ok()) return fail(ErrorCode::Corrupt, "index section is truncated");
		ByteReader r(body);
		switch (id) {
			case kSecChunks: {
				const std::size_t n = r.count(8 + kChunkHeaderSize);
				idx.chunks.reserve(n);
				for (std::size_t i = 0; i < n && r.ok(); ++i) {
					ChunkInfo c;
					c.offset = r.u64();
					ByteSpan hb = r.bytes(kChunkHeaderSize);
					if (!r.ok()) break;
					auto h = decodeChunkHeader(hb);
					if (!h) return fail(ErrorCode::Corrupt, "index holds a damaged chunk header");
					c.h = *h;
					idx.chunks.push_back(c);
				}
				haveChunks = true;
				break;
			}
			case kSecSessions: {
				const std::size_t n = r.count(14);
				idx.sessions.reserve(n);
				for (std::size_t i = 0; i < n && r.ok(); ++i) {
					SessionInfo s;
					s.ordinal = static_cast<std::uint32_t>(r.varint());
					const std::uint8_t f = r.u8();
					s.hasStart = (f & 1) != 0;
					s.hasEnd = (f & 2) != 0;
					s.wallStartUnixMs = r.svarint();
					s.utcOffsetMinutes = static_cast<std::int32_t>(r.svarint());
					s.gdVersion = static_cast<std::uint32_t>(r.varint());
					s.modVersion = r.string();
					s.recordingFlags = static_cast<std::uint32_t>(r.varint());
					s.durationMs = r.varint();
					s.eventCount = r.varint();
					s.firstChunk = static_cast<std::uint32_t>(r.varint());
					s.chunkCount = static_cast<std::uint32_t>(r.varint());
					s.endT = r.varint();
					s.wallEndUnixMs = r.svarint();
					s.endReason = static_cast<std::uint32_t>(r.varint());
					idx.sessions.push_back(std::move(s));
				}
				break;
			}
			case kSecBookmarks: {
				const std::size_t n = r.count(3);
				idx.bookmarks.reserve(n);
				for (std::size_t i = 0; i < n && r.ok(); ++i) {
					BookmarkInfo b;
					b.session = static_cast<std::uint32_t>(r.varint());
					b.t = r.varint();
					b.label = r.string();
					idx.bookmarks.push_back(std::move(b));
				}
				break;
			}
			case kSecFlags:
				idx.flags = static_cast<std::uint32_t>(r.varint());
				break;
			default:
				break;  // unknown section: skipped
		}
		if (!r.ok()) return fail(ErrorCode::Corrupt, "index section is malformed");
	}
	if (!haveChunks) return fail(ErrorCode::Corrupt, "index has no chunk table");
	return idx;
}

} // namespace ltl::gdtl
