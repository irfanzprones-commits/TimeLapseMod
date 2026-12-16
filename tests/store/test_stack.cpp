// Phase 3 tests, part 5: the whole stack (fake editor -> recorder -> pipeline -> session store -> folder).
// This is where the Phase 3 "done when" is checked: rename / copy / import behave correctly, and a crash loses at
// most the autosave interval.
#include <algorithm>
#include <thread>
#include "core/rec/writer_thread.hpp"
#include "stack.hpp"

using namespace ltl;
using namespace ltl::store;
using namespace stack;

namespace {

std::vector<std::string> canon(const gdtl::State& st) { return fake::canonicalObjects(st); }

void editABit(StackRig& rig, Rng& r) {
	FakeEditor& ed = *rig.ed;
	for (int i = 0; i < 4; ++i) {
		ed.placeOne(fake::makeObject(static_cast<std::uint32_t>(1 + r.below(20)), static_cast<float>(r.range(0, 5000)), static_cast<float>(r.range(0, 600))));
		ed.advance(300);
	}
	if (!ed.order.empty()) {
		ed.select({ed.order[r.below(ed.order.size())], ed.order[r.below(ed.order.size())]});
		ed.drag(static_cast<float>(r.range(-60, 60)), 30, 6, 16, true);
	}
	ed.advance(1000);
}

// ---- done when: rename / copy / import behave correctly ------------------------------------------------------------
TEST(stack_rename_copy_and_import_end_to_end) {
	StackRig rig;
	rig.boot();
	Rng r(3);
	const auto base = rf::levelObjects(60, 3);

	// 1. "Alpha": the first session creates the recording
	REQUIRE(rig.open({"Alpha", "id-a", ""}, {}, base));
	editABit(rig, r);
	rig.close(true);
	const OpenReport first = rig.storeObj->lastOpen();
	CHECK(first.kind == Decision::Kind::NewRecording);
	const std::string fileA = first.file;
	const auto savedAlpha = rig.objects();
	CHECK(canon(replayLastSession(rig.dir, fileA)) == rig.ed->canonicalObjects());

	// 2. rename "Alpha" -> "Beta" (same game id): the same recording continues, in the same game process
	rig.newEditor();
	REQUIRE(rig.open({"Beta", "id-a", ""}, {}, savedAlpha));
	{
		const OpenReport o = rig.storeObj->lastOpen();
		CHECK(o.kind == Decision::Kind::Continue);
		CHECK(o.renamed);
		CHECK_EQ(o.file, fileA);
		CHECK_EQ(o.sessionsBefore, 1u);
	}
	editABit(rig, r);
	rig.close(true);
	CHECK(canon(replayLastSession(rig.dir, fileA)) == rig.ed->canonicalObjects());
	const auto savedBeta = rig.objects();
	CHECK_EQ(rig.dir.count(), 1u);

	// 3. copy "Beta" -> "Beta Copy" while "Beta" exists (the game gives the copy its own id): a new recording whose
	//    parent is the original's, and the original's file is not touched while the copy is recorded
	const Bytes alphaBefore = rig.dir.bytes(fileA);
	rig.newEditor();
	REQUIRE(rig.open({"Beta Copy", "id-b", ""}, {{"Beta", "id-a", ""}}, savedBeta));
	const OpenReport copy = rig.storeObj->lastOpen();
	CHECK(copy.kind == Decision::Kind::NewRecording);
	CHECK(copy.relation == Relation::CopyOf);
	CHECK(copy.file != fileA);
	CHECK_EQ(copy.parent, first.id);
	editABit(rig, r);
	rig.close(true);
	CHECK(rig.dir.bytes(fileA) == alphaBefore);
	CHECK(canon(replayLastSession(rig.dir, copy.file)) == rig.ed->canonicalObjects());
	const auto savedCopy = rig.objects();

	// 4. the game is restarted; each level finds its own recording again
	rig.boot();
	REQUIRE(rig.open({"Beta", "id-a", ""}, {{"Beta Copy", "id-b", ""}}, savedBeta));
	CHECK_EQ(rig.storeObj->lastOpen().file, fileA);
	editABit(rig, r);
	rig.close(true);
	const auto betaAgain = rig.objects();
	rig.newEditor();
	REQUIRE(rig.open({"Beta Copy", "id-b", ""}, {{"Beta", "id-a", ""}}, savedCopy));
	CHECK_EQ(rig.storeObj->lastOpen().file, copy.file);
	rig.close(true);

	// 5. an import of "Beta" (a .gmd shared by a friend: same name and objects, another game id): its own recording
	rig.newEditor();
	REQUIRE(rig.open({"Beta", "id-imported", ""}, {{"Beta", "id-a", ""}, {"Beta Copy", "id-b", ""}}, betaAgain));
	const OpenReport imported = rig.storeObj->lastOpen();
	CHECK(imported.kind == Decision::Kind::NewRecording);
	CHECK_EQ(imported.parent, first.id);
	CHECK(imported.file != fileA && imported.file != copy.file);
	rig.close(true);

	// the folder: three recordings, nothing mixed
	CHECK_EQ(rig.dir.count(), 3u);
	for (const std::string& f : {fileA, copy.file, imported.file}) {
		auto rd = rf::open(rig.dir, f);
		REQUIRE_OK(rd);
		CHECK_OK(rd->verify());
	}
	auto ra = rf::open(rig.dir, fileA);
	REQUIRE_OK(ra);
	CHECK_EQ(ra->index().sessions.size(), 3u);
	auto rc = rf::open(rig.dir, copy.file);
	REQUIRE_OK(rc);
	CHECK_EQ(rc->index().sessions.size(), 2u);
}

TEST(stack_rename_copy_and_import_without_any_game_id) {
	// The worst case for the matching: the game gives no id. Names and objects alone must still sort it out.
	StackRig rig;
	rig.boot();
	Rng r(4);
	const auto base = rf::levelObjects(80, 9);
	REQUIRE(rig.open({"Alpha", "", ""}, {}, base));
	editABit(rig, r);
	rig.close(true);
	const std::string fileA = rig.storeObj->lastOpen().file;
	const auto saved = rig.objects();

	rig.newEditor();  // rename
	REQUIRE(rig.open({"Alpha v2", "", ""}, {}, saved));
	CHECK_EQ(rig.storeObj->lastOpen().file, fileA);
	CHECK(rig.storeObj->lastOpen().renamed);
	rig.close(true);

	rig.newEditor();  // copy of the renamed level
	REQUIRE(rig.open({"Alpha v2 (copy)", "", ""}, {{"Alpha v2", "", ""}}, saved));
	CHECK(rig.storeObj->lastOpen().kind == Decision::Kind::NewRecording);
	CHECK(rig.storeObj->lastOpen().file != fileA);
	CHECK(!rig.storeObj->lastOpen().parent.empty());
	rig.close(true);

	rig.newEditor();  // a different level that reuses the name "Alpha": no parent, its own recording
	REQUIRE(rig.open({"Alpha", "", ""}, {{"Alpha v2", "", ""}, {"Alpha v2 (copy)", "", ""}}, rf::levelObjects(80, 1234, 700)));
	CHECK(rig.storeObj->lastOpen().kind == Decision::Kind::NewRecording);
	CHECK(rig.storeObj->lastOpen().parent.empty());
	rig.close(true);
	CHECK_EQ(rig.dir.count(), 3u);
}

// ---- done when: a crash loses at most the autosave interval -----------------------------------------------------------
struct CrashCase {
	std::uint64_t seed;
	std::uint64_t intervalMs;
	bool powerCut;
	bool durable;
};

// Runs the scenario twice: once to the end (the reference) and once cut short by a crash at a random moment.
// Returns false (after reporting) if the recording violates the guarantee.
void checkCrashCase(const CrashCase& c) {
	const auto configure = [&](StackRig& rig) {
		rig.scfg.policy.autosaveIntervalMs = c.intervalMs;
		rig.scfg.policy.durableAutosave = c.durable;
		rig.boot();
	};
	const auto base = rf::levelObjects(40, c.seed);

	// the reference: no crash
	StackRig ref;
	configure(ref);
	REQUIRE(ref.open({"Alpha", "", ""}, {}, base));
	scenario(ref, c.seed, 80);
	ref.advance(3000);
	ref.close(true);
	const std::string file = ref.storeObj->lastOpen().file;
	auto refReader = rf::open(ref.dir, file);
	REQUIRE_OK(refReader);
	const auto refEvents = fu::allEvents(*refReader);
	const std::uint64_t total = ref.clock.steadyMs() - ref.sessionStartSteady;
	REQUIRE(total > 4000);

	// the crashed run: the same session, killed at a random time
	Rng pick(c.seed * 77 + 5);
	StackRig b;
	configure(b);
	const std::uint64_t crashOffset = 500 + pick.below(total - 1000);
	b.crashAtSteadyMs = b.clock.steadyMs() + crashOffset;
	REQUIRE(b.open({"Alpha", "", ""}, {}, base));
	bool crashed = false;
	try {
		scenario(b, c.seed, 80);
		b.advance(3000);
	} catch (const Crash&) {
		crashed = true;
	}
	CHECK(crashed);
	const std::uint64_t crashAt = b.clock.steadyMs();
	const std::uint64_t appendedAtCrash = b.sink.appendedBy(crashAt);
	const std::uint64_t mustSurvive = b.sink.appendedBy(crashAt > c.intervalMs + 2 ? crashAt - c.intervalMs - 2 : 0);
	b.crash(c.powerCut);

	REQUIRE_EQ(b.dir.count(), 1u);
	auto r = rf::open(b.dir, file);
	REQUIRE_OK(r);
	CHECK_OK(r->verify());
	const auto events = fu::allEvents(*r);
	const std::size_t survivingSessions = r->index().sessions.size();
	// what survived is exactly the beginning of what happened: never reordered, never invented
	REQUIRE(events.size() <= refEvents.size());
	CHECK(fu::sameEvents(events, refEvents, events.size()));
	CHECK(events.size() <= appendedAtCrash);
	if (c.durable || !c.powerCut) {
		// the guarantee: everything appended more than one autosave interval before the crash is there
		if (events.size() < mustSurvive) {
			th::report(__FILE__, __LINE__, "seed " + std::to_string(c.seed) + " interval " + std::to_string(c.intervalMs) +
				(c.powerCut ? " power cut" : " process crash") + ": " + std::to_string(events.size()) + " events survived, at least " +
				std::to_string(mustSurvive) + " were appended more than the interval before the crash (crash at " +
				std::to_string(crashAt - b.sessionStartSteady) + " ms, " + std::to_string(appendedAtCrash) + " appended)");
		}
		CHECK(events.size() >= mustSurvive);
	}
	// and the recording can be continued: the next session closes the cut-off one and goes on
	b.boot();
	REQUIRE(b.open({"Alpha", "", ""}, {}, base));  // the level as it was last saved
	CHECK_EQ(b.storeObj->lastOpen().file, file);
	b.close(true);
	auto r2 = rf::open(b.dir, file);
	REQUIRE_OK(r2);
	CHECK_OK(r2->verify());
	CHECK(!r2->report().recovered);
	CHECK_EQ(r2->index().sessions.size(), survivingSessions + 1);  // the cut-off session (if any survived) plus the new one
	CHECK(canon(replayLastSession(b.dir, file)) == b.ed->canonicalObjects());
}

TEST(stack_a_process_crash_loses_at_most_the_autosave_interval) {
	for (std::uint64_t seed = 1; seed <= 40; ++seed) {
		checkCrashCase({seed, 5000, false, true});
		if (th::failures() != 0) break;
	}
}

TEST(stack_a_power_cut_loses_at_most_the_autosave_interval_with_the_durable_autosave) {
	for (std::uint64_t seed = 1; seed <= 40; ++seed) {
		checkCrashCase({seed, 5000, true, true});
		if (th::failures() != 0) break;
	}
}

TEST(stack_the_bound_follows_the_autosave_interval_setting) {
	for (std::uint64_t interval : {1000ull, 2500ull, 20000ull}) {
		for (std::uint64_t seed = 100; seed < 112; ++seed) {
			checkCrashCase({seed, interval, seed % 2 == 0, true});
			if (th::failures() != 0) return;
		}
	}
}

TEST(stack_without_the_durable_autosave_a_process_crash_is_still_bounded_and_a_power_cut_leaves_a_valid_file) {
	for (std::uint64_t seed = 200; seed < 215; ++seed) {
		checkCrashCase({seed, 5000, false, false});  // process crash: the same bound
		if (th::failures() != 0) return;
		checkCrashCase({seed, 5000, true, false});   // power cut: no bound (the OS cache is lost), but the file stays valid
		if (th::failures() != 0) return;
	}
}

TEST(stack_a_power_cut_in_a_later_session_keeps_the_earlier_sessions_without_the_durable_autosave) {
	StackRig rig;
	rig.scfg.policy.durableAutosave = false;
	rig.boot();
	Rng r(8);
	REQUIRE(rig.open({"Alpha", "", ""}, {}, rf::levelObjects(40, 8)));
	editABit(rig, r);
	rig.close(true);
	const std::string file = rig.storeObj->lastOpen().file;
	const auto saved = rig.objects();
	const auto firstSessionEvents = [&] {
		auto rd = rf::open(rig.dir, file);
		REQUIRE_OK(rd);
		return fu::allEvents(*rd).size();
	}();

	rig.newEditor();
	REQUIRE(rig.open({"Alpha", "", ""}, {}, saved));
	editABit(rig, r);
	rig.crash(true);  // power cut in the middle of the second session

	auto rd = rf::open(rig.dir, file);
	REQUIRE_OK(rd);
	CHECK_OK(rd->verify());
	CHECK(fu::allEvents(*rd).size() >= firstSessionEvents);  // the first session is intact
	// the recording carries on
	rig.boot();
	REQUIRE(rig.open({"Alpha", "", ""}, {}, saved));
	rig.close(true);
	auto again = rf::open(rig.dir, file);
	REQUIRE_OK(again);
	CHECK_OK(again->verify());
	CHECK_EQ(rig.dir.count(), 1u);
}

TEST(stack_a_crash_then_the_next_session_replays_to_the_editor) {
	StackRig rig;
	rig.boot();
	Rng r(5);
	REQUIRE(rig.open({"Alpha", "", ""}, {}, rf::levelObjects(50, 5)));
	editABit(rig, r);
	rig.ed->save();
	const auto saved = rig.objects();
	editABit(rig, r);  // work that the crash takes away from the editor (it was never saved) but not from the recording
	rig.advance(7000);
	rig.crash(false);

	rig.boot();
	REQUIRE(rig.open({"Alpha", "", ""}, {}, saved));
	CHECK(rig.storeObj->lastOpen().recoveredSession);
	editABit(rig, r);
	rig.close(true);
	const std::string file = rig.storeObj->lastOpen().file;
	CHECK(canon(replayLastSession(rig.dir, file)) == rig.ed->canonicalObjects());
	auto rd = rf::open(rig.dir, file);
	REQUIRE_OK(rd);
	REQUIRE_EQ(rd->index().sessions.size(), 2u);
	CHECK_EQ(rd->index().sessions[0].endReason, static_cast<std::uint32_t>(gdtl::SessionEndReason::Recovered));
	CHECK_EQ(rd->index().sessions[1].endReason, static_cast<std::uint32_t>(gdtl::SessionEndReason::SavedAndExited));
	// the first session kept the work done before the crash, including what was never saved
	CHECK(rd->index().sessions[0].eventCount > 10u);
}

// ---- the cadence of the autosave ------------------------------------------------------------------------------------------
std::uint64_t flushesAfterSteadyEditing(std::uint64_t intervalMs, bool quiet) {
	StackRig rig;
	rig.scfg.policy.autosaveIntervalMs = intervalMs;
	rig.boot();
	Rng r(2);
	REQUIRE(rig.open({"Alpha", "", ""}, {}, rf::levelObjects(30, 2)));
	const std::uint64_t before = rig.pipeline->counters().flushes;
	for (int second = 0; second < 60; ++second) {
		if (!quiet) rig.ed->placeOne(fake::makeObject(static_cast<std::uint32_t>(1 + r.below(20)), static_cast<float>(r.range(0, 5000)), static_cast<float>(r.range(0, 600))));
		rig.advance(1000);
	}
	return rig.pipeline->counters().flushes - before;
}

TEST(stack_autosave_flushes_about_once_per_interval_and_never_when_nothing_changed) {
	const auto five = flushesAfterSteadyEditing(5000, false);
	CHECK(five >= 10 && five <= 14);   // 60 s of steady edits: one flush per ~5 s
	const auto twenty = flushesAfterSteadyEditing(20000, false);
	CHECK(twenty >= 2 && twenty <= 4);
	CHECK_EQ(flushesAfterSteadyEditing(5000, true), 0u);  // an idle editor costs the disk nothing
}

TEST(stack_the_durable_autosave_syncs_to_the_device_and_the_plain_one_does_not) {
	for (bool durable : {true, false}) {
		StackRig rig;
		rig.scfg.policy.durableAutosave = durable;
		rig.boot();
		Rng r(2);
		REQUIRE(rig.open({"Alpha", "", ""}, {}, rf::levelObjects(30, 2)));
		const auto& f = *rig.dir.files.begin()->second;
		const std::uint64_t syncsAtStart = f.syncs;
		for (int second = 0; second < 30; ++second) {
			rig.ed->placeOne(fake::makeObject(static_cast<std::uint32_t>(1 + r.below(20)), static_cast<float>(r.range(0, 5000)), 15));
			rig.advance(1000);
		}
		if (durable) CHECK(f.syncs >= syncsAtStart + 4);
		else CHECK_EQ(f.syncs, syncsAtStart);
		CHECK(f.flushes >= 5u);  // either way the operating system gets the data
	}
}

// ---- the same thing behind the real writer thread (also run under ThreadSanitizer) ----------------------------------------
TEST(stack_the_store_works_behind_the_real_writer_thread) {
	rec::ManualClock clock;
	mem::MemoryDirectory dir;  // only the writer thread touches it while it runs; this thread reads it after stop()
	ent::CounterEntropy entropy{21};
	std::mutex logMu;
	std::vector<std::string> logLines;
	SessionStoreConfig scfg;
	scfg.writer.maxEventsPerChunk = 64;
	const auto log = [&](rec::LogLevel, const std::string& s) { std::lock_guard<std::mutex> g(logMu); logLines.push_back(s); };
	auto st = std::make_shared<SessionStore>(dir, entropy, scfg, log);
	rec::WriterThreadConfig wc;
	wc.maxWaitMs = 5;
	rec::PipelineConfig pc;
	pc.flushIntervalMs = 1000;
	rec::WriterThread wt(wc, pc, st, clock, log);
	REQUIRE(wt.start());

	struct Level { const char* name; const char* id; };
	const Level sessions[] = {{"Alpha", "id-a"}, {"Alpha", "id-a"}, {"Beta", "id-a"}, {"Beta", "id-a"}};  // the 3rd: renamed
	std::vector<gdtl::ObjectRecord> saved = rf::levelObjects(50, 6);
	std::vector<std::string> finalCanon;
	std::string file;
	for (const Level& lv : sessions) {
		fake::FakeEditor ed;
		ed.clock = &clock;
		ed.level = LevelInfo{lv.name, lv.id, ""};
		rec::Recorder recorder(rec::RecorderConfig{}, ed, wt, clock, ed.armFn());
		ed.R = &recorder;
		for (const auto& o : saved) ed.spawn(o);
		REQUIRE(recorder.beginSession());
		Rng r(77);
		for (int a = 0; a < 60; ++a) {
			switch (r.below(6)) {
				case 0: case 1: ed.placeOne(fake::makeObject(static_cast<std::uint32_t>(1 + r.below(20)), static_cast<float>(r.range(0, 5000)), static_cast<float>(r.range(0, 600)))); break;
				case 2: if (!ed.order.empty()) ed.select({ed.order[r.below(ed.order.size())]}); break;
				case 3: ed.drag(static_cast<float>(r.range(-60, 60)), 15, 4, 16, true); break;
				case 4: ed.save(); break;
				default: ed.advance(static_cast<std::uint64_t>(r.range(1, 1500))); break;
			}
		}
		ed.advance(1500);
		ed.save();
		recorder.endSession(gdtl::SessionEndReason::SavedAndExited);
		wt.sync();
		file = st->lastOpen().file;  // the store's report is guarded by its own mutex
		saved.clear();
		for (fake::Handle h : ed.order) {
			auto rec = ed.objs.at(h).rec;
			rec.rid = 0;
			saved.push_back(rec);
		}
		finalCanon = ed.canonicalObjects();
	}
	wt.stop();
	REQUIRE_EQ(dir.count(), 1u);  // one level, renamed once: one file
	CHECK_EQ(dir.names()[0], file);
	CHECK(canon(replayLastSession(dir, file)) == finalCanon);
	auto rd = rf::open(dir, file);
	REQUIRE_OK(rd);
	CHECK_EQ(rd->index().sessions.size(), 4u);
	CHECK_EQ(readIdentity(rd->tags()).level.name, "Beta");
}

} // namespace
