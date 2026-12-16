#include <set>
#include "file_util.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace fu;

// ---- byte layouts (these tests pin the documented format) ------------------------------------------
TEST(layout_file_header_matches_the_spec) {
	HeaderInfo h;
	h.gdVersion = 2091;
	h.createdUnixMs = 0x0102030405060708ull;
	for (int i = 0; i < 16; ++i) { h.id[static_cast<std::size_t>(i)] = static_cast<Byte>(0x10 + i); h.parent[static_cast<std::size_t>(i)] = static_cast<Byte>(0x20 + i); }
	for (int i = 0; i < 32; ++i) h.fingerprint[static_cast<std::size_t>(i)] = static_cast<Byte>(0x40 + i);
	h.flags = 0xAABBCCDD;
	h.tags.setString(meta_tag::kLevelName, "Hi");
	h.tags.setU64(9999, 300);  // an unknown tag must survive
	const Bytes b = encodeFileHeader(h);

	const Byte magic[] = {0x89, 'G', 'D', 'T', 'L', 0x0D, 0x0A, 0x1A};
	for (int i = 0; i < 8; ++i) CHECK_EQ(b[static_cast<std::size_t>(i)], magic[i]);
	CHECK_EQ(b[8], 1);  CHECK_EQ(b[9], 0);    // major 1
	CHECK_EQ(b[10], 0); CHECK_EQ(b[11], 0);   // minor 0
	ByteReader r(ByteSpan(b).subspan(12));
	CHECK_EQ(r.u32(), b.size());              // headerSize
	CHECK_EQ(r.u32(), 0xAABBCCDDu);           // flags
	CHECK_EQ(r.u32(), 2091u);                 // gdVersion
	CHECK_EQ(r.u64(), 0x0102030405060708ull); // createdUnixMs
	CHECK_EQ(b[32], 0x10); CHECK_EQ(b[47], 0x1F);   // id at 32..48
	CHECK_EQ(b[48], 0x20); CHECK_EQ(b[63], 0x2F);   // parent at 48..64
	CHECK_EQ(b[64], 0x40); CHECK_EQ(b[95], 0x5F);   // fingerprint at 64..96
	CHECK_EQ(b[96], 1);    CHECK_EQ(b[97], 2);      // first tag: id 1, length 2
	CHECK_EQ(b[98], 'H');  CHECK_EQ(b[99], 'i');
	ByteReader c(ByteSpan(b).subspan(b.size() - 4));
	CHECK_EQ(c.u32(), crc32(ByteSpan(b).first(b.size() - 4)));  // CRC-32 of everything before it

	auto back = decodeFileHeader(b);
	REQUIRE_OK(back);
	CHECK(back->id == h.id && back->parent == h.parent && back->fingerprint == h.fingerprint);
	CHECK_EQ(back->createdUnixMs, h.createdUnixMs);
	CHECK_EQ(back->gdVersion, 2091u);
	CHECK_EQ(back->flags, 0xAABBCCDDu);
	CHECK(back->tags == h.tags);
	CHECK_EQ(back->tags.getU64(9999).value_or(0), 300u);
	CHECK_EQ(back->tags.getString(meta_tag::kLevelName).value_or(""), std::string("Hi"));
}

TEST(layout_file_header_rejections) {
	const Bytes good = encodeFileHeader(testHeader());
	{ Bytes b = good; b[0] ^= 1; CHECK_ERR(decodeFileHeader(b), ErrorCode::NotAGdtl); }
	{ Bytes b = good; b[40] ^= 1; CHECK_ERR(decodeFileHeader(b), ErrorCode::ChecksumMismatch); }
	{ Bytes b = good; b[b.size() - 1] ^= 1; CHECK_ERR(decodeFileHeader(b), ErrorCode::ChecksumMismatch); }
	{ Bytes b = good; b[8] = 2; CHECK_ERR(decodeFileHeader(b), ErrorCode::UnsupportedVersion); }  // checked before the CRC
	{ Bytes b = good; b[8] = 0; CHECK_ERR(decodeFileHeader(b), ErrorCode::UnsupportedVersion); }
	{ Bytes b = good; b.pop_back(); CHECK_ERR(decodeFileHeader(b), ErrorCode::Truncated); }
	{ Bytes b = good; b[12] = 0; b[13] = 0; b[14] = 0; b[15] = 0; CHECK_ERR(decodeFileHeader(b), ErrorCode::Corrupt); }  // implausible size
	CHECK_ERR(peekHeaderSize(ByteSpan(good).first(15)), ErrorCode::Truncated);
}

TEST(layout_chunk_header_and_footer_match_the_spec) {
	ChunkHeader h;
	h.type = 2; h.codec = 1; h.flags = 0;
	h.storedSize = 0x11223344; h.rawSize = 0x55667788; h.payloadCrc = 0x99AABBCC; h.count = 7; h.session = 3;
	h.tStart = 0x0102030405060708ull; h.tEnd = 0x1112131415161718ull; h.firstSeq = 0x2122232425262728ull;
	const Bytes b = encodeChunkHeader(h);
	REQUIRE_EQ(b.size(), kChunkHeaderSize);
	CHECK_EQ(b[0], 'G'); CHECK_EQ(b[1], 'D'); CHECK_EQ(b[2], 'C'); CHECK_EQ(b[3], 'K');
	CHECK_EQ(b[4], 2);   CHECK_EQ(b[5], 1);
	ByteReader r(ByteSpan(b).subspan(8));
	CHECK_EQ(r.u32(), 0x11223344u); CHECK_EQ(r.u32(), 0x55667788u); CHECK_EQ(r.u32(), 0x99AABBCCu);
	CHECK_EQ(r.u32(), 7u);  CHECK_EQ(r.u32(), 3u);  CHECK_EQ(r.u32(), 0u);  // count, session, reserved
	CHECK_EQ(r.u64(), 0x0102030405060708ull); CHECK_EQ(r.u64(), 0x1112131415161718ull); CHECK_EQ(r.u64(), 0x2122232425262728ull);
	CHECK_EQ(r.u32(), 0u);  // reserved
	CHECK_EQ(r.u32(), crc32(ByteSpan(b).first(60)));
	auto back = decodeChunkHeader(b);
	REQUIRE_OK(back);
	CHECK(*back == h);
	for (std::size_t i = 0; i < b.size(); ++i) { Bytes bad = b; bad[i] ^= 0x40; CHECK(!decodeChunkHeader(bad)); }  // any damaged byte is caught

	Footer f;
	f.indexOffset = 0x0102030405060708ull; f.indexSize = 0x11121314; f.chunkCount = 21; f.eventCount = 0x3132333435363738ull;
	f.recordedMs = 0x4142434445464748ull; f.keyframeCount = 5; f.sessionCount = 2; f.flags = 1; f.indexPayloadCrc = 0xDEADBEEF;
	const Bytes fb = encodeFooter(f);
	REQUIRE_EQ(fb.size(), kFooterSize);
	CHECK_EQ(fb[60], 'G'); CHECK_EQ(fb[61], 'D'); CHECK_EQ(fb[62], 'T'); CHECK_EQ(fb[63], 'E');  // end marker is the LAST 4 bytes
	ByteReader fr(fb);
	CHECK_EQ(fr.u64(), 0x0102030405060708ull); CHECK_EQ(fr.u32(), 0x11121314u); CHECK_EQ(fr.u32(), 21u);
	CHECK_EQ(fr.u64(), 0x3132333435363738ull); CHECK_EQ(fr.u64(), 0x4142434445464748ull);
	CHECK_EQ(fr.u32(), 5u); CHECK_EQ(fr.u32(), 2u); CHECK_EQ(fr.u32(), 1u); CHECK_EQ(fr.u32(), 0xDEADBEEFu);
	fr.u64();  // reserved
	CHECK_EQ(fr.u32(), crc32(ByteSpan(fb).first(56)));
	auto fback = decodeFooter(fb);
	REQUIRE_OK(fback);
	CHECK(*fback == f);
	for (std::size_t i = 0; i < fb.size(); ++i) { Bytes bad = fb; bad[i] ^= 0x40; CHECK(!decodeFooter(bad)); }
}

