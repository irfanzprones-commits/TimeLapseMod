// Phase 2 tests: the writer-side pipeline (src/core/rec/pipeline.*): messages in, .gdtl events and
// keyframes out. Driven directly with messages (no recorder, no editor).
#include "fake_editor.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace ltl::rec;

namespace {

ObjectRecord mkrec(ObjectId rid, std::uint32_t key, float x, float y) {
	ObjectRecord r;
	r.rid = rid;
	r.key = key;
	r.x = x;
	r.y = y;
	return r;
}

struct PRig {
	ManualClock clock;
	std::shared_ptr<MemoryFileState> file = std::make_shared<MemoryFileState>();
	std::unique_ptr<Pipeline> pipe;
	int factoryCalls = 0;
	std::vector<std::string> logs;

	explicit PRig(PipelineConfig cfg = {}) {
		auto st = file;
		pipe = std::make_unique<Pipeline>(
			cfg,
			[this, st](const ltl::rec::SessionParams&) -> Result<std::unique_ptr<Writer>> {
				++factoryCalls;
				return Writer::create(std::make_unique<MemoryFile>(st), fu::testHeader());
			},
			clock, [this](LogLevel, const std::string& s) { logs.push_back(s); });
	}

	msg::BeginSession begin(int objects = 3) {
		msg::BeginSession b;
		b.at = clock.steadyMs();
		b.params.wallClockUnixMs = clock.wallUnixMs();
		b.params.gdVersion = 2091;
		b.params.modVersion = "t";
		for (int i = 1; i <= objects; ++i) b.initial.objects.push_back(mkrec(static_cast<ObjectId>(i), 1, 15.0f * static_cast<float>(i), 15));
		b.initial.nextRid = static_cast<ObjectId>(objects + 1);
		b.initial.settings.push_back(SettingEntry{"kA1", "1", false});
		return b;
	}
	msg::Edit edit() {
		msg::Edit e;
		e.at = clock.steadyMs();
		return e;
	}
	void send(Message m) { pipe->process(std::move(m)); }
	void end(SessionEndReason r = SessionEndReason::SavedAndExited) { send(msg::EndSession{clock.steadyMs(), clock.wallUnixMs(), r}); }
	fake::Replay replay() { return fake::replayFile(file); }
};

msg::Observed observed(ObjectRecord r, CreateOrigin o = CreateOrigin::Placed) {
	msg::Observed x;
	x.record = std::move(r);
	x.origin = o;
	return x;
}

template <class T>
const T* firstOf(const std::vector<Event>& events) {
	for (const Event& e : events)
		if (const T* p = std::get_if<T>(&e.payload)) return p;
	return nullptr;
}

} // namespace

TEST(pipeline_edit_becomes_events_in_a_fixed_order) {
	PRig rig;
	rig.send(rig.begin(5));
	rig.clock.advance(100);
	msg::Edit e = rig.edit();
	e.action = 42;
	e.undoSteps = 1;
	e.gone = {2};
	e.observed.push_back(observed(mkrec(6, 9, 100, 100), CreateOrigin::Pasted));       // new
	ObjectRecord moved = mkrec(1, 1, 45, 15);                                           // x changed only
	e.observed.push_back(observed(moved));
	ObjectRecord grouped = mkrec(3, 1, 45, 15);                                         // group list added
	grouped.props.push_back(Prop{57, std::vector<std::int64_t>{4, 5}});
	e.observed.push_back(observed(grouped));
	e.settings = std::vector<SettingEntry>{SettingEntry{"kA1", "2", false}};
	rig.send(std::move(e));
	rig.end();
	const fake::Replay rp = rig.replay();
	// SessionStart, UndoApplied, ObjectsDeleted, ObjectsCreated, ObjectsTransformed, ObjectsPropertyChanged, LevelSettingsChanged, SessionEnd
	REQUIRE_EQ(rp.events.size(), 8u);
	CHECK(std::holds_alternative<SessionStart>(rp.events[0].payload));
	CHECK(std::holds_alternative<UndoApplied>(rp.events[1].payload));
	CHECK(std::holds_alternative<ObjectsDeleted>(rp.events[2].payload));
	CHECK(std::holds_alternative<ObjectsCreated>(rp.events[3].payload));
	CHECK(std::holds_alternative<ObjectsTransformed>(rp.events[4].payload));
	CHECK(std::holds_alternative<ObjectsPropertyChanged>(rp.events[5].payload));
	CHECK(std::holds_alternative<LevelSettingsChanged>(rp.events[6].payload));
	CHECK(std::holds_alternative<SessionEnd>(rp.events[7].payload));
	for (std::size_t i = 1; i <= 6; ++i) CHECK_EQ(rp.events[i].action, 42u);
	CHECK_EQ(rp.events[1].t, 100u);
	const auto* created = firstOf<ObjectsCreated>(rp.events);
	CHECK(created->origin == CreateOrigin::Pasted);
	const auto* tr = firstOf<ObjectsTransformed>(rp.events);
	CHECK_EQ(tr->columns, col::kX);  // only what changed
	REQUIRE_EQ(tr->objects.size(), 1u);
	const auto* pc = firstOf<ObjectsPropertyChanged>(rp.events);
	CHECK_EQ(pc->columns, col::kProps);
	REQUIRE_EQ(pc->objects.size(), 1u);
	REQUIRE_EQ(pc->objects[0].props.size(), 1u);
	CHECK_EQ(pc->objects[0].props[0].key, 57u);
	// the replay is the state the messages described
	CHECK_EQ(rp.finalState.objects.size(), 5u);  // 5 - 1 deleted + 1 created
	CHECK(rp.finalState.objects.count(2) == 0);
	CHECK(rp.finalState.objects.count(6) == 1);
	CHECK_EQ(rp.finalState.settings.at("kA1"), "2");
	CHECK_EQ(rig.pipe->counters().objectsCreated, 1u);
	CHECK_EQ(rig.pipe->counters().objectsDeleted, 1u);
	CHECK_EQ(rig.pipe->counters().objectsTransformed, 1u);
	CHECK_EQ(rig.pipe->counters().objectsPropertyChanged, 1u);
}

