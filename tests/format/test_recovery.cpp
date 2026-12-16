#include "file_util.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace fu;

namespace {

struct Pristine {
	sim::Script script;
	std::shared_ptr<MemoryFileState> file;
	Index index;                  // from the intact file
	std::vector<Event> events;    // every event, in order
	std::uint32_t headerSize = 0;
};

Pristine makePristine(std::uint64_t seed, std::uint32_t sessions, std::uint32_t events, std::size_t perChunk, bool cosmetic = false) {
	Pristine p;
	p.script = smallScript(seed, sessions, events, cosmetic);
	WriterOptions opt; opt.maxEventsPerChunk = perChunk;
	p.file = writeScript(p.script, opt);
	MemoryFile mf(p.file);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	REQUIRE(r->report().usedFooter);
	p.index = r->index();
	p.events = allEvents(*r);
	p.headerSize = r->headerSize();
	return p;
}

// What a reader must report for a file cut at `len` bytes (a prefix of the pristine file).
void checkPrefix(const Pristine& p, std::size_t len) {
	Bytes prefix(p.file->data.begin(), p.file->data.begin() + static_cast<std::ptrdiff_t>(len));
	std::unique_ptr<MemoryFile> holder;
	auto r = openBytes(prefix, holder);
	if (len < p.headerSize) {
		CHECK_ERR(r, ErrorCode::Truncated);
		return;
	}
	REQUIRE_OK(r);

	std::size_t expectChunks = 0;
	std::uint64_t expectEvents = 0;
	std::uint64_t expectEnd = p.headerSize;
	for (const ChunkInfo& c : p.index.chunks) {
		if (c.endOffset() > len) break;
		++expectChunks;
		expectEnd = c.endOffset();
		if (c.is(ChunkType::Events)) expectEvents += c.h.count;
	}
	const bool whole = len == p.file->data.size();
	CHECK_EQ(r->report().usedFooter, whole);
	CHECK_EQ(r->report().recovered, !whole);
	REQUIRE_EQ(r->index().chunks.size(), expectChunks);
	CHECK_EQ(r->report().validEnd, expectEnd);
	if (!whole) CHECK_EQ(r->report().discardedBytes, len - expectEnd);
	for (std::size_t i = 0; i < expectChunks; ++i) CHECK(r->index().chunks[i] == p.index.chunks[i]);

	const auto evs = allEvents(*r);
	REQUIRE_EQ(evs.size(), expectEvents);
	CHECK(sameEvents(evs, p.events, evs.size()));
	CHECK_OK(r->verify());
}

void checkSameIndex(const Reader& a, const Reader& b) {
	CHECK(a.index() == b.index());
	CHECK(a.tags() == b.tags());
	CHECK_EQ(a.report().validEnd, b.report().validEnd);
}

} // namespace

TEST(truncating_at_every_byte_offset_recovers_the_last_complete_chunk) {
	const Pristine p = makePristine(100, 2, 24, 5);
	const std::size_t size = p.file->data.size();
	CHECK(size > 2000);
	CHECK(p.index.chunks.size() > 15);
	for (std::size_t len = 0; len <= size; ++len) checkPrefix(p, len);
}

TEST(truncating_a_larger_recording_at_chunk_boundaries_and_random_offsets) {
	Pristine p;
	{
		Rng rng(7);
		sim::ScriptOptions o; o.sessions = 2; o.eventsPerSession = 160; o.keyframeEvery = 50; o.cosmetic = true; o.maxCreate = 10;
		p.script = sim::makeScript(rng, o);
		WriterOptions opt; opt.maxEventsPerChunk = 32;
		p.file = writeScript(p.script, opt);
		MemoryFile mf(p.file);
		auto r = Reader::open(mf);
		REQUIRE_OK(r);
		p.index = r->index();
		p.events = allEvents(*r);
		p.headerSize = r->headerSize();
	}
	const std::size_t size = p.file->data.size();
	CHECK(size > 20000);
	std::vector<std::size_t> lens = {0, 1, 15, 16, p.headerSize - 1, p.headerSize, p.headerSize + 1, size - 1, size};
	for (std::size_t i = 0; i < p.index.chunks.size(); i += 2)
		for (std::int64_t d = -1; d <= 1; ++d) lens.push_back(static_cast<std::size_t>(static_cast<std::int64_t>(p.index.chunks[i].endOffset()) + d));
	Rng rng(8);
	for (int i = 0; i < 100; ++i) lens.push_back(rng.below(size + 1));
	for (std::size_t len : lens) if (len <= size) checkPrefix(p, len);
}