// ---- writer + reader --------------------------------------------------------------------------------
TEST(roundtrip_two_sessions_with_cosmetic_events) {
	const auto sc = smallScript(1, 2, 120, true);
	WriterOptions opt; opt.maxEventsPerChunk = 16;
	auto st = writeScript(sc, opt);
	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	CHECK(r->report().usedFooter);
	CHECK(!r->report().recovered);
	CHECK_EQ(r->report().discardedBytes, 0u);

	// events: exactly what was written, in order, bit for bit
	const auto got = allEvents(*r);
	const auto want = scriptEvents(sc);
	REQUIRE_EQ(got.size(), want.size());
	CHECK(sameEvents(got, want, want.size()));

	// keyframes: exact snapshots with the right session / time / event ordinal
	std::vector<const sim::Step*> kfs;
	for (const auto& s : sc.steps) if (s.isKeyframe) kfs.push_back(&s);
	REQUIRE_EQ(r->keyframeChunks().size(), kfs.size());
	std::uint64_t seq = 0;
	std::size_t ki = 0;
	std::uint32_t session = 0;
	for (const auto& s : sc.steps) {
		if (!s.isKeyframe) {
			if (std::holds_alternative<SessionStart>(s.event.payload) && seq != 0) ++session;
			if (std::holds_alternative<SessionStart>(s.event.payload) && seq == 0) session = 0;
			++seq;
			continue;
		}
		auto kf = r->readKeyframe(r->keyframeChunks()[ki++]);
		REQUIRE_OK(kf);
		CHECK_EQ(kf->t, s.t);
		CHECK_EQ(kf->eventSeq, seq);
		CHECK_EQ(kf->session, session);
		CHECK_EQ(static_cast<int>(kf->reason), static_cast<int>(s.reason));
		CHECK(exactlyEqual(kf->snapshot, s.snapshot));
	}
	CHECK_OK(r->verify());

	// header + tags
	CHECK(r->header().id == testHeader().id);
	CHECK_EQ(r->tags().getString(meta_tag::kLevelName).value_or(""), std::string("Test Level 1"));
	CHECK_EQ(r->header().versionMajor, kVersionMajor);
}

TEST(index_session_and_bookmark_tables_are_correct) {
	const auto sc = smallScript(2, 3, 80, false);
	auto st = writeScript(sc);
	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	const Index& idx = r->index();
	REQUIRE_EQ(idx.sessions.size(), 3u);

	// recompute the expectation from the script
	std::vector<std::uint64_t> evCount(3, 0), maxT(3, 0);
	std::vector<std::int64_t> wall(3, 0);
	std::vector<BookmarkInfo> bms;
	int s = -1;
	for (const auto& step : sc.steps) {
		if (step.isKeyframe) { if (s >= 0) maxT[static_cast<std::size_t>(s)] = (std::max)(maxT[static_cast<std::size_t>(s)], step.t); continue; }
		if (auto* ss = std::get_if<SessionStart>(&step.event.payload)) { ++s; wall[static_cast<std::size_t>(s)] = ss->wallClockUnixMs; }
		const auto si = static_cast<std::size_t>(s);
		++evCount[si];
		maxT[si] = (std::max)(maxT[si], step.event.t);
		if (auto* b = std::get_if<Bookmark>(&step.event.payload)) bms.push_back(BookmarkInfo{static_cast<std::uint32_t>(s), step.event.t, b->label});
	}
	std::uint64_t total = 0;
	for (std::size_t i = 0; i < 3; ++i) {
		const SessionInfo& si = idx.sessions[i];
		CHECK_EQ(si.ordinal, i);
		CHECK(si.hasStart); CHECK(si.hasEnd);
		CHECK_EQ(si.wallStartUnixMs, wall[i]);
		CHECK_EQ(si.gdVersion, 2091u);
		CHECK_EQ(si.modVersion, std::string("0.1.0"));
		CHECK_EQ(si.eventCount, evCount[i]);
		CHECK_EQ(si.durationMs, maxT[i]);
		CHECK_EQ(si.endReason, static_cast<std::uint32_t>(SessionEndReason::SavedAndExited));
		total += maxT[i];
	}
	CHECK_EQ(idx.recordedMs(), total);
	CHECK_EQ(idx.eventCount(), sc.eventCount);
	CHECK_EQ(idx.keyframeCount(), sc.keyframes);
	CHECK(idx.bookmarks == bms);
	CHECK_EQ(idx.flags & kIndexFlagHasCosmetic, 0u);  // no cosmetic events in this script

	// and the footer (last 64 bytes) agrees with the index
	Bytes fb(kFooterSize);
	CHECK_OK(mf.readAt(st->data.size() - kFooterSize, fb));
	auto f = decodeFooter(fb);
	REQUIRE_OK(f);
	CHECK_EQ(f->eventCount, sc.eventCount);
	CHECK_EQ(f->sessionCount, 3u);
	CHECK_EQ(f->keyframeCount, sc.keyframes);
	CHECK_EQ(f->recordedMs, total);
	CHECK_EQ(f->chunkCount, idx.chunks.size());
	CHECK_EQ(f->flags, 0u);

	// cosmetic scripts set the flag in both places
	auto st2 = writeScript(smallScript(2, 1, 80, true));
	MemoryFile mf2(st2);
	auto r2 = Reader::open(mf2);
	REQUIRE_OK(r2);
	CHECK((r2->index().flags & kIndexFlagHasCosmetic) != 0);
	Bytes fb2(kFooterSize);
	CHECK_OK(mf2.readAt(st2->data.size() - kFooterSize, fb2));
	auto f2 = decodeFooter(fb2);
	REQUIRE_OK(f2);
	CHECK((f2->flags & kFooterFlagHasCosmetic) != 0);
}

