// Robustness: no byte sequence may crash the reader/decoders, hang them, or make them allocate absurd
// amounts. Run this suite under ASan/UBSan (tests/build_tests.sh san) for the real value.
#include "file_util.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace fu;

namespace {

Bytes mutate(const Bytes& src, Rng& rng) {
	Bytes b = src;
	switch (rng.below(7)) {
		case 0: for (auto n = 1 + rng.below(8); n > 0; --n) b[rng.below(b.size())] ^= static_cast<Byte>(1u << rng.below(8)); break;
		case 1: for (auto n = 1 + rng.below(8); n > 0; --n) b[rng.below(b.size())] = static_cast<Byte>(rng.u32()); break;
		case 2: b.resize(rng.below(b.size() + 1)); break;
		case 3: { const auto at = rng.below(b.size()); const auto n = (std::min)(static_cast<std::size_t>(1 + rng.below(100)), b.size() - at);
			b.erase(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n)); break; }
		case 4: { const auto at = rng.below(b.size() + 1); Bytes ins(1 + rng.below(100)); for (auto& x : ins) x = static_cast<Byte>(rng.u32());
			b.insert(b.begin() + static_cast<std::ptrdiff_t>(at), ins.begin(), ins.end()); break; }
		case 5: { const auto at = rng.below(b.size()); const auto n = (std::min)(static_cast<std::size_t>(1 + rng.below(64)), b.size() - at);
			std::fill_n(b.begin() + static_cast<std::ptrdiff_t>(at), n, rng.below(2) ? Byte{0} : Byte{0xFF}); break; }
		default: { const auto at = rng.below(b.size()); const auto n = (std::min)(static_cast<std::size_t>(1 + rng.below(64)), b.size() - at);
			const auto from = rng.below(b.size() - n + 1); for (std::size_t i = 0; i < n; ++i) b[at + i] = b[from + i]; break; }  // splice
	}
	if (b.empty()) b.push_back(0);
	return b;
}

// Touches everything a consumer would touch.
void exercise(const Bytes& bytes) {
	MemoryFile mf(bytes);
	auto r = Reader::open(mf);
	if (!r) return;
	for (const ChunkInfo& c : r->index().chunks) CHECK(c.endOffset() <= bytes.size());  // the table never points outside the file
	CHECK(r->report().validEnd <= bytes.size());
	(void)r->verify();
	for (std::size_t i = 0; i < r->index().chunks.size(); ++i) {
		if (r->index().chunks[i].is(ChunkType::Events)) (void)r->readEvents(i);
		if (r->index().chunks[i].is(ChunkType::Keyframe)) (void)r->readKeyframe(i);
	}
	(void)r->findKeyframe(0, 12345);
	(void)r->fingerprint();
}

} // namespace

TEST(fuzz_mutated_recordings_never_crash_the_reader) {
	Bytes pristine;
	{
		auto sc = smallScript(900, 2, 40, true);
		auto st = std::make_shared<MemoryFileState>();
		WriterOptions opt; opt.maxEventsPerChunk = 11;
		auto w = Writer::create(std::make_unique<MemoryFile>(st), testHeader(9), opt);
		REQUIRE_OK(w);
		MetaTags m; m.setString(meta_tag::kDisplayName, "fuzz me");
		CHECK_OK((*w)->appendMeta(m));
		playScript(**w, sc);
		CHECK_OK((*w)->close());
		pristine = st->data;
	}
	CHECK(pristine.size() > 4000);
	Rng rng(2026);
	for (int iter = 0; iter < 1500; ++iter) {
		Bytes b = pristine;
		const auto rounds = 1 + rng.below(3);
		for (std::uint64_t k = 0; k < rounds; ++k) b = mutate(b, rng);
		try { exercise(b); }
		catch (const std::exception& e) { th::report(__FILE__, __LINE__, std::string("exception: ") + e.what()); break; }
	}
}

TEST(fuzz_appending_to_any_openable_file_adds_events_without_adding_damage) {
	// Appending cannot repair damage that sits in the middle of a file whose footer and index are
	// intact (the fast path trusts them), and must not silently drop intact chunks either. What must
	// hold: the append succeeds, the new events are readable, and no NEW damage appears.
	Bytes pristine;
	{
		auto st = writeScript(smallScript(901, 2, 30, false), [] { WriterOptions o; o.maxEventsPerChunk = 9; return o; }());
		pristine = st->data;
	}
	auto badChunks = [](const Reader& r) {
		std::size_t bad = 0;
		for (std::size_t i = 0; i < r.index().chunks.size(); ++i) bad += !r.readChunkPayload(i);
		return bad;
	};
	Rng rng(2027);
	int appended = 0;
	for (int iter = 0; iter < 400; ++iter) {
		const Bytes b = mutate(pristine, rng);
		std::size_t before = 0;
		{
			MemoryFile mf(b);
			auto r = Reader::open(mf);
			if (!r) continue;  // header damage etc.: an error is the right answer
			before = badChunks(*r);
		}
		auto st = std::make_shared<MemoryFileState>();
		st->data = b;
		auto w = Writer::openForAppend(std::make_unique<MemoryFile>(st));
		REQUIRE_OK(w);
		++appended;
		CHECK_OK((*w)->appendEvent(Event{0, 0, SessionStart{}}));
		CHECK_OK((*w)->appendEvent(Event{3, 0, Bookmark{"x"}}));
		CHECK_OK((*w)->close());
		MemoryFile mf(st);
		auto r = Reader::open(mf);
		REQUIRE_OK(r);
		CHECK(r->report().usedFooter);
		CHECK_EQ(badChunks(*r), before);  // no new damage
		std::size_t last = r->index().chunks.size();
		while (last > 0 && !r->index().chunks[last - 1].is(ChunkType::Events)) --last;
		REQUIRE(last > 0);
		auto evs = r->readEvents(last - 1);
		REQUIRE_OK(evs);
		CHECK_EQ(std::get<Bookmark>(evs->back().payload).label, std::string("x"));
		if (before == 0) CHECK_OK(r->verify());  // an undamaged file stays fully valid
	}
	CHECK(appended > 100);
}