TEST(a_damaged_footer_in_any_byte_falls_back_to_rebuilding_the_index) {
	const Pristine p = makePristine(101, 2, 60, 9, true);
	MemoryFile pm(p.file);
	auto pristine = Reader::open(pm);
	REQUIRE_OK(pristine);
	const std::size_t size = p.file->data.size();
	for (std::size_t i = size - kFooterSize; i < size; ++i) {
		Bytes b = p.file->data;
		b[i] ^= 0x55;
		std::unique_ptr<MemoryFile> holder;
		auto r = openBytes(b, holder);
		REQUIRE_OK(r);
		CHECK(r->report().recovered);
		CHECK(!r->report().reason.empty());
		checkSameIndex(*r, *pristine);
		CHECK(sameEvents(allEvents(*r), p.events, p.events.size()));
	}
}

TEST(a_damaged_index_chunk_in_any_byte_falls_back_to_rebuilding_the_index) {
	const Pristine p = makePristine(102, 2, 60, 9);
	MemoryFile pm(p.file);
	auto pristine = Reader::open(pm);
	REQUIRE_OK(pristine);
	const std::size_t indexStart = p.file->data.size() - kFooterSize - [&] {
		Bytes fb(kFooterSize);
		CHECK_OK(pm.readAt(p.file->data.size() - kFooterSize, fb));
		return static_cast<std::size_t>(decodeFooter(fb)->indexSize);
	}();
	for (std::size_t i = indexStart; i < p.file->data.size() - kFooterSize; ++i) {
		Bytes b = p.file->data;
		b[i] ^= 0xA5;
		std::unique_ptr<MemoryFile> holder;
		auto r = openBytes(b, holder);
		REQUIRE_OK(r);
		CHECK(r->report().recovered);
		checkSameIndex(*r, *pristine);
		CHECK(sameEvents(allEvents(*r), p.events, p.events.size()));
		CHECK_OK(r->verify());
	}
}

TEST(trailing_garbage_after_the_footer_is_dropped) {
	const Pristine p = makePristine(103, 1, 50, 8);
	MemoryFile pm(p.file);
	auto pristine = Reader::open(pm);
	REQUIRE_OK(pristine);
	Rng rng(4);
	for (std::size_t extra : {std::size_t{1}, std::size_t{63}, std::size_t{64}, std::size_t{100}, std::size_t{5000}}) {
		Bytes b = p.file->data;
		for (std::size_t i = 0; i < extra; ++i) b.push_back(static_cast<Byte>(rng.u32()));
		std::unique_ptr<MemoryFile> holder;
		auto r = openBytes(b, holder);
		REQUIRE_OK(r);
		CHECK(r->report().recovered);
		CHECK(r->report().discardedBytes >= extra);
		checkSameIndex(*r, *pristine);
		CHECK(sameEvents(allEvents(*r), p.events, p.events.size()));
	}
}