TEST(chunking_rules_are_respected) {
	const auto sc = smallScript(3, 3, 90, true);
	WriterOptions opt; opt.maxEventsPerChunk = 7;
	auto st = writeScript(sc, opt);
	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	std::uint64_t seq = 0;
	std::uint32_t prevSession = 0;
	TimeMs lastTEnd = 0;
	std::uint64_t pos = r->headerSize();
	for (std::size_t i = 0; i < r->index().chunks.size(); ++i) {
		const ChunkInfo& c = r->index().chunks[i];
		CHECK_EQ(c.offset, pos);  // chunks are contiguous
		pos = c.endOffset();
		CHECK(c.h.session >= prevSession);
		if (c.h.session != prevSession) lastTEnd = 0;  // time restarts with each session
		prevSession = c.h.session;
		CHECK(c.h.tStart >= lastTEnd);
		CHECK(c.h.tEnd >= c.h.tStart);
		lastTEnd = c.h.tEnd;
		if (c.is(ChunkType::Events)) {
			CHECK(c.h.count >= 1 && c.h.count <= 7);
			CHECK_EQ(c.h.firstSeq, seq);
			auto evs = r->readEvents(i);
			REQUIRE_OK(evs);
			REQUIRE_EQ(evs->size(), c.h.count);
			CHECK_EQ(evs->front().t, c.h.tStart);
			CHECK_EQ(evs->back().t, c.h.tEnd);
			// a SessionStart always begins a chunk, so no chunk spans two sessions
			for (std::size_t k = 0; k < evs->size(); ++k)
				if (std::holds_alternative<SessionStart>((*evs)[k].payload)) CHECK_EQ(k, 0u);
			seq += c.h.count;
		} else if (c.is(ChunkType::Keyframe)) {
			CHECK_EQ(c.h.firstSeq, seq);  // a keyframe records how many events precede it
			CHECK_EQ(c.h.tStart, c.h.tEnd);
		}
	}
	CHECK_EQ(seq, sc.eventCount);

	// a tiny byte threshold also splits chunks
	WriterOptions small; small.maxChunkRawBytes = 64;
	auto st2 = writeScript(smallScript(4, 1, 40, false), small);
	MemoryFile mf2(st2);
	auto r2 = Reader::open(mf2);
	REQUIRE_OK(r2);
	std::size_t eventChunks = 0;
	for (auto& c : r2->index().chunks) eventChunks += c.is(ChunkType::Events);
	CHECK(eventChunks > 20);
	CHECK_OK(r2->verify());
}

TEST(timestamps_going_backwards_are_clamped_and_counted) {
	auto st = std::make_shared<MemoryFileState>();
	auto w = Writer::create(std::make_unique<MemoryFile>(st), testHeader());
	REQUIRE_OK(w);
	Writer& wr = **w;
	CHECK_OK(wr.appendEvent(Event{0, 0, SessionStart{}}));
	CHECK_OK(wr.appendEvent(Event{1000, 0, Bookmark{"a"}}));
	CHECK_OK(wr.appendEvent(Event{900, 0, Bookmark{"b"}}));   // goes back 100 ms
	CHECK_OK(wr.appendEvent(Event{950, 0, Bookmark{"c"}}));
	CHECK_OK(wr.appendKeyframe(800, KeyframeReason::Manual, Snapshot{}));  // also clamped
	CHECK_OK(wr.appendEvent(Event{1200, 0, Bookmark{"d"}}));
	CHECK_EQ(wr.stats().clampedTimestamps, 3u);
	CHECK_OK(wr.close());
	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	const auto evs = allEvents(*r);
	REQUIRE_EQ(evs.size(), 5u);
	TimeMs prev = 0;
	for (auto& e : evs) { CHECK(e.t >= prev); prev = e.t; }
	CHECK_EQ(evs[2].t, 1000u);
	CHECK_EQ(evs[3].t, 1000u);
	CHECK_EQ(evs[4].t, 1200u);
	auto kf = r->readKeyframe(r->keyframeChunks()[0]);
	REQUIRE_OK(kf);
	CHECK_EQ(kf->t, 1000u);
}

TEST(writer_state_rules_and_rejected_events_leave_no_trace) {
	auto st = std::make_shared<MemoryFileState>();
	auto w = Writer::create(std::make_unique<MemoryFile>(st), testHeader());
	REQUIRE_OK(w);
	Writer& wr = **w;
	CHECK_ERR(wr.appendEvent(Event{0, 0, Bookmark{"too early"}}), ErrorCode::InvalidState);
	CHECK_ERR(wr.appendKeyframe(0, KeyframeReason::Manual, Snapshot{}), ErrorCode::InvalidState);
	CHECK_OK(wr.appendEvent(Event{0, 0, SessionStart{}}));
	CHECK_OK(wr.appendEvent(Event{5, 0, Bookmark{"one"}}));

	ObjectsTransformed bad; bad.columns = col::kAll + 1; bad.objects.resize(2);
	CHECK_ERR(wr.appendEvent(Event{6, 0, bad}), ErrorCode::InvalidArgument);
	UnknownEvent huge; huge.type = 1ull << 62;
	CHECK_ERR(wr.appendEvent(Event{6, 0, huge}), ErrorCode::InvalidArgument);
	CHECK_OK(wr.appendEvent(Event{7, 0, Bookmark{"two"}}));  // the writer is still healthy
	CHECK_OK(wr.close());
	CHECK_OK(wr.close());                                      // idempotent
	CHECK_ERR(wr.appendEvent(Event{8, 0, Bookmark{"late"}}), ErrorCode::InvalidState);

	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	const auto evs = allEvents(*r);
	REQUIRE_EQ(evs.size(), 3u);  // SessionStart, one, two - the rejected events left nothing behind
	CHECK_EQ(std::get<Bookmark>(evs[2].payload).label, std::string("two"));
}