TEST(fuzz_decoders_survive_random_and_mutated_input) {
	Rng rng(31337);
	// random garbage into every top-level decoder
	for (int iter = 0; iter < 4000; ++iter) {
		Bytes junk(rng.below(300));
		for (auto& b : junk) b = static_cast<Byte>(rng.below(5) == 0 ? rng.u32() : rng.below(4));
		(void)decodeIndex(junk);
		(void)decodeTags(junk);
		(void)decodeFileHeader(junk);
		(void)decodeChunkHeader(junk);
		(void)decodeFooter(junk);
		Snapshot s; KeyframeReason rr{};
		(void)decodeSnapshot(junk, rr, s);
		ChunkHeader h; h.count = static_cast<std::uint32_t>(rng.below(50)); h.tEnd = rng.below(1000);
		(void)decodeEventChunk(junk, h);
	}
	// valid encodings with a few damaged bytes
	Snapshot snap; { Rng g(5); snap.objects = gen::objects(g, 200, 0); snap.selection = {1, 2, 3}; snap.settings = {{"a", "b", false}}; }
	auto snapBytes = encodeSnapshot(snap, KeyframeReason::Manual);
	REQUIRE_OK(snapBytes);
	Index idx; { auto st = writeScript(smallScript(902, 2, 30, false)); MemoryFile mf(st); auto r = Reader::open(mf); REQUIRE_OK(r); idx = r->index(); }
	const Bytes idxBytes = encodeIndex(idx);
	for (int iter = 0; iter < 3000; ++iter) {
		Bytes a = mutate(*snapBytes, rng);
		Snapshot out; KeyframeReason rr{};
		(void)decodeSnapshot(a, rr, out);
		Bytes b = mutate(idxBytes, rng);
		(void)decodeIndex(b);
	}
	CHECK(true);
}

TEST(hostile_counts_do_not_cause_huge_allocations) {
	{  // an events chunk header claiming 4 billion events over a tiny payload
		ChunkHeader h; h.count = 0xFFFFFFFFu;
		Bytes payload = {0, 10, 0};
		auto r = decodeEventChunk(payload, h);
		CHECK(!r);
	}
	{  // a snapshot claiming 3 million objects but carrying almost nothing
		ByteWriter w;
		w.u8(0); w.varint(1); w.varint(0); w.u8(0); w.varint(0);  // reason, nextRid, no settings, no camera, no selection
		w.varint(3'000'000); w.varint(col::kKey | col::kX | col::kY);
		Snapshot s; KeyframeReason rr{};
		CHECK_ERR(decodeSnapshot(w.view(), rr, s), ErrorCode::Corrupt);
	}
	{  // object count beyond the hard limit, even with plenty of bytes
		ByteWriter w;
		w.varint(kMaxObjectsPerTable + 1); w.varint(0); w.zeros(kMaxObjectsPerTable + 8);
		ByteReader r(w.view());
		std::vector<ObjectRecord> out; std::uint32_t c = 0;
		CHECK(!decodeObjectTable(r, out, c));
	}
	{  // an index with a chunk count far beyond its bytes
		ByteWriter sec; sec.varint(100'000'000);
		ByteWriter w; w.u8(1); w.varint(sec.size()); w.bytes(sec.view());
		CHECK(!decodeIndex(w.view()));
	}
	{  // a string length far beyond the input
		ByteWriter w; w.varint(0x7FFFFFFFFFFFull);
		ByteReader r(w.view());
		(void)r.string();
		CHECK(!r.ok());
	}
	{  // a chunk header claiming a gigantic payload: recovery must not try to allocate it
		ChunkHeader h; h.type = 1; h.storedSize = 0x7FFFFFFFu; h.rawSize = 0x7FFFFFFFu;
		Bytes file = encodeFileHeader(testHeader());
		const Bytes hb = encodeChunkHeader(h);
		file.insert(file.end(), hb.begin(), hb.end());
		file.insert(file.end(), 1000, Byte{1});
		std::unique_ptr<MemoryFile> holder;
		auto r = openBytes(file, holder);
		REQUIRE_OK(r);
		CHECK(r->index().chunks.empty());
		CHECK(r->report().recovered);
	}
}