TEST(a_corrupt_data_chunk_ends_the_valid_prefix_and_is_never_silently_accepted) {
	const Pristine p = makePristine(104, 2, 60, 8);
	REQUIRE(p.index.chunks.size() > 12);
	for (std::size_t k : {std::size_t{0}, std::size_t{5}, p.index.chunks.size() / 2, p.index.chunks.size() - 1}) {
		const ChunkInfo& c = p.index.chunks[k];
		for (int where = 0; where < 2; ++where) {  // 0: payload byte, 1: chunk header byte
			Bytes b = p.file->data;
			const std::size_t pos = where == 0 ? static_cast<std::size_t>(c.offset + kChunkHeaderSize + c.h.storedSize / 2)
			                                   : static_cast<std::size_t>(c.offset + 10);  // inside storedSize/rawSize
			b[pos] ^= 0x10;
			std::unique_ptr<MemoryFile> holder;
			auto r = openBytes(b, holder);  // the footer + index are intact, so this opens on the fast path...
			REQUIRE_OK(r);
			CHECK(r->report().usedFooter);
			CHECK(!r->verify());            // ...but the damage is detected when the chunk is read
			CHECK(!r->readChunkPayload(k));
			if (k + 1 < p.index.chunks.size() && p.index.chunks[k + 1].is(ChunkType::Events)) CHECK_OK(r->readEvents(k + 1));

			ReaderOptions force; force.forceRebuild = true;  // a rebuild keeps everything before the damage and nothing after
			std::unique_ptr<MemoryFile> holder2;
			auto rr = openBytes(b, holder2, force);
			REQUIRE_OK(rr);
			CHECK_EQ(rr->index().chunks.size(), k);
			CHECK_EQ(rr->report().validEnd, c.offset);
			CHECK(sameEvents(allEvents(*rr), p.events, allEvents(*rr).size()));
		}
	}
}

TEST(header_damage_is_always_reported_never_crashes) {
	const Pristine p = makePristine(105, 1, 30, 8);
	for (std::size_t i = 0; i < p.headerSize; ++i) {
		Bytes b = p.file->data;
		b[i] ^= 0x01;
		std::unique_ptr<MemoryFile> holder;
		auto r = openBytes(b, holder);
		CHECK(!r);  // every header byte is covered by the magic, the version check, the size check or the CRC
	}
}

TEST(newer_minor_versions_are_readable_newer_major_versions_are_refused) {
	const Pristine p = makePristine(106, 1, 30, 8);
	auto patch = [&](std::uint16_t major, std::uint16_t minor) {
		Bytes b = p.file->data;
		b[8] = static_cast<Byte>(major); b[9] = static_cast<Byte>(major >> 8);
		b[10] = static_cast<Byte>(minor); b[11] = static_cast<Byte>(minor >> 8);
		const std::uint32_t crc = crc32(ByteSpan(b).first(p.headerSize - 4));  // keep the header CRC valid
		for (int i = 0; i < 4; ++i) b[p.headerSize - 4 + static_cast<std::size_t>(i)] = static_cast<Byte>(crc >> (8 * i));
		return b;
	};
	{
		std::unique_ptr<MemoryFile> holder;
		auto r = openBytes(patch(1, 7), holder);  // a future minor revision: compatible by definition
		REQUIRE_OK(r);
		CHECK_EQ(r->header().versionMinor, 7u);
		CHECK(r->report().usedFooter);
		CHECK(sameEvents(allEvents(*r), p.events, p.events.size()));
	}
	{
		std::unique_ptr<MemoryFile> holder;
		auto r = openBytes(patch(2, 0), holder);
		CHECK_ERR(r, ErrorCode::UnsupportedVersion);
		auto w = Writer::openForAppend(std::make_unique<MemoryFile>(patch(2, 0)));  // refuses to append to a file it cannot understand
		CHECK_ERR(w, ErrorCode::UnsupportedVersion);
	}
}

TEST(the_footer_index_always_equals_the_rebuilt_index) {
	for (std::uint64_t seed = 1; seed <= 8; ++seed) {
		for (int variant = 0; variant < 3; ++variant) {
			const auto sc = smallScript(200 + seed, 1 + static_cast<std::uint32_t>(seed % 3), 50 + static_cast<std::uint32_t>(seed) * 10, variant == 2);
			WriterOptions opt;
			opt.maxEventsPerChunk = variant == 0 ? 4096 : 5 + seed;
			auto st = writeScript(sc, opt);
			MemoryFile a(st), b(st);
			auto fast = Reader::open(a);
			ReaderOptions force; force.forceRebuild = true;
			auto slow = Reader::open(b, force);
			REQUIRE_OK(fast);
			REQUIRE_OK(slow);
			CHECK(fast->report().usedFooter);
			CHECK(slow->report().recovered);
			checkSameIndex(*fast, *slow);
		}
	}
}