TEST(compression_is_used_when_it_pays_and_skipped_when_it_does_not) {
	const auto sc = smallScript(5, 1, 200, false);
	WriterOptions opt;  // default: LZ4
	auto st = writeScript(sc, opt);
	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	std::size_t lz4 = 0;
	for (auto& c : r->index().chunks) if (c.h.codec == static_cast<std::uint8_t>(Codec::Lz4Block)) ++lz4;
	CHECK(lz4 > 0);

	WriterOptions off; off.codec = Codec::Stored;
	auto st2 = writeScript(sc, off);
	CHECK(st2->data.size() > st->data.size());  // compression really shrinks the file

	// incompressible payloads fall back to Stored, and still round-trip
	auto st3 = std::make_shared<MemoryFileState>();
	auto w = Writer::create(std::make_unique<MemoryFile>(st3), testHeader());
	REQUIRE_OK(w);
	CHECK_OK((*w)->appendEvent(Event{0, 0, SessionStart{}}));
	Rng rng(3);
	UnknownEvent junk; junk.type = 300;
	for (int i = 0; i < 2000; ++i) junk.payload.push_back(static_cast<Byte>(rng.u32()));
	CHECK_OK((*w)->appendEvent(Event{1, 0, junk}));
	CHECK_OK((*w)->close());
	MemoryFile mf3(st3);
	auto r3 = Reader::open(mf3);
	REQUIRE_OK(r3);
	const ChunkInfo& c = r3->index().chunks[0];
	CHECK_EQ(c.h.codec, static_cast<std::uint8_t>(Codec::Stored));
	CHECK_EQ(c.h.storedSize, c.h.rawSize);
	const auto evs = allEvents(*r3);
	REQUIRE_EQ(evs.size(), 2u);
	CHECK(std::get<UnknownEvent>(evs[1].payload).payload == junk.payload);
}

// ---- unknown events / chunks -----------------------------------------------------------------------
TEST(unknown_event_types_are_skipped_safely) {
	// A "newer version" wrote events this build does not know, between ordinary events.
	auto sc = smallScript(6, 1, 50, false);
	auto events = scriptEvents(sc);
	UnknownEvent future1; future1.type = 500; future1.payload = {9, 8, 7, 6, 5};
	UnknownEvent future2; future2.type = 90; future2.payload = {};                  // a future COSMETIC type
	UnknownEvent garbled; garbled.type = evt::kObjectsDeleted; garbled.payload = {0xFF, 0xFF, 0xFF};  // known type, unreadable payload
	std::vector<Event> mixed;
	for (std::size_t i = 0; i < events.size(); ++i) {
		mixed.push_back(events[i]);
		if (i == 10) mixed.push_back(Event{events[i].t, 0, future1});
		if (i == 20) mixed.push_back(Event{events[i].t + 3, 77, future2});
		if (i == 30) mixed.push_back(Event{events[i].t, 0, garbled});
	}
	auto st = std::make_shared<MemoryFileState>();
	auto w = Writer::create(std::make_unique<MemoryFile>(st), testHeader());
	REQUIRE_OK(w);
	TimeMs lastKeyframeCheck = 0; (void)lastKeyframeCheck;
	for (const Event& e : mixed) CHECK_OK((*w)->appendEvent(e));
	CHECK_OK((*w)->close());

	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	CHECK_EQ(r->index().eventCount(), mixed.size());  // unknown events are counted like any other

	const auto withUnknown = allEvents(*r, false);
	REQUIRE_EQ(withUnknown.size(), mixed.size());
	std::size_t unknownSeen = 0;
	for (std::size_t i = 0; i < mixed.size(); ++i) {
		CHECK(exactlyEqual(mixed[i], withUnknown[i]));  // preserved byte for byte, with exact times and action ids
		if (auto* u = std::get_if<UnknownEvent>(&withUnknown[i].payload)) {
			++unknownSeen;
			CHECK_EQ(u->undecodable, u->type == evt::kObjectsDeleted);
		}
	}
	CHECK_EQ(unknownSeen, 3u);

	const auto skipped = allEvents(*r, true);
	CHECK_EQ(skipped.size(), mixed.size() - 3);
	CHECK(sameEvents(skipped, events, events.size()));  // the rest is exactly the original stream, times included

	// replaying only the known events reproduces the editor state
	ref::State state;
	for (const Event& e : skipped) state.apply(e);
	// (the script's keyframes are not in `skipped`, so compare against a replay of the script events)
	ref::State expect;
	for (const Event& e : events) expect.apply(e);
	CHECK(exactlyEqual(state.toSnapshot(), expect.toSnapshot()));
}

TEST(unknown_chunk_types_are_skipped_by_readers) {
	// header + events chunk + a chunk of a type from the future + events chunk, no footer
	const HeaderInfo h = testHeader();
	std::vector<Event> a = {{0, 0, SessionStart{}}, {10, 0, Bookmark{"x"}}, {20, 0, Bookmark{"y"}}};
	std::vector<Event> b = {{30, 0, Bookmark{"z"}}, {40, 0, SessionEnd{}}};
	const Bytes pa = encodeEvents(a), pb = encodeEvents(b);
	const Byte futurePayload[] = {1, 2, 3, 4, 5, 6, 7};
	Bytes file = encodeFileHeader(h);
	auto add = [&](const Bytes& c) { file.insert(file.end(), c.begin(), c.end()); };
	add(rawChunk(1, 0, pa, static_cast<std::uint32_t>(pa.size()), 3, 0, 0, 20, 0));
	add(rawChunk(99, 0, ByteSpan(futurePayload), 7, 1, 0, 0, 0, 0));
	add(rawChunk(1, 0, pb, static_cast<std::uint32_t>(pb.size()), 2, 0, 30, 40, 3));

	std::unique_ptr<MemoryFile> holder;
	auto r = openBytes(file, holder);
	REQUIRE_OK(r);
	CHECK(r->report().recovered);
	CHECK_EQ(r->report().discardedBytes, 0u);
	REQUIRE_EQ(r->index().chunks.size(), 3u);
	CHECK_EQ(r->index().chunks[1].h.type, 99);
	CHECK_EQ(r->index().eventCount(), 5u);
	CHECK_EQ(r->index().sessions.size(), 1u);
	CHECK_EQ(r->index().sessions[0].chunkCount, 2u);  // the unknown chunk is not attributed to the session
	const auto evs = allEvents(*r);
	REQUIRE_EQ(evs.size(), 5u);
	CHECK_EQ(std::get<Bookmark>(evs[3].payload).label, std::string("z"));
	CHECK_OK(r->verify());
	CHECK_ERR(r->readEvents(1), ErrorCode::InvalidArgument);  // asking for events from it is a usage error, not a crash
}

