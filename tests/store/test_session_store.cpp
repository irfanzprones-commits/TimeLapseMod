// Phase 3 tests, part 4: the session store on a folder in memory - one file per level, rename / copy / import,
// crash repair, retention, and every way the disk can refuse.
#include <algorithm>
#include "core/store/session_store.hpp"
#include "entropy.hpp"
#include "file_util.hpp"
#include "recfile.hpp"

using namespace ltl;
using namespace ltl::store;

namespace {

using Objects = std::vector<gdtl::ObjectRecord>;

struct Open {
	std::unique_ptr<gdtl::Writer> w;
	OpenReport rep;
	gdtl::Snapshot snap;
};

struct Fx {
	mem::MemoryDirectory dir;
	ent::CounterEntropy entropy{7};
	std::vector<std::pair<rec::LogLevel, std::string>> log;
	SessionStoreConfig cfg;
	std::unique_ptr<SessionStore> store;
	std::int64_t wall = 1'800'000'000'000;

	Fx() { restart(); }

	// The game was closed and started again: a store with nothing cached.
	void restart() {
		store = std::make_unique<SessionStore>(dir, entropy, cfg, [this](rec::LogLevel l, const std::string& m) { log.emplace_back(l, m); });
	}
	bool logged(rec::LogLevel level, const std::string& needle) const {
		for (const auto& [l, m] : log)
			if (l == level && m.find(needle) != std::string::npos) return true;
		return false;
	}

