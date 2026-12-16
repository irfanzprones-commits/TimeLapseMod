// Phase 3 tests, part 2: the catalog - what the recordings folder says about itself, read from the files only.
#include "core/store/catalog.hpp"
#include "recfile.hpp"

using namespace ltl;
using namespace ltl::store;

namespace {

rf::Spec spec(const char* file, const char* name, int objects = 200, std::uint64_t seed = 1) {
	rf::Spec s;
	s.file = file;
	s.name = name;
	s.objects = rf::levelObjects(objects, seed);
	return s;
}

const CatalogEntry* find(const ScanResult& r, const std::string& file) {
	for (const auto& e : r.entries)
		if (e.file == file) return &e;
	return nullptr;
}

TEST(catalog_reads_the_identity_and_summary_of_every_recording) {
	mem::MemoryDirectory dir;
	auto a = spec("Alpha-00000001.gdtl", "Alpha", 300, 1);
	a.localId = "id-alpha";
	a.sessions = 3;
	a.created = "2026-05-01";
	const Uuid idA = rf::put(dir, a);
	auto b = spec("Beta-00000002.gdtl", "Beta", 100, 2);
	b.parent = idA;
	const Uuid idB = rf::put(dir, b);

	Catalog catalog(dir);
	const auto scan = catalog.scan();
	REQUIRE_OK(scan);
	REQUIRE_EQ(scan->entries.size(), 2u);
	CHECK(scan->unreadable.empty());

	const CatalogEntry* ea = find(*scan, "Alpha-00000001.gdtl");
	REQUIRE(ea != nullptr);
	CHECK(ea->id == idA);
	CHECK(isNil(ea->parent));
	CHECK_EQ(ea->identity.level.name, "Alpha");
	CHECK_EQ(ea->identity.level.localId, "id-alpha");
	CHECK_EQ(ea->identity.level.created, "2026-05-01");
	CHECK(ea->identity.sketch == sketchOf(std::span<const gdtl::ObjectRecord>(a.objects)));
	CHECK(ea->identity.fingerprint.has_value());
	CHECK_EQ(ea->sessions, 3u);
	CHECK(!ea->lastSessionOpen);
	CHECK(!ea->recovered);
	CHECK_EQ(ea->fileBytes, dir.bytes("Alpha-00000001.gdtl").size());
	// the last session ended at start + 60 s
	CHECK_EQ(ea->lastActivityUnixMs, a.firstStartMs + 2 * static_cast<std::int64_t>(a.sessionLenMs + static_cast<std::uint64_t>(a.gapMs)) + static_cast<std::int64_t>(a.sessionLenMs));

	const CatalogEntry* eb = find(*scan, "Beta-00000002.gdtl");
	REQUIRE(eb != nullptr);
	CHECK(eb->id == idB);
	CHECK(eb->parent == idA);
	CHECK_EQ(eb->identity.level.localId, "");
}

TEST(catalog_reads_a_phase_2_recording_that_has_only_a_level_name) {
	mem::MemoryDirectory dir;
	auto s = spec("Old-1700000000000.gdtl", "Old Level", 100);
	s.identityTags = false;
	rf::put(dir, s);
	Catalog catalog(dir);
	const auto scan = catalog.scan();
	REQUIRE_OK(scan);
	REQUIRE_EQ(scan->entries.size(), 1u);
	const CatalogEntry& e = scan->entries[0];
	CHECK_EQ(e.identity.level.name, "Old Level");
	CHECK(e.identity.level.localId.empty());
	CHECK(e.identity.sketch.empty());       // no sample: the matching then relies on the name
	CHECK(e.identity.fingerprint.has_value());  // the header's fingerprint
}

TEST(catalog_leaves_files_it_cannot_read_alone) {
	mem::MemoryDirectory dir;
	rf::put(dir, spec("Good-00000001.gdtl", "Good"));
	dir.put("notes.txt", Bytes{'h', 'i'});                    // not a recording at all
	dir.put("garbage.gdtl", Bytes(500, Byte{0x5A}));          // not a .gdtl file
	dir.put("empty.gdtl", Bytes{});                           // a crash right after the file was created
	Bytes cut = dir.bytes("Good-00000001.gdtl");
	cut.resize(20);                                           // header cut short
	dir.put("short.gdtl", cut);
	dir.unreadable.insert("locked.gdtl");
	dir.put("locked.gdtl", dir.bytes("Good-00000001.gdtl"));

	Catalog catalog(dir);
	std::vector<std::string> warnings;
	Catalog logged(dir, [&](rec::LogLevel l, const std::string& m) { if (l == rec::LogLevel::Warn) warnings.push_back(m); });
	const auto scan = logged.scan();
	REQUIRE_OK(scan);
	CHECK_EQ(scan->entries.size(), 1u);
	CHECK_EQ(scan->unreadable.size(), 4u);
	CHECK(find(*scan, "Good-00000001.gdtl") != nullptr);
	CHECK_EQ(warnings.size(), 4u);
	CHECK_EQ(dir.writeOpens, 0u);  // reading never opens a file for writing
	CHECK_EQ(dir.removes, 0u);     // and never deletes anything
	CHECK_EQ(dir.count(), 6u);
	(void)catalog;
}

TEST(catalog_summarises_a_recording_that_was_not_closed) {
	mem::MemoryDirectory dir;
	auto s = spec("Crashed-0000000a.gdtl", "Crashed", 150);
	s.sessions = 2;
	s.endLastSession = false;
	s.closeFile = false;
	s.tornTailBytes = 37;
	rf::put(dir, s);
	Catalog catalog(dir);
	const auto scan = catalog.scan();
	REQUIRE_OK(scan);
	REQUIRE_EQ(scan->entries.size(), 1u);
	const CatalogEntry& e = scan->entries[0];
	CHECK(e.recovered);
	CHECK(e.lastSessionOpen);
	CHECK_EQ(e.sessions, 2u);
	CHECK_EQ(e.identity.level.name, "Crashed");
	// the last session never ended: its activity is its start plus the time it reached
	const std::int64_t start2 = s.firstStartMs + static_cast<std::int64_t>(s.sessionLenMs) + s.gapMs;
	CHECK_EQ(e.lastActivityUnixMs, start2 + static_cast<std::int64_t>(s.sessionLenMs));
}

TEST(catalog_does_not_read_a_file_again_unless_it_changed) {
	mem::MemoryDirectory dir;
	rf::put(dir, spec("A-00000001.gdtl", "A"));
	rf::put(dir, spec("B-00000002.gdtl", "B"));
	Catalog catalog(dir);
	REQUIRE_OK(catalog.scan());
	CHECK_EQ(dir.readOpens, 2u);
	REQUIRE_OK(catalog.scan());
	REQUIRE_OK(catalog.scan());
	CHECK_EQ(dir.readOpens, 2u);  // nothing changed: nothing was read

	// a file that grew is read again
	{
		auto f = dir.open("A-00000001.gdtl", OpenMode::ReadWrite);
		REQUIRE_OK(f);
		dir.nowMs += 1000;
		const Bytes extra{1, 2, 3};
		CHECK_OK((*f)->writeAt(dir.bytes("A-00000001.gdtl").size(), ByteSpan(extra)));
	}
	REQUIRE_OK(catalog.scan());
	CHECK_EQ(dir.readOpens, 3u);
	// invalidate() forgets one file on demand
	catalog.invalidate("B-00000002.gdtl");
	REQUIRE_OK(catalog.scan());
	CHECK_EQ(dir.readOpens, 4u);
	CHECK_EQ(dir.readOpened.back(), "B-00000002.gdtl");
	// a deleted file leaves the cache and the result
	CHECK_OK(dir.remove("B-00000002.gdtl"));
	const auto scan = catalog.scan();
	REQUIRE_OK(scan);
	CHECK_EQ(scan->entries.size(), 1u);
}

TEST(catalog_marks_a_file_copied_by_hand_so_only_the_newest_copy_counts) {
	mem::MemoryDirectory dir;
	rf::put(dir, spec("Level-00000001.gdtl", "Level"));
	dir.nowMs += 5000;
	dir.copy("Level-00000001.gdtl", "Level - Copy.gdtl");  // Explorer's copy-paste: the same timelapse id twice
	Catalog catalog(dir);
	auto scan = catalog.scan();
	REQUIRE_OK(scan);
	REQUIRE_EQ(scan->entries.size(), 2u);
	const CatalogEntry* original = find(*scan, "Level-00000001.gdtl");
	const CatalogEntry* copy = find(*scan, "Level - Copy.gdtl");
	REQUIRE(original && copy);
	CHECK(original->id == copy->id);
	CHECK(original->duplicateId);   // older
	CHECK(!copy->duplicateId);      // newest keeps the id's role

	// equal times: decided by name, the same on every machine
	mem::MemoryDirectory dir2;
	rf::put(dir2, spec("A-00000001.gdtl", "Level"));
	dir2.copy("A-00000001.gdtl", "B-00000001.gdtl");
	Catalog c2(dir2);
	scan = c2.scan();
	REQUIRE_OK(scan);
	CHECK(find(*scan, "A-00000001.gdtl")->duplicateId);
	CHECK(!find(*scan, "B-00000001.gdtl")->duplicateId);
}

TEST(catalog_reports_a_folder_that_cannot_be_listed) {
	mem::MemoryDirectory dir;
	dir.failList = true;
	Catalog catalog(dir);
	CHECK_ERR(catalog.scan(), ErrorCode::Io);
}

TEST(catalog_ignores_files_with_other_extensions) {
	mem::MemoryDirectory dir;
	rf::put(dir, spec("A-00000001.gdtl", "A"));
	dir.put("A-00000001.gdtl.bak", dir.bytes("A-00000001.gdtl"));
	dir.put("a.GDTL", dir.bytes("A-00000001.gdtl"));
	Catalog catalog(dir);
	const auto scan = catalog.scan();
	REQUIRE_OK(scan);
	CHECK_EQ(scan->entries.size(), 1u);
	CHECK(scan->unreadable.empty());
}

} // namespace