TEST(a_keyframe_reason_is_read_without_decoding_the_snapshot) {
	Rng rng(77);
	sim::ScriptOptions o;
	o.sessions = 3;
	o.eventsPerSession = 100;
	o.keyframeEvery = 9;
	const sim::Script sc = sim::makeScript(rng, o);
	auto st = writeScript(sc);
	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	std::set<int> reasons;
	for (const std::size_t chunk : r->keyframeChunks()) {
		auto full = r->readKeyframe(chunk);
		auto only = r->readKeyframeReason(chunk);
		REQUIRE_OK(full);
		REQUIRE_OK(only);
		CHECK_EQ(static_cast<int>(*only), static_cast<int>(full->reason));  // the same reason as the full read gives
		reasons.insert(static_cast<int>(*only));
	}
	CHECK(reasons.size() >= 4);  // session start, interval, resume, session end (and now and then an editor save)
	CHECK_ERR(r->readKeyframeReason(0), ErrorCode::InvalidArgument);       // chunk 0 holds events
	CHECK_ERR(r->readKeyframeReason(100000), ErrorCode::InvalidArgument);  // no such chunk

	// a keyframe chunk with nothing in it has no reason to read: an error, not a read past the end of the payload
	const std::vector<Event> a = {{0, 0, SessionStart{}}};
	const Bytes pa = encodeEvents(a);
	Bytes file = encodeFileHeader(testHeader());
	auto add = [&](const Bytes& c) { file.insert(file.end(), c.begin(), c.end()); };
	add(rawChunk(1, 0, pa, static_cast<std::uint32_t>(pa.size()), 1, 0, 0, 0, 0));
	add(rawChunk(2, 0, Bytes{}, 0, 0, 0, 0, 0, 1));
	std::unique_ptr<MemoryFile> holder;
	auto empty = openBytes(file, holder);
	REQUIRE_OK(empty);
	REQUIRE_EQ(empty->index().chunks.size(), 2u);
	REQUIRE(empty->index().chunks[1].is(ChunkType::Keyframe));
	CHECK_ERR(empty->readKeyframeReason(1), ErrorCode::Corrupt);
	CHECK(!empty->readKeyframe(1));
}

TEST(unsupported_codec_is_an_explicit_error) {
	const Byte x[] = {1, 2, 3};
	CHECK_ERR(decompressPayload(9, ByteSpan(x), 3), ErrorCode::UnsupportedCodec);
	CHECK_ERR(decompressPayload(static_cast<std::uint8_t>(Codec::Stored), ByteSpan(x), 4), ErrorCode::Corrupt);
	CHECK_ERR(decompressPayload(0, ByteSpan(x), static_cast<std::uint32_t>(kMaxChunkRawSize) + 1), ErrorCode::LimitExceeded);

	// During crash recovery an events chunk this build cannot decode ends the valid data (it cannot be indexed).
	std::vector<Event> a = {{0, 0, SessionStart{}}, {10, 0, Bookmark{"x"}}};
	std::vector<Event> b = {{20, 0, Bookmark{"y"}}};
	const Bytes pa = encodeEvents(a), pb = encodeEvents(b);
	Bytes file = encodeFileHeader(testHeader());
	auto add = [&](const Bytes& c) { file.insert(file.end(), c.begin(), c.end()); };
	add(rawChunk(1, 0, pa, static_cast<std::uint32_t>(pa.size()), 2, 0, 0, 10, 0));
	const std::size_t goodEnd = file.size();
	add(rawChunk(1, 9, pb, static_cast<std::uint32_t>(pb.size()), 1, 0, 20, 20, 2));
	std::unique_ptr<MemoryFile> holder;
	auto r = openBytes(file, holder);
	REQUIRE_OK(r);
	CHECK_EQ(r->index().chunks.size(), 1u);
	CHECK_EQ(r->report().validEnd, goodEnd);
	CHECK_EQ(r->report().discardedBytes, file.size() - goodEnd);
}

// ---- appending -----------------------------------------------------------------------------------------
TEST(append_continues_a_closed_file_with_a_new_session) {
	const auto a = smallScript(10, 1, 70, false);
	const auto b = smallScript(11, 1, 70, false);
	auto st = writeScript(a);
	const std::size_t sizeA = st->data.size();

	OpenReport rep;
	auto w = Writer::openForAppend(std::make_unique<MemoryFile>(st), {}, &rep);
	REQUIRE_OK(w);
	CHECK(rep.usedFooter);
	CHECK(!rep.recovered);
	CHECK(st->data.size() < sizeA);  // the old index + footer were dropped
	CHECK_EQ(st->data.size(), rep.validEnd);
	CHECK_ERR((*w)->appendEvent(Event{0, 0, Bookmark{}}), ErrorCode::InvalidState);  // the next event must be a SessionStart
	playScript(**w, b);
	CHECK_OK((*w)->close());

	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	CHECK(r->report().usedFooter);
	CHECK_EQ(r->index().sessions.size(), 2u);
	std::vector<Event> want = scriptEvents(a);
	for (auto& e : scriptEvents(b)) want.push_back(e);
	const auto got = allEvents(*r);
	REQUIRE_EQ(got.size(), want.size());
	CHECK(sameEvents(got, want, want.size()));
	CHECK_OK(r->verify());

	// event ordinals continue across the append
	const std::uint64_t eventsA = a.eventCount;
	for (auto& c : r->index().chunks) {
		if (c.h.session == 1 && c.is(ChunkType::Events)) { CHECK(c.h.firstSeq >= eventsA); break; }
	}
	// the first chunk of the new session is a SessionStart
	for (std::size_t i = 0; i < r->index().chunks.size(); ++i) {
		if (r->index().chunks[i].h.session == 1 && r->index().chunks[i].is(ChunkType::Events)) {
			auto evs = r->readEvents(i);
			REQUIRE_OK(evs);
			CHECK(std::holds_alternative<SessionStart>(evs->front().payload));
			break;
		}
	}
	// appending is repeatable
	auto w2 = Writer::openForAppend(std::make_unique<MemoryFile>(st));
	REQUIRE_OK(w2);
	playScript(**w2, smallScript(12, 1, 20, false));
	CHECK_OK((*w2)->close());
	MemoryFile mf2(st);
	auto r2 = Reader::open(mf2);
	REQUIRE_OK(r2);
	CHECK_EQ(r2->index().sessions.size(), 3u);
	CHECK_OK(r2->verify());
}

