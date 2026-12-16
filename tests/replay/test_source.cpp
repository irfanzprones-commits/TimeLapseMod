// Phase 4 tests: reading a session of a file on demand (src/core/replay/source.*: FileSession, openFileSessions).
#include "scaffold.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace ltl::replay;

TEST(a_file_session_gives_back_exactly_the_events_of_the_script) {
	for (std::uint64_t seed = 1; seed <= 12; ++seed) {
		const std::size_t chunk = seed % 3 == 0 ? 7 : seed % 3 == 1 ? 64 : 4096;
		rp::Recorded rec = rp::record(rp::scriptOf(seed, 3, 130, 20, seed % 2 == 0, seed % 4 == 0), [&] {
			WriterOptions w;
			w.maxEventsPerChunk = chunk;
			return w;
		}(), seed % 5 != 0);
		const auto expect = rp::sessionsOf(rec.script);
		auto sessions = openFileSessions(rec.reader);
		REQUIRE_OK(sessions);
		REQUIRE_EQ(sessions->size(), expect.size());
		Rng r(seed);
		for (std::size_t s = 0; s < expect.size(); ++s) {
			ISessionData& fs = *(*sessions)[s];
			CHECK_EQ(fs.header().ordinal, s);
			CHECK_EQ(fs.eventCount(), expect[s].events.size());
			CHECK_EQ(fs.complete(), expect[s].ended);
			CHECK_EQ(fs.keyframeCount(), expect[s].keyframes.size());
			// all of it, then random ranges
			std::vector<Event> all;
			REQUIRE_OK(fs.readEvents(0, UINT64_MAX, all));
			REQUIRE_EQ(all.size(), expect[s].events.size());
			for (std::size_t i = 0; i < all.size(); ++i) CHECK(exactlyEqual(all[i], expect[s].events[i]));
			for (int k = 0; k < 60; ++k) {
				const std::uint64_t first = r.below(expect[s].events.size() + 3);
				const std::uint64_t count = r.below(40);
				std::vector<Event> part;
				REQUIRE_OK(fs.readEvents(first, count, part));
				const std::uint64_t avail = first < expect[s].events.size() ? expect[s].events.size() - first : 0;
				REQUIRE_EQ(part.size(), (std::min)(count, avail));
				for (std::size_t i = 0; i < part.size(); ++i) CHECK(exactlyEqual(part[i], expect[s].events[first + i]));
			}
		}
	}
}

TEST(a_file_session_describes_and_loads_its_keyframes) {
	rp::Recorded rec = rp::record(rp::scriptOf(21, 3, 150, 25, true));
	const auto expect = rp::sessionsOf(rec.script);
	auto sessions = openFileSessions(rec.reader);
	REQUIRE_OK(sessions);
	for (std::size_t s = 0; s < expect.size(); ++s) {
		ISessionData& fs = *(*sessions)[s];
		REQUIRE_EQ(fs.keyframeCount(), expect[s].keyframes.size());
		for (std::size_t i = 0; i < fs.keyframeCount(); ++i) {
			const KeyframeInfo k = fs.keyframe(i);
			CHECK_EQ(k.t, expect[s].keyframes[i].t);
			CHECK_EQ(k.eventIndex, expect[s].keyframes[i].eventIndex);
			if (i > 0) CHECK(k.eventIndex >= fs.keyframe(i - 1).eventIndex);  // sorted
			if (i == 0) {
				CHECK(k.reasonKnown);  // the first one says whether the session has a start keyframe
				CHECK(k.reason == KeyframeReason::SessionStart);
			}
			auto snap = fs.loadKeyframe(i);
			REQUIRE_OK(snap);
			CHECK_EQ(rp::stateDiff(State::fromSnapshot(**snap), ref::State::fromSnapshot(*expect[s].keyframes[i].snapshot)), "");
		}
	}
}