TEST(pipeline_a_batch_with_one_event_has_no_action_id) {
	PRig rig;
	rig.send(rig.begin());
	msg::Edit e = rig.edit();
	e.action = 7;
	e.gone = {1};
	rig.send(std::move(e));
	rig.end();
	const fake::Replay rp = rig.replay();
	for (const Event& ev : rp.events)
		if (std::holds_alternative<ObjectsDeleted>(ev.payload)) CHECK_EQ(ev.action, 0u);
}

TEST(pipeline_an_unchanged_observation_writes_nothing) {
	PRig rig;
	rig.send(rig.begin());
	msg::Edit e = rig.edit();
	e.observed.push_back(observed(mkrec(1, 1, 15, 15)));  // identical to the snapshot
	e.gone = {99};                                      // never existed
	rig.send(std::move(e));
	CHECK_EQ(rig.pipe->counters().emptyBatches, 1u);
	CHECK_EQ(rig.pipe->counters().events, 1u);  // just SessionStart
	rig.end();
	rig.replay();
}

TEST(pipeline_big_batches_are_split_into_events_of_one_action) {
	PipelineConfig cfg;
	cfg.maxRecordsPerEvent = 10;
	PRig rig(cfg);
	rig.send(rig.begin(0));
	msg::Edit e = rig.edit();
	e.action = 5;
	for (ObjectId i = 1; i <= 25; ++i) e.observed.push_back(observed(mkrec(i, 1, static_cast<float>(i), 0)));
	rig.send(std::move(e));
	rig.end();
	const fake::Replay rp = rig.replay();
	REQUIRE_EQ(fake::countEvents<ObjectsCreated>(rp.events), 3u);
	for (const Event& ev : rp.events)
		if (const auto* c = std::get_if<ObjectsCreated>(&ev.payload)) {
			CHECK(c->objects.size() <= 10u);
			CHECK_EQ(ev.action, 5u);
		}
	CHECK_EQ(rp.finalState.objects.size(), 25u);
}

TEST(pipeline_an_object_deleted_in_the_batch_is_not_also_written) {
	PRig rig;
	rig.send(rig.begin(3));
	msg::Edit e = rig.edit();
	e.gone = {2};
	e.observed.push_back(observed(mkrec(2, 1, 999, 999)));  // observed AND gone: gone wins
	rig.send(std::move(e));
	rig.end();
	const fake::Replay rp = rig.replay();
	CHECK_EQ(fake::countEvents<ObjectsTransformed>(rp.events), 0u);
	CHECK(rp.finalState.objects.count(2) == 0);
}

TEST(pipeline_the_last_observation_of_an_object_counts) {
	PRig rig;
	rig.send(rig.begin(3));
	msg::Edit e = rig.edit();
	e.observed.push_back(observed(mkrec(1, 1, 100, 15)));
	e.observed.push_back(observed(mkrec(1, 1, 200, 15)));
	rig.send(std::move(e));
	rig.end();
	const fake::Replay rp = rig.replay();
	CHECK_EQ(rp.finalState.objects.at(1).x, 200.0f);
	const auto* tr = firstOf<ObjectsTransformed>(rp.events);
	REQUIRE(tr != nullptr);
	CHECK_EQ(tr->objects.size(), 1u);
}