TEST(append_after_an_unclean_stop_recovers_then_continues) {
	const auto a = smallScript(20, 1, 70, false);
	const auto b = smallScript(21, 1, 50, false);
	for (int variant = 0; variant < 2; ++variant) {
		auto st = writeScript(a, {}, /*close=*/false);  // flushed, never closed: what a crash leaves behind
		const std::size_t cleanSize = st->data.size();
		const bool torn = variant == 1;
		if (torn) {  // plus a half-written chunk at the end
			ChunkHeader h; h.type = 1; h.storedSize = 5000; h.rawSize = 5000; h.count = 3;
			const Bytes hb = encodeChunkHeader(h);
			st->data.insert(st->data.end(), hb.begin(), hb.end());
			st->data.insert(st->data.end(), 100, Byte{0x5A});
		}
		OpenReport rep;
		auto w = Writer::openForAppend(std::make_unique<MemoryFile>(st), {}, &rep);
		REQUIRE_OK(w);
		CHECK(rep.recovered);
		CHECK(!rep.usedFooter);
		CHECK_EQ(rep.validEnd, cleanSize);
		CHECK_EQ(rep.discardedBytes, torn ? kChunkHeaderSize + 100 : 0u);
		CHECK_EQ(st->data.size(), cleanSize);  // openForAppend dropped the torn tail from the file
		playScript(**w, b);
		CHECK_OK((*w)->close());

		MemoryFile mf(st);
		auto r = Reader::open(mf);
		REQUIRE_OK(r);
		CHECK(r->report().usedFooter);
		CHECK_EQ(r->index().sessions.size(), 2u);
		CHECK(!r->index().sessions[0].hasEnd == false);  // session 0 ended normally in this script
		std::vector<Event> want = scriptEvents(a);
		for (auto& e : scriptEvents(b)) want.push_back(e);
		const auto got = allEvents(*r);
		REQUIRE_EQ(got.size(), want.size());
		CHECK(sameEvents(got, want, want.size()));
		CHECK_OK(r->verify());
	}
}

TEST(a_session_cut_short_by_a_crash_is_visible_in_the_index) {
	// session 0 never writes SessionEnd (the game crashed); session 1 starts afterwards
	auto st = std::make_shared<MemoryFileState>();
	auto w = Writer::create(std::make_unique<MemoryFile>(st), testHeader());
	REQUIRE_OK(w);
	CHECK_OK((*w)->appendEvent(Event{0, 0, SessionStart{}}));
	CHECK_OK((*w)->appendEvent(Event{500, 0, Bookmark{"last words"}}));
	CHECK_OK((*w)->flush());
	w->reset();  // dropped without close()
	auto w2 = Writer::openForAppend(std::make_unique<MemoryFile>(st));
	REQUIRE_OK(w2);
	CHECK_OK((*w2)->appendEvent(Event{0, 0, SessionStart{}}));
	CHECK_OK((*w2)->appendEvent(Event{10, 0, SessionEnd{5, SessionEndReason::ExitedWithoutSaving}}));
	CHECK_OK((*w2)->close());
	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	REQUIRE_EQ(r->index().sessions.size(), 2u);
	CHECK(r->index().sessions[0].hasStart);
	CHECK(!r->index().sessions[0].hasEnd);
	CHECK_EQ(r->index().sessions[0].durationMs, 500u);
	CHECK(r->index().sessions[1].hasEnd);
	CHECK_EQ(r->index().sessions[1].endReason, static_cast<std::uint32_t>(SessionEndReason::ExitedWithoutSaving));
}

TEST(empty_recordings_are_valid) {
	{
		auto st = std::make_shared<MemoryFileState>();
		auto w = Writer::create(std::make_unique<MemoryFile>(st), testHeader());
		REQUIRE_OK(w);
		CHECK_OK((*w)->close());
		MemoryFile mf(st);
		auto r = Reader::open(mf);
		REQUIRE_OK(r);
		CHECK(r->report().usedFooter);
		CHECK(r->index().chunks.empty());
		CHECK(allEvents(*r).empty());
		CHECK_OK(r->verify());
		CHECK(!r->findKeyframe(0, 0).has_value());
		// ... and it can be continued
		auto w2 = Writer::openForAppend(std::make_unique<MemoryFile>(st));
		REQUIRE_OK(w2);
		CHECK_OK((*w2)->appendEvent(Event{0, 0, SessionStart{}}));
		CHECK_OK((*w2)->close());
	}
	{  // header only, never closed
		auto st = std::make_shared<MemoryFileState>();
		auto w = Writer::create(std::make_unique<MemoryFile>(st), testHeader());
		REQUIRE_OK(w);
		MemoryFile mf(st);
		auto r = Reader::open(mf);
		REQUIRE_OK(r);
		CHECK(r->report().recovered);
		CHECK(r->index().chunks.empty());
		CHECK_EQ(r->report().discardedBytes, 0u);
	}
}

TEST(not_a_gdtl_file_is_rejected_cleanly) {
	{ MemoryFile mf; auto r = Reader::open(mf); CHECK_ERR(r, ErrorCode::Truncated); }
	{ MemoryFile mf(Bytes(10, 0)); auto r = Reader::open(mf); CHECK_ERR(r, ErrorCode::Truncated); }
	{ MemoryFile mf(Bytes(500, 0x41)); auto r = Reader::open(mf); CHECK_ERR(r, ErrorCode::NotAGdtl); }
	{  // a header that claims to be bigger than the file
		Bytes b = encodeFileHeader(testHeader());
		b.resize(b.size() - 3);
		MemoryFile mf(b);
		auto r = Reader::open(mf);
		CHECK_ERR(r, ErrorCode::Truncated);
	}
}