TEST(a_file_session_cut_at_a_limit_is_a_session_that_is_still_going) {
	rp::Recorded rec = rp::record(rp::scriptOf(22, 2, 200, 30, false));
	const auto expect = rp::sessionsOf(rec.script);
	for (const std::uint64_t limit : {1ull, 2ull, 57ull, 120ull, 199ull}) {
		auto cut = FileSession::open(rec.reader, 1, limit);
		REQUIRE_OK(cut);
		FileSession& fs = **cut;
		CHECK_EQ(fs.eventCount(), limit);
		CHECK(!fs.complete());  // the end of the session is not part of what was cut
		std::vector<Event> all;
		REQUIRE_OK(fs.readEvents(0, UINT64_MAX, all));
		REQUIRE_EQ(all.size(), limit);
		for (std::size_t i = 0; i < all.size(); ++i) CHECK(exactlyEqual(all[i], expect[1].events[i]));
		std::vector<Event> none;
		REQUIRE_OK(fs.readEvents(limit, 10, none));
		CHECK(none.empty());
		// only keyframes that describe events inside the cut
		std::size_t expectKeyframes = 0;
		for (const auto& k : expect[1].keyframes)
			if (k.eventIndex <= limit) ++expectKeyframes;
		CHECK_EQ(fs.keyframeCount(), expectKeyframes);
		for (std::size_t i = 0; i < fs.keyframeCount(); ++i) CHECK(fs.keyframe(i).eventIndex <= limit);
		// the duration is what the cut part shows, never more than the whole
		CHECK(fs.duration() <= (*openFileSessions(rec.reader))[1]->duration());
	}
	// a limit beyond the end changes nothing
	auto whole = FileSession::open(rec.reader, 1, 1'000'000);
	REQUIRE_OK(whole);
	CHECK_EQ((*whole)->eventCount(), expect[1].events.size());
	CHECK((*whole)->complete());
	// a limit of zero is an empty session
	auto none = FileSession::open(rec.reader, 1, 0);
	REQUIRE_OK(none);
	CHECK_EQ((*none)->eventCount(), 0);
	CHECK(!(*none)->complete());
}

TEST(opening_a_session_that_is_not_in_the_file_is_an_error) {
	rp::Recorded rec = rp::record(rp::scriptOf(23, 2, 50, 20, false));
	CHECK(!FileSession::open(rec.reader, 2));
	CHECK(!FileSession::open(rec.reader, 99));
	CHECK(!FileSession::open(nullptr, 0));
}

TEST(a_file_cut_off_by_a_crash_has_a_last_session_that_is_not_complete) {
	const sim::Script base = rp::scriptOf(24, 2, 80, 20, false);
	rp::Recorded rec = rp::record(rp::truncated(base, base.steps.size() - 5), {}, false);
	auto sessions = openFileSessions(rec.reader);
	REQUIRE_OK(sessions);
	REQUIRE_EQ(sessions->size(), 2);
	CHECK((*sessions)[0]->complete());
	CHECK(!(*sessions)[1]->complete());
}

TEST(a_damaged_chunk_is_an_error_for_that_range_only) {
	rp::Recorded rec = rp::record(rp::scriptOf(25, 2, 200, 30, false), [] {
		WriterOptions w;
		w.maxEventsPerChunk = 16;
		return w;
	}());
	const auto expect = rp::sessionsOf(rec.script);
	auto sessions = openFileSessions(rec.reader);
	REQUIRE_OK(sessions);
	ISessionData& s1 = *(*sessions)[1];
	// damage one event chunk and one keyframe chunk of session 1, after the reader has read the index
	std::size_t eventChunk = SIZE_MAX, keyframeChunk = SIZE_MAX;
	std::uint64_t eventsBefore = 0;
	std::uint64_t seen = 0;
	for (std::size_t i = 0; i < rec.reader->index().chunks.size(); ++i) {
		const ChunkInfo& c = rec.reader->index().chunks[i];
		if (c.h.session != 1) continue;
		if (c.is(ChunkType::Events)) {
			if (eventChunk == SIZE_MAX && seen >= 48) {
				eventChunk = i;
				eventsBefore = seen;
			}
			seen += c.h.count;
		} else if (c.is(ChunkType::Keyframe) && keyframeChunk == SIZE_MAX && c.h.firstSeq >= 100) {
			keyframeChunk = i;
		}
	}
	REQUIRE(eventChunk != SIZE_MAX);
	REQUIRE(keyframeChunk != SIZE_MAX);
	const auto flip = [&](std::size_t chunk) {
		const ChunkInfo& c = rec.reader->index().chunks[chunk];
		rec.file->data[static_cast<std::size_t>(c.offset) + kChunkHeaderSize + 2] ^= 0x5A;
	};
	flip(eventChunk);
	flip(keyframeChunk);
	std::vector<Event> out;
	// the damaged chunk
	CHECK(!s1.readEvents(eventsBefore, 1, out));
	// before and after it are fine
	out.clear();
	CHECK_OK(s1.readEvents(0, 16, out));
	CHECK_EQ(out.size(), 16);
	out.clear();
	CHECK_OK(s1.readEvents(eventsBefore + 16 + 16, 10, out));
	CHECK_EQ(out.size(), 10);
	// the damaged keyframe cannot be loaded, the others can
	int bad = 0, good = 0;
	for (std::size_t i = 0; i < s1.keyframeCount(); ++i) (s1.loadKeyframe(i) ? good : bad)++;
	CHECK_EQ(bad, 1);
	CHECK(good > 2);
}