TEST(pipeline_a_complete_membership_list_deletes_what_is_missing) {
	PRig rig;
	rig.send(rig.begin(6));
	msg::Edit e = rig.edit();
	e.present = std::vector<ObjectId>{1, 3, 5, 6};
	rig.send(std::move(e));
	rig.end();
	const fake::Replay rp = rig.replay();
	std::vector<ObjectId> ids;
	for (const auto& [rid, o] : rp.finalState.objects) ids.push_back(rid);
	CHECK((ids == std::vector<ObjectId>{1, 3, 5, 6}));
	const auto* d = firstOf<ObjectsDeleted>(rp.events);
	REQUIRE(d != nullptr);
	CHECK((d->ids == std::vector<ObjectId>{2, 4}));
}

TEST(pipeline_event_times_are_session_relative_and_never_go_back) {
	PRig rig;
	rig.clock.set(50'000);
	rig.send(rig.begin(2));
	rig.clock.advance(1000);
	msg::Edit e1 = rig.edit();
	e1.gone = {1};
	rig.send(std::move(e1));
	msg::Edit e2 = rig.edit();
	e2.at = 50'500;  // older than the previous edit
	e2.gone = {2};
	rig.send(std::move(e2));
	rig.end();
	const fake::Replay rp = rig.replay();
	REQUIRE(rp.events.size() >= 4);
	CHECK_EQ(rp.events[0].t, 0u);  // SessionStart
	std::uint64_t prev = 0;
	for (const Event& ev : rp.events) {
		CHECK(ev.t >= prev);
		prev = ev.t;
	}
	CHECK_EQ(rp.events[1].t, 1000u);
	CHECK_EQ(rp.events[2].t, 1000u);  // clamped up, not backwards
}

TEST(pipeline_keyframes_follow_the_event_count_and_the_active_time) {
	PipelineConfig cfg;
	cfg.keyframeEveryEvents = 5;
	cfg.keyframeEveryActiveMs = 10'000;
	PRig rig(cfg);
	rig.send(rig.begin(2));
	for (ObjectId i = 10; i < 22; ++i) {
		msg::Edit e = rig.edit();
		e.observed.push_back(observed(mkrec(i, 1, static_cast<float>(i), 0)));
		rig.send(std::move(e));
	}
	// active time: a long gap between two events counts as active
	rig.clock.advance(11'000);
	msg::Edit slow = rig.edit();
	slow.observed.push_back(observed(mkrec(100, 1, 1, 1)));
	rig.send(std::move(slow));
	// but a pause is not active time
	rig.send(msg::Pause{rig.clock.steadyMs(), rig.clock.wallUnixMs(), PauseReason::Manual});
	rig.clock.advance(60'000);
	rig.send(msg::Resume{rig.clock.steadyMs(), rig.clock.wallUnixMs()});
	msg::Edit after = rig.edit();
	after.observed.push_back(observed(mkrec(101, 1, 2, 2)));
	rig.send(std::move(after));
	rig.end();
	const fake::Replay rp = rig.replay();
	std::size_t byCount = 0, byTime = 0;
	for (const Keyframe& kf : rp.keyframes) {
		byCount += kf.reason == KeyframeReason::EventCount;
		byTime += kf.reason == KeyframeReason::Interval;
	}
	CHECK(byCount >= 2u);
	CHECK_EQ(byTime, 1u);  // the 11 s gap; the 60 s pause did not count
}

TEST(pipeline_no_scheduled_keyframe_while_paused) {
	PipelineConfig cfg;
	cfg.keyframeEveryEvents = 2;
	PRig rig(cfg);
	rig.send(rig.begin(1));
	rig.send(msg::Pause{rig.clock.steadyMs(), rig.clock.wallUnixMs(), PauseReason::Playtest});
	const std::uint64_t before = rig.pipe->counters().keyframes;
	for (ObjectId i = 10; i < 20; ++i) {
		msg::Edit e = rig.edit();
		e.observed.push_back(observed(mkrec(i, 1, static_cast<float>(i), 0)));
		rig.send(std::move(e));
	}
	CHECK_EQ(rig.pipe->counters().keyframes, before);
	rig.send(msg::Resume{rig.clock.steadyMs(), rig.clock.wallUnixMs()});
	rig.end();
	rig.replay();
}

TEST(pipeline_pause_and_resume_write_events_only_when_the_state_changes) {
	PRig rig;
	rig.send(rig.begin(1));
	rig.send(msg::Resume{rig.clock.steadyMs(), rig.clock.wallUnixMs()});  // not paused: nothing
	rig.send(msg::Pause{rig.clock.steadyMs(), rig.clock.wallUnixMs(), PauseReason::Manual});
	rig.send(msg::Pause{rig.clock.steadyMs(), rig.clock.wallUnixMs(), PauseReason::Idle});  // already paused: nothing
	rig.send(msg::Resume{rig.clock.steadyMs(), rig.clock.wallUnixMs()});
	rig.end();
	const fake::Replay rp = rig.replay();
	CHECK_EQ(fake::countEvents<RecordingPaused>(rp.events), 1u);
	CHECK_EQ(fake::countEvents<RecordingResumed>(rp.events), 1u);
}

TEST(pipeline_flush_cadence_follows_the_interval) {
	PipelineConfig cfg;
	cfg.flushIntervalMs = 5000;
	PRig rig(cfg);
	rig.send(rig.begin(2));
	CHECK_EQ(rig.pipe->msUntilFlushDue(), std::numeric_limits<std::uint64_t>::max());  // the start was flushed: nothing waits
	const std::uint64_t flushesAtStart = rig.pipe->counters().flushes;
	rig.clock.advance(1000);
	msg::Edit e = rig.edit();
	e.gone = {1};
	rig.send(std::move(e));
	CHECK(rig.pipe->msUntilFlushDue() <= 5000u);
	CHECK(rig.pipe->msUntilFlushDue() > 3000u);
	rig.pipe->flushIfDue();  // too early
	CHECK_EQ(rig.pipe->counters().flushes, flushesAtStart);
	rig.clock.advance(4500);
	CHECK_EQ(rig.pipe->msUntilFlushDue(), 0u);
	rig.pipe->flushIfDue();
	CHECK_EQ(rig.pipe->counters().flushes, flushesAtStart + 1);
	CHECK_EQ(rig.pipe->msUntilFlushDue(), std::numeric_limits<std::uint64_t>::max());
}

TEST(pipeline_a_crash_after_a_flush_loses_nothing_that_was_flushed) {
	PipelineConfig cfg;
	cfg.flushIntervalMs = 1000;
	PRig rig(cfg);
	rig.send(rig.begin(4));
	rig.clock.advance(500);
	msg::Edit e = rig.edit();
	e.gone = {1, 2};
	rig.send(std::move(e));
	rig.clock.advance(1000);
	rig.pipe->flushIfDue();
	// the process dies here: no EndSession, no close
	MemoryFile mf(rig.file);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	CHECK(r->report().recovered);
	const auto events = fu::allEvents(*r);
	CHECK_EQ(fake::countEvents<ObjectsDeleted>(events), 1u);
	std::vector<Keyframe> kfs;
	for (auto chunk : r->keyframeChunks()) kfs.push_back(*r->readKeyframe(chunk));
	REQUIRE(!kfs.empty());
	CHECK_EQ(kfs.front().snapshot.objects.size(), 4u);
}

TEST(pipeline_ending_a_session_writes_a_keyframe_then_the_end_and_closes_the_file) {
	PRig rig;
	rig.send(rig.begin(3));
	msg::Edit e = rig.edit();
	e.gone = {3};
	rig.send(std::move(e));
	rig.end(SessionEndReason::ExitedWithoutSaving);
	CHECK(!rig.pipe->sessionOpen());
	MemoryFile mf(rig.file);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	CHECK(r->report().usedFooter);  // a footer: the file was closed cleanly
	const fake::Replay rp = rig.replay();
	REQUIRE(rp.keyframes.size() == 2);
	CHECK(rp.keyframes.back().reason == KeyframeReason::SessionEnd);
	CHECK_EQ(rp.keyframes.back().snapshot.objects.size(), 2u);  // reflects the deletion
	CHECK(std::holds_alternative<SessionEnd>(rp.events.back().payload));
}

TEST(pipeline_messages_without_an_open_session_are_ignored) {
	PRig rig;
	msg::Edit e = rig.edit();
	e.gone = {1};
	rig.send(std::move(e));
	rig.send(msg::Pause{1, 1, PauseReason::Manual});
	rig.send(msg::Bookmark{1, "x"});
	rig.send(msg::KeyframeNow{1, KeyframeReason::Manual, true, std::nullopt});
	rig.end();
	CHECK_EQ(rig.pipe->counters().ignored, 5u);
	CHECK_EQ(rig.factoryCalls, 0);  // no file was even created
	CHECK(!rig.pipe->failed());
}

TEST(pipeline_a_second_begin_closes_the_first_session) {
	PRig rig;
	rig.send(rig.begin(2));
	rig.send(rig.begin(2));  // defensive: never two sessions at once
	CHECK_EQ(rig.factoryCalls, 2);
	CHECK_EQ(rig.pipe->counters().sessions, 2u);
	CHECK(rig.pipe->sessionOpen());
	rig.end();
}

TEST(pipeline_closing_the_game_ends_an_open_session) {
	PRig rig;
	rig.send(rig.begin(2));
	rig.pipe->finishOnExit();
	CHECK(!rig.pipe->sessionOpen());
	const fake::Replay rp = rig.replay();
	const auto* end = std::get_if<SessionEnd>(&rp.events.back().payload);
	REQUIRE(end != nullptr);
	CHECK(end->reason == SessionEndReason::GameClosed);
}

TEST(pipeline_bookmarks_and_manual_keyframes) {
	PRig rig;
	rig.send(rig.begin(2));
	rig.clock.advance(10);
	rig.send(msg::Bookmark{rig.clock.steadyMs(), "mark"});
	rig.send(msg::KeyframeNow{rig.clock.steadyMs(), KeyframeReason::EditorSave, true, std::nullopt});
	rig.end();
	const fake::Replay rp = rig.replay();
	CHECK_EQ(fake::countEvents<Bookmark>(rp.events), 1u);
	bool save = false;
	for (const Keyframe& kf : rp.keyframes) save |= kf.reason == KeyframeReason::EditorSave;
	CHECK(save);
}

TEST(pipeline_a_disk_failure_latches_and_never_throws) {
	PRig rig;
	rig.send(rig.begin(10));
	rig.file->writeBudget = 30;  // the next write is torn
	msg::Edit e = rig.edit();
	for (ObjectId i = 20; i < 400; ++i) e.observed.push_back(observed(mkrec(i, 1, static_cast<float>(i), 0)));
	rig.send(std::move(e));
	rig.pipe->flushIfDue();
	rig.clock.advance(10'000);
	rig.pipe->flushIfDue();
	rig.end();
	// the failure is latched and reported once; afterwards messages are just counted
	CHECK(rig.pipe->failed());
	const PipelineCounters c = rig.pipe->counters();
	CHECK(c.failed);
	CHECK(!c.error.empty());
	CHECK_EQ(rig.logs.size(), 1u);
	CHECK(c.ignored >= 1u);
	// further messages (including a new session) are ignored: recording is off for this run
	rig.send(rig.begin(1));
	CHECK_EQ(rig.factoryCalls, 1);
}

TEST(pipeline_a_file_that_cannot_be_created_latches_without_throwing) {
	ManualClock clock;
	Pipeline pipe(PipelineConfig{}, [](const ltl::rec::SessionParams&) -> Result<std::unique_ptr<Writer>> { return fail(ErrorCode::Io, "no such directory"); }, clock);
	msg::BeginSession b;
	b.at = clock.steadyMs();
	pipe.process(std::move(b));
	CHECK(pipe.failed());
	CHECK(!pipe.sessionOpen());
	pipe.process(msg::EndSession{0, 0, SessionEndReason::Unknown});
	pipe.finishOnExit();
	CHECK(pipe.counters().error.find("no such directory") != std::string::npos);
}

TEST(pipeline_a_factory_that_throws_is_contained) {
	ManualClock clock;
	Pipeline pipe(PipelineConfig{}, [](const ltl::rec::SessionParams&) -> Result<std::unique_ptr<Writer>> { throw std::runtime_error("boom"); }, clock);
	pipe.process(msg::BeginSession{});
	CHECK(pipe.failed());
	CHECK(pipe.counters().error.find("boom") != std::string::npos);
}

TEST(pipeline_counters_can_be_read_from_another_thread) {
	PRig rig;
	rig.send(rig.begin(3));
	std::atomic<bool> stop{false};
	std::atomic<std::uint64_t> maxSeen{0};
	std::thread reader([&] {
		while (!stop.load()) {
			const PipelineCounters c = rig.pipe->counters();
			std::uint64_t cur = maxSeen.load();
			while (c.events > cur && !maxSeen.compare_exchange_weak(cur, c.events)) {}
		}
	});
	for (ObjectId i = 10; i < 400; ++i) {
		msg::Edit e = rig.edit();
		e.observed.push_back(observed(mkrec(i, 1, static_cast<float>(i), 0)));
		rig.send(std::move(e));
	}
	stop = true;
	reader.join();
	CHECK(maxSeen.load() >= 1u);
	rig.end();
}