// ---- metadata ------------------------------------------------------------------------------------------
TEST(meta_chunks_override_header_tags_without_touching_sessions) {
	HeaderInfo h = testHeader();
	auto st = std::make_shared<MemoryFileState>();
	auto w = Writer::create(std::make_unique<MemoryFile>(st), h);
	REQUIRE_OK(w);
	CHECK_OK((*w)->appendEvent(Event{0, 0, SessionStart{}}));
	CHECK_OK((*w)->appendEvent(Event{5, 0, Bookmark{"a"}}));
	Fingerprint fp{};
	for (std::size_t i = 0; i < fp.size(); ++i) fp[i] = static_cast<Byte>(200 + i);
	MetaTags m1;
	m1.setString(meta_tag::kLevelName, "Renamed Level");
	m1.setString(meta_tag::kDisplayName, "My timelapse");
	m1.setBytes(meta_tag::kFingerprint, ByteSpan(fp));
	m1.setU64(5000, 42);  // an unknown tag is preserved
	CHECK_OK((*w)->appendMeta(m1));
	CHECK_OK((*w)->appendEvent(Event{9, 0, Bookmark{"b"}}));
	MetaTags m2;
	m2.setString(meta_tag::kLevelName, "Renamed Again");
	CHECK_OK((*w)->appendMeta(m2));
	CHECK_OK((*w)->close());

	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	CHECK_EQ(r->tags().getString(meta_tag::kLevelName).value_or(""), std::string("Renamed Again"));  // latest wins
	CHECK_EQ(r->tags().getString(meta_tag::kDisplayName).value_or(""), std::string("My timelapse"));
	CHECK_EQ(r->tags().getString(meta_tag::kModVersion).value_or(""), std::string("0.1.0-test"));    // header tag kept
	CHECK_EQ(r->tags().getU64(5000).value_or(0), 42u);
	CHECK(r->fingerprint() == fp);
	CHECK(r->header().fingerprint == h.fingerprint);  // the header itself is never rewritten
	CHECK_EQ(r->header().tags.getString(meta_tag::kLevelName).value_or(""), std::string("Test Level 1"));
	CHECK_EQ(r->index().sessions.size(), 1u);
	CHECK_EQ(r->index().sessions[0].chunkCount, 2u);  // Meta chunks are not counted as session chunks
	CHECK_EQ(r->index().eventCount(), 3u);

	// the same answer through the rebuild path, and after appending another session
	ReaderOptions force; force.forceRebuild = true;
	MemoryFile mf2(st);
	auto r2 = Reader::open(mf2, force);
	REQUIRE_OK(r2);
	CHECK(r2->tags() == r->tags());
	auto w2 = Writer::openForAppend(std::make_unique<MemoryFile>(st));
	REQUIRE_OK(w2);
	CHECK_OK((*w2)->appendEvent(Event{0, 0, SessionStart{}}));
	CHECK_OK((*w2)->close());
	MemoryFile mf3(st);
	auto r3 = Reader::open(mf3);
	REQUIRE_OK(r3);
	CHECK(r3->tags() == r->tags());
	CHECK_EQ(r3->index().sessions.size(), 2u);
}

// ---- seeking helper ---------------------------------------------------------------------------------------
TEST(find_keyframe_returns_the_last_keyframe_at_or_before_a_time) {
	const auto sc = smallScript(30, 3, 90, false);
	auto st = writeScript(sc);
	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	struct K { std::uint32_t session; TimeMs t; std::size_t chunk; };
	std::vector<K> ks;
	for (auto ci : r->keyframeChunks()) ks.push_back(K{r->index().chunks[ci].h.session, r->index().chunks[ci].h.tStart, ci});
	Rng rng(5);
	for (int i = 0; i < 2000; ++i) {
		const std::uint32_t session = static_cast<std::uint32_t>(rng.below(4));  // session 3 does not exist: still well defined
		const TimeMs t = rng.below(400000);
		std::optional<std::size_t> want;
		for (const K& k : ks) if (std::pair{k.session, k.t} <= std::pair{session, t}) want = k.chunk;
		CHECK(r->findKeyframe(session, t) == want);
	}
	CHECK(r->findKeyframe(0, 0).has_value());  // keyframe 0 of session 0 sits at t = 0
}

// ---- failures --------------------------------------------------------------------------------------------
TEST(a_write_failure_is_sticky_and_leaves_a_recoverable_file) {
	const auto sc = smallScript(40, 1, 200, false);
	const auto events = scriptEvents(sc);
	WriterOptions opt; opt.maxEventsPerChunk = 10;
	auto st = std::make_shared<MemoryFileState>();
	auto w = Writer::create(std::make_unique<MemoryFile>(st), testHeader(), opt);
	REQUIRE_OK(w);
	st->writeBudget = 1500;  // the disk "fills up" part-way through some chunk

	std::optional<Error> first;
	std::size_t played = 0;
	for (const sim::Step& s : sc.steps) {
		auto res = s.isKeyframe ? (*w)->appendKeyframe(s.t, s.reason, s.snapshot) : (*w)->appendEvent(s.event);
		if (!res) { first = res.error(); break; }
		if (!s.isKeyframe) ++played;
	}
	REQUIRE(first.has_value());
	CHECK_EQ(first->code, ErrorCode::Io);
	// every later call reports the same failure instead of writing more
	auto again = (*w)->appendEvent(Event{999999, 0, Bookmark{}});
	CHECK_ERR(again, ErrorCode::Io);
	CHECK(again.error().message == first->message);
	CHECK_ERR((*w)->flush(), ErrorCode::Io);
	CHECK_ERR((*w)->close(), ErrorCode::Io);

	// the file is recoverable: a torn tail is dropped, everything before it is intact
	st->writeBudget.reset();
	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	CHECK(r->report().recovered);
	CHECK(r->report().discardedBytes > 0);
	const auto got = allEvents(*r);
	CHECK(got.size() <= played);
	CHECK(sameEvents(got, events, got.size()));
	CHECK_OK(r->verify());
}

// ---- real files ------------------------------------------------------------------------------------------
TEST(real_files_roundtrip_append_and_recover) {
	TempDir dir;
	const auto path = dir.path / "recording.gdtl";
	const auto a = smallScript(50, 1, 80, false);
	const auto b = smallScript(51, 1, 40, false);
	{
		auto f = StdFile::open(path, StdFile::Mode::CreateTruncate);
		REQUIRE_OK(f);
		auto w = Writer::create(std::move(*f), testHeader());
		REQUIRE_OK(w);
		playScript(**w, a);
		CHECK_OK((*w)->close());
	}
	{
		auto f = StdFile::open(path, StdFile::Mode::ReadOnly);
		REQUIRE_OK(f);
		auto r = Reader::open(**f);
		REQUIRE_OK(r);
		CHECK(r->report().usedFooter);
		CHECK(sameEvents(allEvents(*r), scriptEvents(a), a.eventCount));
		CHECK_OK(r->verify());
		CHECK_ERR((*f)->writeAt(0, asBytes("x")), ErrorCode::InvalidState);
	}
	{
		auto f = StdFile::open(path, StdFile::Mode::ReadWrite);
		REQUIRE_OK(f);
		auto w = Writer::openForAppend(std::move(*f));
		REQUIRE_OK(w);
		playScript(**w, b);
		CHECK_OK((*w)->flush());
		// no close(): leave it as a crash would
	}
	const auto sizeAfter = std::filesystem::file_size(path);
	std::filesystem::resize_file(path, sizeAfter - 9);  // tear the last chunk on the real disk
	{
		auto f = StdFile::open(path, StdFile::Mode::ReadOnly);
		REQUIRE_OK(f);
		auto r = Reader::open(**f);
		REQUIRE_OK(r);
		CHECK(r->report().recovered);
		CHECK_EQ(r->index().sessions.size(), 2u);
		std::vector<Event> want = scriptEvents(a);
		for (auto& e : scriptEvents(b)) want.push_back(e);
		const auto got = allEvents(*r);
		CHECK(got.size() < want.size());
		CHECK(sameEvents(got, want, got.size()));
		CHECK_OK(r->verify());
	}
	{
		auto f = StdFile::open(dir.path / "missing.gdtl", StdFile::Mode::ReadOnly);
		CHECK_ERR(f, ErrorCode::Io);
	}
}