TEST(a_crash_while_writing_a_chunk_loses_only_that_chunk) {
	const auto sc = smallScript(300, 2, 80, true);
	std::size_t clean = 0;
	{
		auto st = writeScript(sc, {}, true);
		clean = st->data.size();
	}
	int failures = 0;
	for (std::size_t budget = 40; budget < clean; budget += 53) {
		auto st = std::make_shared<MemoryFileState>();
		WriterOptions opt; opt.maxEventsPerChunk = 12;
		auto w = Writer::create(std::make_unique<MemoryFile>(st), testHeader(), opt);
		REQUIRE_OK(w);
		st->writeBudget = budget;  // the "process dies" after this many more bytes reach the disk
		bool failed = false;
		for (const sim::Step& s : sc.steps) {
			auto res = s.isKeyframe ? (*w)->appendKeyframe(s.t, s.reason, s.snapshot) : (*w)->appendEvent(s.event);
			if (!res) { failed = true; break; }
		}
		if (!failed) failed = !(*w)->close();
		if (!failed) continue;  // the budget was large enough for everything
		++failures;
		st->writeBudget.reset();
		MemoryFile mf(st);
		auto r = Reader::open(mf);
		REQUIRE_OK(r);
		// exactly the events of the chunks that were completely written survive: the Writer's own index says which
		CHECK_EQ(r->index().chunks.size(), (*w)->index().chunks.size());
		const auto got = allEvents(*r);
		CHECK_EQ(got.size(), (*w)->index().eventCount());
		CHECK(sameEvents(got, scriptEvents(sc), got.size()));
		CHECK_OK(r->verify());
	}
	CHECK(failures > 30);
}

TEST(any_recoverable_file_can_be_appended_to_and_stays_valid) {
	const Pristine p = makePristine(107, 2, 40, 7);
	const std::size_t size = p.file->data.size();
	Rng rng(3);
	std::vector<std::size_t> lens;
	for (const ChunkInfo& c : p.index.chunks) { lens.push_back(static_cast<std::size_t>(c.endOffset())); lens.push_back(static_cast<std::size_t>(c.endOffset()) + 7); }
	for (int i = 0; i < 40; ++i) lens.push_back(p.headerSize + rng.below(size - p.headerSize));
	for (std::size_t len : lens) {
		if (len > size) continue;
		auto st = std::make_shared<MemoryFileState>();
		st->data.assign(p.file->data.begin(), p.file->data.begin() + static_cast<std::ptrdiff_t>(len));
		OpenReport rep;
		auto w = Writer::openForAppend(std::make_unique<MemoryFile>(st), {}, &rep);
		REQUIRE_OK(w);
		const std::uint64_t recoveredEvents = (*w)->totalEvents();
		CHECK_OK((*w)->appendEvent(Event{0, 0, SessionStart{}}));
		CHECK_OK((*w)->appendEvent(Event{5, 0, Bookmark{"after the crash"}}));
		CHECK_OK((*w)->close());
		MemoryFile mf(st);
		auto r = Reader::open(mf);
		REQUIRE_OK(r);
		CHECK(r->report().usedFooter);
		CHECK_OK(r->verify());
		const auto evs = allEvents(*r);
		REQUIRE_EQ(evs.size(), recoveredEvents + 2);
		CHECK(sameEvents(evs, p.events, static_cast<std::size_t>(recoveredEvents)));
		CHECK_EQ(std::get<Bookmark>(evs.back().payload).label, std::string("after the crash"));
	}
}