TEST(reading_a_chunk_again_gives_the_same_events_whatever_the_cache_did) {
	rp::Recorded rec = rp::record(rp::scriptOf(26, 1, 400, 50, false), [] {
		WriterOptions w;
		w.maxEventsPerChunk = 8;
		return w;
	}());
	const auto expect = rp::sessionsOf(rec.script);
	auto sessions = openFileSessions(rec.reader);
	REQUIRE_OK(sessions);
	ISessionData& fs = *(*sessions)[0];
	Rng r(3);
	// jump around over many more chunks than the cache keeps: results never depend on what is cached
	for (int i = 0; i < 2000; ++i) {
		const std::uint64_t first = r.below(expect[0].events.size());
		std::vector<Event> out;
		REQUIRE_OK(fs.readEvents(first, 1 + r.below(12), out));
		for (std::size_t k = 0; k < out.size(); ++k) CHECK(exactlyEqual(out[k], expect[0].events[first + k]));
	}
}

TEST(opening_a_session_reads_only_the_reason_of_its_first_keyframe) {
	// A recording whose start keyframe has a good reason byte and a snapshot that makes no sense (the chunk itself is intact,
	// so its checksum holds). Opening the session and building the timeline must not decode the snapshot: that would make
	// every open of a recording of a big level pay for a restore. The damage shows when the keyframe is needed.
	const Bytes pa = fu::encodeEvents({{0, 0, SessionStart{}}});
	const Bytes pb = fu::encodeEvents({{50, 0, Bookmark{"a"}}});
	const Bytes nonsense = {static_cast<Byte>(KeyframeReason::SessionStart), 0xFF, 0xFF, 0xFF};
	Bytes file = encodeFileHeader(fu::testHeader());
	auto add = [&](const Bytes& c) { file.insert(file.end(), c.begin(), c.end()); };
	add(fu::rawChunk(1, 0, ByteSpan(pa), static_cast<std::uint32_t>(pa.size()), 1, 0, 0, 0, 0));
	add(fu::rawChunk(2, 0, ByteSpan(nonsense), static_cast<std::uint32_t>(nonsense.size()), 0, 0, 0, 0, 1));
	add(fu::rawChunk(1, 0, ByteSpan(pb), static_cast<std::uint32_t>(pb.size()), 1, 0, 50, 50, 1));
	auto st = std::make_shared<MemoryFileState>();
	st->data = file;
	const auto reader = rp::readerOf(st);
	REQUIRE_EQ(reader->index().sessions.size(), 1u);
	auto fs = FileSession::open(reader, 0);
	REQUIRE_OK(fs);
	REQUIRE_EQ((*fs)->keyframeCount(), 1u);
	CHECK((*fs)->keyframe(0).reasonKnown);
	CHECK(static_cast<int>((*fs)->keyframe(0).reason) == static_cast<int>(KeyframeReason::SessionStart));
	CHECK(!(*fs)->loadKeyframe(0));  // found when it is needed
	// the replay needs the level at time 0, so that is where the damage is reported: as an error to show (the sessions and
	// the timeline above were built without it), not as a crash and not as a level made of nothing
	CHECK_ERR(ReplayEngine::createFromFile(reader), ErrorCode::Corrupt);
}

TEST(a_recording_with_no_session_has_no_file_sessions) {
	auto st = std::make_shared<MemoryFileState>();
	auto w = Writer::create(std::make_unique<MemoryFile>(st), fu::testHeader());
	REQUIRE_OK(w);
	REQUIRE_OK((*w)->close());
	auto sessions = openFileSessions(rp::readerOf(st));
	REQUIRE_OK(sessions);
	CHECK(sessions->empty());
}