// ---- limits and small API behaviours -----------------------------------------------------------------------
TEST(oversized_events_are_refused_and_the_writer_stays_healthy) {
	auto st = std::make_shared<MemoryFileState>();
	auto w = Writer::create(std::make_unique<MemoryFile>(st), testHeader());
	REQUIRE_OK(w);
	CHECK_OK((*w)->appendEvent(Event{0, 0, SessionStart{}}));
	UnknownEvent big; big.type = 400; big.payload.assign(kMaxChunkRawSize, Byte{1});
	CHECK_ERR((*w)->appendEvent(Event{1, 0, big}), ErrorCode::LimitExceeded);
	CHECK_OK((*w)->appendEvent(Event{2, 0, Bookmark{"still fine"}}));
	CHECK_OK((*w)->close());
	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	CHECK_EQ(allEvents(*r).size(), 2u);

	// the reader's own size limit is configurable and enforced on every path: a chunk above it is
	// treated like damage, so the footer is not trusted and the scan ends before the first such chunk
	const Bytes good = [&] { auto s = writeScript(smallScript(60, 1, 80, false)); return s->data; }();
	MemoryFile m1(good);
	auto full = Reader::open(m1);
	REQUIRE_OK(full);
	CHECK(full->report().usedFooter);
	ReaderOptions tiny; tiny.maxChunkRawSize = 100;
	MemoryFile m2(good);
	auto limited = Reader::open(m2, tiny);
	REQUIRE_OK(limited);
	CHECK(limited->report().recovered);
	CHECK(limited->index().chunks.size() < full->index().chunks.size());
	for (const ChunkInfo& c : limited->index().chunks) CHECK(c.h.rawSize <= 100);
}

TEST(recovery_stops_at_a_session_ordinal_that_skips_ahead) {
	std::vector<Event> a = {{0, 0, SessionStart{}}, {10, 0, Bookmark{"x"}}};
	std::vector<Event> b = {{0, 0, SessionStart{}}, {10, 0, Bookmark{"y"}}};
	const Bytes pa = encodeEvents(a), pb = encodeEvents(b);
	Bytes file = encodeFileHeader(testHeader());
	auto add = [&](const Bytes& c) { file.insert(file.end(), c.begin(), c.end()); };
	add(rawChunk(1, 0, pa, static_cast<std::uint32_t>(pa.size()), 2, 0, 0, 10, 0));
	const std::size_t goodEnd = file.size();
	add(rawChunk(1, 0, pb, static_cast<std::uint32_t>(pb.size()), 2, 5, 0, 10, 2));  // session 5 right after session 0
	std::unique_ptr<MemoryFile> holder;
	auto r = openBytes(file, holder);
	REQUIRE_OK(r);
	CHECK_EQ(r->index().chunks.size(), 1u);
	CHECK_EQ(r->index().sessions.size(), 1u);
	CHECK_EQ(r->report().validEnd, goodEnd);
}

TEST(for_each_event_can_stop_early_and_ranges_are_clamped) {
	const auto sc = smallScript(61, 1, 80, false);
	WriterOptions opt; opt.maxEventsPerChunk = 10;
	auto st = writeScript(sc, opt);
	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	std::size_t seen = 0;
	CHECK_OK(r->forEachEvent(0, 1000000, [&](const Event&, std::uint32_t) { return ++seen < 25; }));
	CHECK_EQ(seen, 25u);
	seen = 0;
	CHECK_OK(r->forEachEvent(5, 3, [&](const Event&, std::uint32_t) { ++seen; return true; }));  // empty range
	CHECK_EQ(seen, 0u);
	CHECK_ERR(r->readEvents(100000), ErrorCode::InvalidArgument);
	CHECK_ERR(r->readKeyframe(0), ErrorCode::InvalidArgument);  // chunk 0 is an events chunk
	CHECK_ERR(r->readChunkPayload(100000), ErrorCode::InvalidArgument);
}

TEST(create_replaces_whatever_the_file_held) {
	auto st = std::make_shared<MemoryFileState>();
	st->data.assign(5000, Byte{0xEE});  // old content that must not leak into the new recording
	auto w = Writer::create(std::make_unique<MemoryFile>(st), testHeader());
	REQUIRE_OK(w);
	CHECK_OK((*w)->appendEvent(Event{0, 0, SessionStart{}}));
	CHECK_OK((*w)->close());
	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	CHECK(r->report().usedFooter);
	CHECK(st->data.size() < 1000);
	CHECK_EQ(allEvents(*r).size(), 1u);
}

TEST(a_reader_can_own_its_file_and_outlive_the_scope_that_opened_it) {
	const auto sc = smallScript(62, 1, 60, false);
	auto st = writeScript(sc);
	auto make = [&]() -> Result<Reader> { return Reader::open(std::make_unique<MemoryFile>(st)); };  // the MemoryFile is not a local here
	auto r = make();
	REQUIRE_OK(r);
	Reader moved = std::move(*r);  // moving the Reader must keep the owned file valid
	CHECK(moved.report().usedFooter);
	CHECK(sameEvents(allEvents(moved), scriptEvents(sc), sc.eventCount));
	CHECK_OK(moved.verify());
	CHECK_ERR(Reader::open(std::unique_ptr<IFile>()), ErrorCode::InvalidArgument);
	CHECK(!Reader::open(std::make_unique<MemoryFile>(Bytes(100, 7))));  // errors still propagate
}