	// What the pipeline does when a session begins (minus the edits): open, SessionStart, the start keyframe, flush.
	Result<Open> tryBegin(const LevelInfo& level, const Objects& objects, std::vector<LevelInfo> others = {}) {
		wall += 3'600'000;
		rec::SessionParams p;
		p.wallClockUnixMs = wall;
		p.gdVersion = 2091;
		p.modVersion = "test";
		p.level = level;
		p.otherLevels = std::move(others);
		const gdtl::Snapshot snap = rf::snapshotOf(objects);
		auto w = store->openSession(p, snap);
		if (!w) return unexpected(w.error());
		gdtl::SessionStart ss;
		ss.wallClockUnixMs = wall;
		ss.gdVersion = 2091;
		ss.modVersion = "test";
		LTL_TRY((*w)->appendEvent(gdtl::Event{0, 0, ss}));
		LTL_TRY((*w)->appendKeyframe(0, gdtl::KeyframeReason::SessionStart, snap));
		LTL_TRY((*w)->flush(gdtl::Durability::Device));
		return Open{std::move(*w), store->lastOpen(), snap};
	}
	Open begin(const LevelInfo& level, const Objects& objects, std::vector<LevelInfo> others = {}) {
		auto o = tryBegin(level, objects, std::move(others));
		if (!o) {
			th::report(__FILE__, __LINE__, "begin() failed: " + describe(o.error()));
			throw th::RequireFailed{};
		}
		return std::move(*o);
	}
	void end(Open& o, std::uint64_t t = 60'000) {
		gdtl::SessionEnd se;
		se.wallClockUnixMs = wall + static_cast<std::int64_t>(t);
		se.reason = gdtl::SessionEndReason::SavedAndExited;
		CHECK_OK(o.w->appendEvent(gdtl::Event{t, 0, se}));
		CHECK_OK(o.w->close());
	}
	// begin + end
	OpenReport session(const LevelInfo& level, const Objects& objects, std::vector<LevelInfo> others = {}) {
		Open o = begin(level, objects, std::move(others));
		end(o);
		return o.rep;
	}
	std::vector<std::string> gdtlFiles() {
		auto l = dir.list(".gdtl");
		REQUIRE_OK(l);
		return *l;
	}
};

const Objects kObjects = rf::levelObjects(300, 1);

// ---- file names -----------------------------------------------------------------------------------------
TEST(file_names_are_short_ascii_and_never_leave_the_folder) {
	const Uuid id = rf::uuidFrom(0x1234567890abcdefull);
	const std::string tail = "-" + shortId(id) + ".gdtl";
	CHECK_EQ(recordingFileName("My Level 2", id), "My_Level_2" + tail);
	CHECK_EQ(recordingFileName("", id), "level" + tail);
	CHECK_EQ(recordingFileName("../../Windows/System32", id), "______Windows_System32" + tail);  // dots and separators all become _
	CHECK_EQ(recordingFileName("a/b\\c:d", id), "a_b_c_d" + tail);
	CHECK_EQ(recordingFileName("\xE6\x97\xA5\xE6\x9C\xAC", id), "______" + tail);  // 6 bytes of Japanese text
	CHECK_EQ(recordingFileName(std::string(300, 'x'), id), std::string(40, 'x') + tail);
	for (const char* name : {"", "x", "a b c", "..", "con", "\xF0\x9F\x98\x80"}) CHECK(isPlainFileName(recordingFileName(name, id)));
}

// ---- the open report's sequence number --------------------------------------------------------------------
TEST(every_successful_open_gets_the_next_sequence_number) {
	Fx fx;
	CHECK_EQ(fx.store->lastOpen().sequence, 0u);  // nothing opened yet: a waiter can tell that "its" open has not happened
	Open a = fx.begin({"Seq A", "k-a", ""}, kObjects);
	CHECK_EQ(a.rep.sequence, 1u);
	fx.end(a);
	Open b = fx.begin({"Seq B", "k-b", ""}, kObjects);
	CHECK_EQ(b.rep.sequence, 2u);
	CHECK_EQ(fx.store->lastOpen().sequence, 2u);
	fx.end(b);
	// a second session of the same level continues its file, and is an open like any other
	Open again = fx.begin({"Seq A", "k-a", ""}, kObjects);
	CHECK_EQ(again.rep.sequence, 3u);
	fx.end(again);
	// a game restarted: a new store object counts from the start again (the sequence says "since this store was made")
	fx.restart();
	CHECK_EQ(fx.store->lastOpen().sequence, 0u);
	Open c = fx.begin({"Seq C", "k-c", ""}, kObjects);
	CHECK_EQ(c.rep.sequence, 1u);
	fx.end(c);
}

// ---- one file per level ---------------------------------------------------------------------------------
TEST(the_first_session_of_a_level_creates_its_file_with_the_identity) {
	Fx fx;
	Open o = fx.begin({"My Level", "k-1", ""}, kObjects);
	CHECK(o.rep.kind == Decision::Kind::NewRecording);
	CHECK(o.rep.parent.empty());
	CHECK(!o.rep.recoveredSession);
	REQUIRE_EQ(fx.dir.count(), 1u);
	const std::string file = fx.dir.names()[0];
	CHECK_EQ(file, o.rep.file);
	CHECK_EQ(file.rfind("My_Level-", 0), 0u);
	CHECK_EQ(file.substr(file.size() - 5), ".gdtl");
	fx.end(o);

	auto r = rf::open(fx.dir, file);
	REQUIRE_OK(r);
	CHECK_OK(r->verify());
	CHECK(!r->report().recovered);
	CHECK_EQ(toString(r->header().id), o.rep.id);
	CHECK(isNil(r->header().parent));
	CHECK_EQ(r->header().gdVersion, 2091u);
	const RecordedIdentity id = readIdentity(r->tags());
	CHECK_EQ(id.level.name, "My Level");
	CHECK_EQ(id.level.localId, "k-1");
	CHECK(id.sketch == sketchOf(std::span<const gdtl::ObjectRecord>(kObjects)));
	REQUIRE(id.fingerprint.has_value());
	CHECK(*id.fingerprint == computeFingerprint(LevelInfo{"My Level", "k-1", ""}, id.sketch));
	CHECK(r->header().fingerprint == *id.fingerprint);
	CHECK_EQ(r->index().sessions.size(), 1u);
	CHECK(fx.logged(rec::LogLevel::Info, "new recording"));
	CHECK(fx.logged(rec::LogLevel::Info, "level id present"));
}

TEST(the_next_session_of_the_same_level_goes_into_the_same_file) {
	Fx fx;
	const OpenReport first = fx.session({"Alpha", "", ""}, kObjects);
	for (int i = 0; i < 4; ++i) {
		if (i == 2) fx.restart();  // the game was closed in between
		const OpenReport again = fx.session({"Alpha", "", ""}, kObjects);
		CHECK(again.kind == Decision::Kind::Continue);
		CHECK_EQ(again.file, first.file);
		CHECK_EQ(again.id, first.id);
		CHECK_EQ(again.sessionsBefore, static_cast<std::uint32_t>(i + 1));
	}
	CHECK_EQ(fx.dir.count(), 1u);
	auto r = rf::open(fx.dir, first.file);
	REQUIRE_OK(r);
	CHECK_OK(r->verify());
	CHECK_EQ(r->index().sessions.size(), 5u);
	for (const auto& s : r->index().sessions) CHECK(s.hasStart && s.hasEnd);
}

TEST(two_levels_used_in_turn_keep_one_recording_each) {
	Fx fx;
	const Objects other = rf::levelObjects(250, 2, 500);
	const std::vector<LevelInfo> both{{"Alpha", "", ""}, {"Beta", "", ""}};
	for (int round = 0; round < 4; ++round) {
		fx.session({"Alpha", "", ""}, kObjects, {{"Beta", "", ""}});
		fx.session({"Beta", "", ""}, other, {{"Alpha", "", ""}});
	}
	CHECK_EQ(fx.dir.count(), 2u);
	for (const auto& name : fx.dir.names()) {
		auto r = rf::open(fx.dir, name);
		REQUIRE_OK(r);
		CHECK_EQ(r->index().sessions.size(), 4u);
	}
	(void)both;
}

// ---- rename / copy / import -----------------------------------------------------------------------------
TEST(renaming_a_level_keeps_its_file_and_updates_the_recorded_name) {
	Fx fx;
	const OpenReport first = fx.session({"Alpha", "", ""}, kObjects);
	Open o = fx.begin({"Beta", "", ""}, kObjects, {{"Gamma", "", ""}});  // "Alpha" no longer exists
	CHECK(o.rep.kind == Decision::Kind::Continue);
	CHECK(o.rep.renamed);
	CHECK_EQ(o.rep.file, first.file);
	fx.end(o);
	CHECK_EQ(fx.dir.count(), 1u);
	auto r = rf::open(fx.dir, first.file);
	REQUIRE_OK(r);
	CHECK_OK(r->verify());
	CHECK_EQ(readIdentity(r->tags()).level.name, "Beta");                          // the effective name follows the level
	CHECK_EQ(r->header().tags.getString(gdtl::meta_tag::kLevelName).value_or(""), "Alpha");  // the header is never rewritten
	CHECK(readIdentity(r->tags()).fingerprint.has_value());
	CHECK(*readIdentity(r->tags()).fingerprint != r->header().fingerprint);        // the fingerprint moved with the name
	// and the new name is what the next session finds
	const OpenReport next = fx.session({"Beta", "", ""}, kObjects, {{"Gamma", "", ""}});
	CHECK(next.kind == Decision::Kind::Continue);
	CHECK(!next.renamed);
}

TEST(a_copy_gets_its_own_file_and_the_original_stays_untouched) {
	Fx fx;
	const OpenReport original = fx.session({"Alpha", "", ""}, kObjects);
	const Bytes before = fx.dir.bytes(original.file);
	Open o = fx.begin({"Alpha Copy", "", ""}, kObjects, {{"Alpha", "", ""}});
	CHECK(o.rep.kind == Decision::Kind::NewRecording);
	CHECK(o.rep.relation == Relation::CopyOf);
	CHECK(o.rep.file != original.file);
	CHECK_EQ(o.rep.parent, original.id);
	fx.end(o);
	CHECK_EQ(fx.dir.count(), 2u);
	CHECK(fx.dir.bytes(original.file) == before);  // not one byte of the original recording changed
	auto r = rf::open(fx.dir, o.rep.file);
	REQUIRE_OK(r);
	CHECK_EQ(toString(r->header().parent), original.id);
	CHECK(r->header().id != rf::uuidFrom(0));
	CHECK(toString(r->header().id) != original.id);
	// later sessions: each level finds its own recording
	CHECK_EQ(fx.session({"Alpha Copy", "", ""}, kObjects, {{"Alpha", "", ""}}).file, o.rep.file);
	CHECK_EQ(fx.session({"Alpha", "", ""}, kObjects, {{"Alpha Copy", "", ""}}).file, original.file);
}

TEST(importing_a_level_that_already_exists_makes_a_new_recording_when_the_game_ids_differ) {
	Fx fx;
	const OpenReport original = fx.session({"Alpha", "id-1", ""}, kObjects);
	Open o = fx.begin({"Alpha", "id-2", ""}, kObjects, {{"Alpha", "id-1", ""}});  // same name, same objects, another level
	CHECK(o.rep.kind == Decision::Kind::NewRecording);
	CHECK_EQ(o.rep.parent, original.id);
	CHECK(o.rep.file != original.file);
}

TEST(a_level_with_the_same_game_id_is_the_same_recording_whatever_changed) {
	Fx fx;
	const OpenReport first = fx.session({"Alpha", "id-1", ""}, kObjects);
	const Objects rebuilt = rf::levelObjects(500, 99, 800);  // nothing in common any more
	const OpenReport again = fx.session({"Something else", "id-1", ""}, rebuilt);
	CHECK(again.kind == Decision::Kind::Continue);
	CHECK_EQ(again.file, first.file);
	CHECK(again.renamed);
}

TEST(a_different_level_with_the_same_name_gets_a_new_recording_and_no_parent) {
	Fx fx;
	const OpenReport first = fx.session({"Untitled", "", ""}, kObjects);
	Open o = fx.begin({"Untitled", "", ""}, rf::levelObjects(300, 55, 900));  // the old one was deleted, a new one made
	CHECK(o.rep.kind == Decision::Kind::NewRecording);
	CHECK(o.rep.parent.empty());
	CHECK(o.rep.file != first.file);
}

TEST(a_recording_of_phase_2_is_continued_and_gains_its_identity) {
	Fx fx;
	rf::Spec old;
	old.file = "Alpha-1700000000000.gdtl";
	old.name = "Alpha";
	old.objects = kObjects;
	old.identityTags = false;
	rf::put(fx.dir, old);
	Open o = fx.begin({"Alpha", "k-1", ""}, kObjects);
	CHECK(o.rep.kind == Decision::Kind::Continue);
	CHECK_EQ(o.rep.file, old.file);
	fx.end(o);
	auto r = rf::open(fx.dir, old.file);
	REQUIRE_OK(r);
	CHECK_OK(r->verify());
	const RecordedIdentity id = readIdentity(r->tags());
	CHECK_EQ(id.level.localId, "k-1");
	CHECK(!id.sketch.empty());
	CHECK_EQ(r->index().sessions.size(), 2u);
}

TEST(a_file_copied_by_hand_is_left_alone_and_the_newest_copy_is_used) {
	Fx fx;
	const OpenReport first = fx.session({"Alpha", "", ""}, kObjects);
	fx.dir.nowMs += 10'000;
	fx.dir.copy(first.file, "Alpha - Copy.gdtl");
	const Bytes older = fx.dir.bytes(first.file);
	const OpenReport next = fx.session({"Alpha", "", ""}, kObjects);
	CHECK_EQ(next.file, std::string("Alpha - Copy.gdtl"));
	CHECK(fx.dir.bytes(first.file) == older);
}

// ---- the identity follows the editor's saves ----------------------------------------------------------------
TEST(the_identity_is_updated_when_the_editor_saves_and_only_then) {
	Fx fx;
	Open o = fx.begin({"Alpha", "", ""}, kObjects);
	const auto chunksBefore = o.w->index().chunks.size();
	gdtl::State shadow = gdtl::State::fromSnapshot(o.snap);

	// a save with nothing new to say appends nothing
	fx.store->onSave(*o.w, shadow, LevelInfo{"Alpha", "", ""});
	CHECK_EQ(o.w->index().chunks.size(), chunksBefore);

	// the level was renamed in the editor's level settings and 50 objects were added before the save
	const Objects more = rf::levelObjects(50, 4, 300);
	Objects all = kObjects;
	all.insert(all.end(), more.begin(), more.end());
	gdtl::State saved = gdtl::State::fromSnapshot(rf::snapshotOf(all));
	fx.store->onSave(*o.w, saved, LevelInfo{"Alpha 2", "", ""});
	CHECK(o.w->index().chunks.size() > chunksBefore);
	fx.end(o);

	auto r = rf::open(fx.dir, o.rep.file);
	REQUIRE_OK(r);
	CHECK_OK(r->verify());
	const RecordedIdentity id = readIdentity(r->tags());
	CHECK_EQ(id.level.name, "Alpha 2");
	CHECK(id.sketch == sketchOf(saved.objects));
	CHECK(*id.fingerprint == computeFingerprint(LevelInfo{"Alpha 2", "", ""}, id.sketch));
}

TEST(a_rename_in_a_session_that_never_saved_is_not_recorded_as_one) {
	// the editor was closed without saving: the level on disk still has the old name, and so does the recording
	Fx fx;
	const OpenReport first = fx.session({"Alpha", "", ""}, kObjects);
	Open o = fx.begin({"Alpha", "", ""}, kObjects);
	fx.end(o);  // no onSave
	auto r = rf::open(fx.dir, first.file);
	REQUIRE_OK(r);
	CHECK_EQ(readIdentity(r->tags()).level.name, "Alpha");
}

// ---- crashes -----------------------------------------------------------------------------------------------
TEST(a_session_that_was_cut_off_is_closed_as_recovered_before_the_next_one) {
	Fx fx;
	Open o = fx.begin({"Alpha", "", ""}, kObjects);
	const std::string file = o.rep.file;
	gdtl::Bookmark kept;
	kept.label = "kept";
	CHECK_OK(o.w->appendEvent(gdtl::Event{5000, 0, kept}));
	CHECK_OK(o.w->flush(gdtl::Durability::Device));
	gdtl::Bookmark lost;
	lost.label = "lost";
	CHECK_OK(o.w->appendEvent(gdtl::Event{9000, 0, lost}));  // never flushed
	o.w.reset();
	fx.dir.crashProcess();  // the game died
	fx.restart();

	Open o2 = fx.begin({"Alpha", "", ""}, kObjects);
	CHECK(o2.rep.kind == Decision::Kind::Continue);
	CHECK(o2.rep.recoveredSession);
	CHECK_EQ(o2.rep.file, file);
	fx.end(o2);

	auto r = rf::open(fx.dir, file);
	REQUIRE_OK(r);
	CHECK_OK(r->verify());
	REQUIRE_EQ(r->index().sessions.size(), 2u);
	const auto& s1 = r->index().sessions[0];
	CHECK(s1.hasStart && s1.hasEnd);
	CHECK_EQ(s1.endReason, static_cast<std::uint32_t>(gdtl::SessionEndReason::Recovered));
	CHECK_EQ(s1.durationMs, 5000u);  // the last time the session was known to reach
	const auto events = fu::allEvents(*r);
	bool sawKept = false, sawLost = false;
	for (const auto& e : events)
		if (const auto* b = std::get_if<gdtl::Bookmark>(&e.payload)) {
			sawKept = sawKept || b->label == "kept";
			sawLost = sawLost || b->label == "lost";
		}
	CHECK(sawKept);
	CHECK(!sawLost);
	CHECK(fx.logged(rec::LogLevel::Info, "recovered"));
}

TEST(a_power_cut_loses_nothing_that_was_flushed_with_the_durable_option) {
	Fx fx;
	Open o = fx.begin({"Alpha", "", ""}, kObjects);
	gdtl::Bookmark b;
	b.label = "kept";
	CHECK_OK(o.w->appendEvent(gdtl::Event{5000, 0, b}));
	CHECK_OK(o.w->flush(gdtl::Durability::Device));
	b.label = "only-in-the-os-cache";
	CHECK_OK(o.w->appendEvent(gdtl::Event{7000, 0, b}));
	CHECK_OK(o.w->flush(gdtl::Durability::Os));
	const std::string file = o.rep.file;
	o.w.reset();
	fx.dir.powerLoss();
	fx.restart();
	auto r = rf::open(fx.dir, file);
	REQUIRE_OK(r);
	int bookmarks = 0;
	for (const auto& e : fu::allEvents(*r))
		if (std::holds_alternative<gdtl::Bookmark>(e.payload)) ++bookmarks;
	CHECK_EQ(bookmarks, 1);  // the OS-only flush did not survive; the durable one did
	// and the store carries on from there
	Open o2 = fx.begin({"Alpha", "", ""}, kObjects);
	CHECK(o2.rep.recoveredSession);
	fx.end(o2);
}

TEST(a_half_written_chunk_at_the_end_of_the_file_is_cut_off) {
	Fx fx;
	Open o = fx.begin({"Alpha", "", ""}, kObjects);
	const std::string file = o.rep.file;
	o.w.reset();
	fx.dir.crashProcess();
	{  // the OS had written the first bytes of the next chunk when the machine died
		auto& f = *fx.dir.files.at(file);
		for (int i = 0; i < 41; ++i) f.live.push_back(static_cast<Byte>(0xC3 ^ i));
		f.os = f.durable = f.live;
	}
	fx.restart();
	Open o2 = fx.begin({"Alpha", "", ""}, kObjects);
	CHECK(o2.rep.recoveredSession);
	fx.end(o2);
	auto r = rf::open(fx.dir, file);
	REQUIRE_OK(r);
	CHECK_OK(r->verify());
	CHECK(!r->report().recovered);  // the file is whole again: it has its footer
	CHECK_EQ(r->index().sessions.size(), 2u);
}

TEST(repeated_crashes_never_break_the_recording) {
	Fx fx;
	Rng rng(5);
	std::string file;
	std::uint32_t expectedSessions = 0;
	for (int round = 0; round < 25; ++round) {
		Open o = fx.begin({"Alpha", "", ""}, kObjects);
		if (file.empty()) file = o.rep.file;
		CHECK_EQ(o.rep.file, file);
		++expectedSessions;
		const int events = static_cast<int>(rng.below(6));
		for (int i = 0; i < events; ++i) {
			gdtl::Bookmark b;
			b.label = "r" + std::to_string(round);
			CHECK_OK(o.w->appendEvent(gdtl::Event{static_cast<std::uint64_t>(1000 * (i + 1)), 0, b}));
			if (rng.chance(0.5)) CHECK_OK(o.w->flush(rng.chance(0.5) ? gdtl::Durability::Device : gdtl::Durability::Os));
		}
		switch (rng.below(3)) {
			case 0: fx.end(o); break;                                  // a clean end
			case 1: o.w.reset(); fx.dir.crashProcess(); break;         // the game died
			default: o.w.reset(); fx.dir.powerLoss(); break;           // the machine lost power
		}
		fx.restart();
	}
	auto r = rf::open(fx.dir, file);
	REQUIRE_OK(r);
	CHECK_OK(r->verify());
	CHECK_EQ(r->index().sessions.size(), expectedSessions);
	CHECK_EQ(fx.dir.count(), 1u);
}

// ---- when the disk says no ------------------------------------------------------------------------------------
TEST(a_recording_that_cannot_be_written_is_left_alone_and_a_new_one_is_started) {
	Fx fx;
	const OpenReport first = fx.session({"Alpha", "", ""}, kObjects);
	const Bytes before = fx.dir.bytes(first.file);
	fx.dir.lockedForWrite.insert(first.file);  // another program has it open
	Open o = fx.begin({"Alpha", "", ""}, kObjects);
	CHECK(o.rep.fellBackToNew);
	CHECK(o.rep.kind == Decision::Kind::NewRecording);
	CHECK(o.rep.file != first.file);
	fx.end(o);
	CHECK(fx.dir.bytes(first.file) == before);
	CHECK(fx.logged(rec::LogLevel::Warn, first.file));
	CHECK_EQ(fx.dir.removes, 0u);
}

TEST(a_folder_that_cannot_be_created_or_listed_is_an_error_not_a_crash) {
	{
		Fx fx;
		fx.dir.failEnsure = true;
		auto o = fx.tryBegin({"Alpha", "", ""}, kObjects);
		CHECK_ERR(o, ErrorCode::Io);
	}
	{
		Fx fx;
		fx.dir.failList = true;
		auto o = fx.tryBegin({"Alpha", "", ""}, kObjects);
		CHECK_ERR(o, ErrorCode::Io);
	}
	{
		Fx fx;
		fx.dir.failCreate = true;  // disk full / no permission
		auto o = fx.tryBegin({"Alpha", "", ""}, kObjects);
		CHECK_ERR(o, ErrorCode::Io);
		CHECK_EQ(fx.dir.count(), 0u);
	}
}

TEST(a_new_file_that_cannot_be_written_is_not_left_behind) {
	Fx fx;
	fx.dir.failWritesToNew = true;
	auto o = fx.tryBegin({"Alpha", "", ""}, kObjects);
	CHECK_ERR(o, ErrorCode::Io);
	CHECK_EQ(fx.dir.count(), 0u);  // no empty .gdtl file that the next scan would have to explain
}

TEST(a_name_collision_picks_another_id) {
	mem::MemoryDirectory dir;
	const Bytes same(16, Byte{0x11});
	const Bytes other(16, Byte{0x22});
	ent::SequenceEntropy entropy({same, same, other});
	SessionStore store(dir, entropy, {});
	rec::SessionParams p;
	p.level = {"Alpha", "", ""};
	p.wallClockUnixMs = 1'800'000'000'000;
	// something with the first id's name already exists (not a recording the store would match)
	dir.put(recordingFileName("Alpha", makeUuidV4(*std::make_unique<ent::SequenceEntropy>(std::vector<Bytes>{same}))), Bytes{1, 2, 3});
	auto w = store.openSession(p, gdtl::Snapshot{});
	REQUIRE_OK(w);
	CHECK_EQ(entropy.calls(), 3u);  // two collisions, then a free name
	CHECK_EQ(dir.count(), 2u);
}

TEST(running_out_of_names_is_an_error) {
	mem::MemoryDirectory dir;
	const Bytes same(16, Byte{0x11});
	ent::SequenceEntropy entropy({same});  // a broken random source that never changes
	SessionStore store(dir, entropy, {});
	rec::SessionParams p;
	p.level = {"Alpha", "", ""};
	REQUIRE_OK(store.openSession(p, gdtl::Snapshot{}));  // the first one is free
	p.level = {"Alpha", "", ""};
	rec::SessionParams q;
	q.level = {"Zeta", "", ""};  // a level that does not match, so it needs a new name; its name differs, so the file name does too
	REQUIRE_OK(store.openSession(q, gdtl::Snapshot{}));
	// the same name AND the same id again: no free file name
	mem::MemoryDirectory dir2;
	ent::SequenceEntropy entropy2({same});
	SessionStore store2(dir2, entropy2, {});
	REQUIRE_OK(store2.openSession(p, gdtl::Snapshot{}));
	dir2.files.begin()->second->live.clear();  // the recording is no longer readable, so the next session needs a new file
	dir2.files.begin()->second->os.clear();
	CHECK_ERR(store2.openSession(p, gdtl::Snapshot{}), ErrorCode::Io);
}

// ---- retention ---------------------------------------------------------------------------------------------------
std::uint64_t totalBytes(Fx& fx) {
	std::uint64_t n = 0;
	for (const auto& name : fx.dir.names()) n += fx.dir.bytes(name).size();
	return n;
}

void putLevel(Fx& fx, const char* file, const char* name, int objectCount, std::int64_t ageDays) {
	rf::Spec s;
	s.file = file;
	s.name = name;
	s.objects = rf::levelObjects(objectCount, static_cast<std::uint64_t>(objectCount) * 7 + 1, static_cast<std::uint32_t>(objectCount));
	s.firstStartMs = fx.wall - ageDays * 86'400'000LL;
	rf::put(fx.dir, s);
}

TEST(retention_removes_recordings_of_vanished_levels_first_and_never_the_active_one) {
	Fx fx;
	putLevel(fx, "L1-00000001.gdtl", "L1", 400, 300);  // its level was deleted
	putLevel(fx, "L2-00000002.gdtl", "L2", 300, 200);  // still in the level list
	putLevel(fx, "L3-00000003.gdtl", "L3", 300, 100);  // still in the level list
	putLevel(fx, "L4-00000004.gdtl", "L4", 400, 50);   // its level was deleted
	const std::uint64_t sizeL1 = fx.dir.bytes("L1-00000001.gdtl").size(), sizeL4 = fx.dir.bytes("L4-00000004.gdtl").size();
	fx.cfg.policy.retention.maxTotalBytes = totalBytes(fx) - sizeL1 - sizeL4;
	fx.cfg.policy.retention.minKeep = 1;
	fx.restart();
	Open o = fx.begin({"L5", "", ""}, rf::levelObjects(100, 123, 77), {{"L2", "", ""}, {"L3", "", ""}});
	CHECK((o.rep.deleted == std::vector<std::string>{"L1-00000001.gdtl", "L4-00000004.gdtl"}));
	CHECK(fx.dir.exists("L2-00000002.gdtl"));
	CHECK(fx.dir.exists("L3-00000003.gdtl"));
	CHECK(fx.dir.exists(o.rep.file));
	CHECK(fx.logged(rec::LogLevel::Warn, "deleted the recording L1-00000001.gdtl"));
	CHECK(fx.logged(rec::LogLevel::Warn, "its level no longer exists"));
	fx.end(o);
}

TEST(retention_by_age_keeps_at_least_minKeep) {
	Fx fx;
	for (int i = 0; i < 6; ++i) {
		const std::string file = "L" + std::to_string(i) + "-0000000" + std::to_string(i) + ".gdtl";
		const std::string name = "L" + std::to_string(i);
		putLevel(fx, file.c_str(), name.c_str(), 100 + i, 500 - i * 10);  // all older than a year
	}
	fx.cfg.policy.retention.maxAgeDays = 365;
	fx.cfg.policy.retention.maxTotalBytes = 0;
	fx.cfg.policy.retention.minKeep = 3;
	fx.restart();
	std::vector<LevelInfo> others;
	for (int i = 0; i < 6; ++i) others.push_back({"L" + std::to_string(i), "", ""});
	Open o = fx.begin({"Fresh", "", ""}, rf::levelObjects(100, 5, 600), others);
	// 7 recordings counting the new one; the 4 oldest go, 3 stay (the new one and the two least old)
	CHECK_EQ(o.rep.deleted.size(), 4u);
	CHECK_EQ(fx.dir.count(), 3u);
	CHECK(fx.dir.exists(o.rep.file));
	fx.end(o);
}

TEST(retention_is_off_when_the_policy_says_so) {
	Fx fx;
	putLevel(fx, "L1-00000001.gdtl", "L1", 400, 900);
	fx.cfg.policy.retention.enabled = false;
	fx.cfg.policy.retention.maxTotalBytes = 1;
	fx.cfg.policy.retention.maxAgeDays = 1;
	fx.cfg.policy.retention.minKeep = 0;
	fx.restart();
	Open o = fx.begin({"L2", "", ""}, rf::levelObjects(100, 5, 600));
	CHECK(o.rep.deleted.empty());
	CHECK_EQ(fx.dir.count(), 2u);
}

TEST(retention_never_touches_files_that_are_not_readable_recordings) {
	Fx fx;
	fx.dir.put("junk.gdtl", Bytes(100'000, Byte{0x77}));
	fx.dir.put("notes.txt", Bytes(100'000, Byte{0x78}));
	fx.dir.put("truncated.gdtl", Bytes{});
	putLevel(fx, "L1-00000001.gdtl", "L1", 400, 900);
	fx.cfg.policy.retention.maxTotalBytes = 1;
	fx.cfg.policy.retention.minKeep = 0;
	fx.restart();
	Open o = fx.begin({"L2", "", ""}, rf::levelObjects(100, 5, 600));
	CHECK((o.rep.deleted == std::vector<std::string>{"L1-00000001.gdtl"}));
	CHECK(fx.dir.exists("junk.gdtl"));
	CHECK(fx.dir.exists("notes.txt"));
	CHECK(fx.dir.exists("truncated.gdtl"));
	CHECK_EQ(o.rep.unreadable.size(), 2u);
}

TEST(a_recording_that_cannot_be_deleted_does_not_stop_the_session_or_the_other_deletions) {
	Fx fx;
	putLevel(fx, "L1-00000001.gdtl", "L1", 400, 900);
	putLevel(fx, "L2-00000002.gdtl", "L2", 400, 800);
	fx.dir.undeletable.insert("L1-00000001.gdtl");
	fx.cfg.policy.retention.maxTotalBytes = 1;
	fx.cfg.policy.retention.minKeep = 0;
	fx.restart();
	Open o = fx.begin({"L3", "", ""}, rf::levelObjects(100, 5, 600));
	CHECK((o.rep.deleted == std::vector<std::string>{"L2-00000002.gdtl"}));
	CHECK(fx.dir.exists("L1-00000001.gdtl"));
	CHECK(fx.logged(rec::LogLevel::Warn, "could not delete"));
	fx.end(o);
}

TEST(a_large_recording_is_reported_and_left_whole) {
	Fx fx;
	const OpenReport first = fx.session({"Alpha", "", ""}, kObjects);
	fx.cfg.policy.warnFileBytes = 100;
	fx.restart();
	const Bytes before = fx.dir.bytes(first.file);
	Open o = fx.begin({"Alpha", "", ""}, kObjects);
	CHECK(o.rep.large);
	CHECK(fx.logged(rec::LogLevel::Warn, "nothing is trimmed automatically"));
	fx.end(o);
	CHECK(fx.dir.bytes(first.file).size() > before.size());
}

TEST(the_policy_can_change_between_sessions_and_is_clamped) {
	Fx fx;
	StoragePolicy p;
	p.autosaveIntervalMs = 5;
	fx.store->setPolicy(p);
	CHECK_EQ(fx.store->policy().autosaveIntervalMs, kMinAutosaveMs);
	p.autosaveIntervalMs = 20'000;
	fx.store->setPolicy(p);
	CHECK_EQ(fx.store->policy().autosaveIntervalMs, 20'000u);
}

} // namespace
