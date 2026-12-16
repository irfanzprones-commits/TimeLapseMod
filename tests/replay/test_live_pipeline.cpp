// Phase 4 tests: live viewing through the REAL recording pipeline. Part one drives the whole stack of tests/store/stack.hpp
// (fake editor, recorder, pipeline, session store, in-memory folder) on one thread; part two uses the real writer thread
// and real files, with the viewer on another thread, so a sanitizer build can look for data races.
#include <atomic>
#include <chrono>
#include <thread>
#include "live_rig.hpp"
#include "stack.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace ltl::replay;

namespace {

std::string theFile(stack::StackRig& rig) {
	const auto names = rig.dir.list(".gdtl");
	REQUIRE_OK(names);
	REQUIRE_EQ(names->size(), 1);
	return names->front();
}

// The file as it is now: a viewer opens the recording the pipeline is still writing.
std::shared_ptr<const Reader> readerNow(stack::StackRig& rig) {
	auto r = rf::open(rig.dir, theFile(rig));
	REQUIRE_OK(r);
	return std::make_shared<const Reader>(std::move(*r));
}

void attach(stack::StackRig& rig, const std::shared_ptr<LiveHub>& hub) { rig.pipeline->process(rec::Message{rec::msg::AttachTap{hub}}); }
void detach(stack::StackRig& rig) { rig.pipeline->process(rec::Message{rec::msg::DetachTap{}}); }

std::vector<Event> readAll(ISessionData& s, std::uint64_t first = 0) {
	std::vector<Event> out;
	REQUIRE_OK(s.readEvents(first, UINT64_MAX, out));
	return out;
}

std::unique_ptr<ReplayEngine> engineOn(std::shared_ptr<const Reader> reader, const std::shared_ptr<LiveHub>& hub, bool* live = nullptr) {
	auto opened = openWithLive(std::move(reader), hub);
	REQUIRE_OK(opened);
	if (live) *live = opened->live;
	auto made = ReplayEngine::create(std::move(opened->sessions));
	REQUIRE_OK(made);
	return std::move(*made);
}

// The live engine and an engine opened on the finished file must agree on the timeline and on the state at many times,
// and the end must be what an independent replay of the last session gives.
void sameAsTheFinishedFile(ReplayEngine& live, stack::StackRig& rig, Rng& rng) {
	auto fresh = ReplayEngine::createFromFile(readerNow(rig));
	REQUIRE_OK(fresh);
	CHECK_EQ(lv::timelineDiff(live.timeline(), (*fresh)->timeline()), "");
	const std::uint64_t total = (*fresh)->timeline().total();
	for (int i = 0; i < 60; ++i) {
		const std::uint64_t rt = i == 0 ? total : i == 1 ? 0 : rng.below(total + 1);
		REQUIRE_OK(live.seekRecording(rt));
		REQUIRE_OK((*fresh)->seekRecording(rt));
		CHECK_EQ(rp::stateDiff(live.state(), (*fresh)->state()), "");
	}
	REQUIRE_OK((*fresh)->seekRecording(total));
	CHECK_EQ(rp::stateDiff((*fresh)->state(), stack::replayLastSession(rig.dir, theFile(rig))), "");
}

// Leaves events in the pipeline that the file does not hold yet: the autosave runs right after the first of them, the rest wait.
void leaveUnflushed(stack::StackRig& rig, std::uint64_t seed) {
	Rng r(seed);
	const auto place = [&](int n) {
		for (int i = 0; i < n; ++i)
			rig.ed->placeOne(fake::makeObject(static_cast<std::uint32_t>(1 + r.below(20)), static_cast<float>(r.range(0, 5000)), static_cast<float>(r.range(0, 600))));
	};
	rig.advance(6000);  // the autosave interval passes with nothing to save, so the next events are saved at once
	place(1);
	rig.advance(100);
	place(4);           // ... and these wait for the next autosave
	rig.advance(150);
	REQUIRE(fu::allEvents(*readerNow(rig)).size() < rig.pipeline->counters().events);  // (the test is only worth something if this holds)
}

// A tap that works for a while and then throws.
struct ThrowingTap final : rec::ILiveTap {
	explicit ThrowingTap(int after) : throwAfter(after) {}
	int throwAfter;
	int events = 0, keyframes = 0, ends = 0, calls = 0;
	void onAttach(const rec::LiveAttach&) override { ++calls; }
	void onSession(std::uint32_t) override { ++calls; }
	void onEvent(const Event&) override {
		++calls;
		if (++events > throwAfter) throw std::runtime_error("a tap that fails");
	}
	void onKeyframe(TimeMs, KeyframeReason, std::shared_ptr<const Snapshot>) override { ++calls; ++keyframes; }
	void onEnd(bool) override { ++calls; ++ends; }
};

} // namespace

// ---------------------------------------------------------------------------------------------
// one thread: the whole stack
// ---------------------------------------------------------------------------------------------

TEST(a_viewer_attached_to_the_real_pipeline_follows_the_recorder) {
	Rng rng(21);
	for (std::uint64_t seed = 1; seed <= 6; ++seed) {
		stack::StackRig rig;
		rig.boot();
		REQUIRE(rig.open({"Live " + std::to_string(seed), "", ""}, {}, rf::levelObjects(30, seed)));
		stack::scenario(rig, seed, 20);
		leaveUnflushed(rig, seed);
		auto hub = std::make_shared<LiveHub>();
		attach(rig, hub);
		{
			const LiveHub::Status st = hub->status();
			CHECK(st.attached);
			CHECK(st.sessionKnown);
			CHECK_EQ(st.ordinal, 0);
			CHECK_EQ(st.baseEvents, rig.pipeline->counters().events);  // everything written so far is the file's
			CHECK_EQ(st.eventCount, st.baseEvents);
			CHECK_EQ(hub->session()->keyframeCount(), 1);  // the level now
		}
		{  // the file opened right after the attach, before anything else is written, holds everything the hub does not
			bool liveNow = false;
			auto now = engineOn(readerNow(rig), hub, &liveNow);
			CHECK(liveNow);
			REQUIRE_OK(now->seekRecording(now->timeline().total()));
			CHECK_EQ(rp::stateDiff(now->state(), rig.pipeline->shadow()), "");
		}
		stack::scenario(rig, seed + 50, 15);
		bool live = false;
		auto engine = engineOn(readerNow(rig), hub, &live);
		CHECK(live);
		std::uint64_t lastTotal = engine->timeline().total();
		for (int round = 0; round < 6; ++round) {
			stack::scenario(rig, seed * 100 + static_cast<std::uint64_t>(round), 10);
			REQUIRE_OK(engine->refresh(true));
			CHECK(engine->timeline().total() >= lastTotal);
			lastTotal = engine->timeline().total();
			REQUIRE_OK(engine->seekRecording(lastTotal));
			CHECK_EQ(rp::stateDiff(engine->state(), rig.pipeline->shadow()), "");  // what the recorder holds
			CHECK_EQ(hub->status().eventCount, rig.pipeline->counters().events);
		}
		rig.close(seed % 2 == 0);
		REQUIRE_OK(engine->refresh(true));
		const LiveHub::Status st = hub->status();
		CHECK(st.ended);
		CHECK(!st.failed);
		CHECK(!st.restarted);
		CHECK(engine->timeline().sessions.back().complete);
		sameAsTheFinishedFile(*engine, rig, rng);
	}
}

TEST(attaching_before_the_session_begins_gives_the_whole_session_as_the_file_has_it) {
	stack::StackRig rig;
	rig.boot();
	auto hub = std::make_shared<LiveHub>();
	attach(rig, hub);  // nothing is being recorded yet
	CHECK(hub->status().attached);
	CHECK(!hub->status().sessionKnown);
	REQUIRE(rig.open({"Idle", "", ""}, {}, rf::levelObjects(20, 4)));
	CHECK(hub->status().sessionKnown);
	CHECK_EQ(hub->status().ordinal, 0);
	CHECK_EQ(hub->status().baseEvents, 0);
	stack::scenario(rig, 9, 40);
	rig.close(true);
	const LiveHub::Status st = hub->status();
	CHECK(st.ended);
	CHECK(!st.failed);
	CHECK(!st.restarted);
	auto live = hub->session();
	CHECK(live->complete());
	// what the hub holds is what the file holds: the same events, the same keyframes
	auto reader = readerNow(rig);
	const auto fileEvents = fu::allEvents(*reader);
	const auto got = readAll(*live);
	REQUIRE_EQ(got.size(), fileEvents.size());
	for (std::size_t i = 0; i < got.size(); ++i) CHECK(exactlyEqual(got[i], fileEvents[i]));
	const auto& chunks = reader->keyframeChunks();
	REQUIRE_EQ(live->keyframeCount(), chunks.size());
	for (std::size_t i = 0; i < chunks.size(); ++i) {
		const auto kf = reader->readKeyframe(chunks[i]);
		REQUIRE_OK(kf);
		const KeyframeInfo k = live->keyframe(i);
		CHECK_EQ(k.t, kf->t);
		CHECK_EQ(k.eventIndex, kf->eventSeq);
		CHECK(k.reasonKnown);
		CHECK(k.reason == kf->reason);
		auto snap = live->loadKeyframe(i);
		REQUIRE_OK(snap);
		CHECK_EQ(rp::stateDiff(State::fromSnapshot(**snap), State::fromSnapshot(kf->snapshot)), "");
	}
	CHECK_EQ(live->duration(), openFileSessions(reader).value()[0]->duration());
}

// A viewer that closes late (the old editor's is destroyed after the new editor's has attached) must not take the newer viewer's tap
// with it: the detach names the tap it lets go of.
TEST(a_detach_that_names_a_tap_lets_go_of_that_tap_and_no_other) {
	stack::StackRig rig;
	rig.boot();
	REQUIRE(rig.open({"Named", "", ""}, {}, rf::levelObjects(20, 6)));
	stack::scenario(rig, 6, 10);
	auto first = std::make_shared<LiveHub>();
	auto second = std::make_shared<LiveHub>();
	attach(rig, first);
	attach(rig, second);  // replaces the first: it is told that its feed is over
	CHECK(first->status().ended);
	CHECK(!second->status().ended);
	// the first viewer lets go, late: the second stays attached and keeps being fed
	rig.pipeline->process(rec::Message{rec::msg::DetachTap{first.get()}});
	CHECK(!second->status().ended);
	const std::uint64_t had = second->status().eventCount;
	stack::scenario(rig, 7, 10);
	CHECK(second->status().eventCount > had);
	CHECK_EQ(second->status().eventCount, rig.pipeline->counters().events);
	// a detach that names the attached tap lets it go
	rig.pipeline->process(rec::Message{rec::msg::DetachTap{second.get()}});
	CHECK(second->status().ended);
	const std::uint64_t kept = second->status().eventCount;
	stack::scenario(rig, 8, 10);
	CHECK_EQ(second->status().eventCount, kept);
	// one that names nothing lets go of whatever is attached
	auto third = std::make_shared<LiveHub>();
	attach(rig, third);
	CHECK(!third->status().ended);
	detach(rig);
	CHECK(third->status().ended);
	// ... and with nothing attached any detach is harmless
	rig.pipeline->process(rec::Message{rec::msg::DetachTap{third.get()}});
	detach(rig);
	stack::scenario(rig, 9, 5);
}

TEST(a_second_session_ends_the_hub_and_the_viewer_attaches_again) {
	Rng rng(22);
	stack::StackRig rig;
	rig.boot();
	REQUIRE(rig.open({"Twice", "", ""}, {}, rf::levelObjects(25, 5)));
	stack::scenario(rig, 3, 15);
	auto first = std::make_shared<LiveHub>();
	attach(rig, first);
	stack::scenario(rig, 4, 15);
	rig.close(true);
	CHECK(first->status().ended);
	CHECK(!first->status().restarted);
	// the level is opened again
	const auto saved = rig.objects();
	rig.newEditor();
	REQUIRE(rig.open({"Twice", "", ""}, {}, saved));
	CHECK(first->status().restarted);  // it saw another session begin
	const std::uint64_t had = first->status().eventCount;
	stack::scenario(rig, 5, 15);
	CHECK_EQ(first->status().eventCount, had);  // and took nothing of it
	// the viewer attaches again, to the session that is being recorded
	auto second = std::make_shared<LiveHub>();
	attach(rig, second);
	CHECK(second->status().sessionKnown);
	CHECK_EQ(second->status().ordinal, 1);
	CHECK(second->status().baseEvents > 0);
	stack::scenario(rig, 6, 10);
	bool live = false;
	auto engine = engineOn(readerNow(rig), second, &live);
	CHECK(live);
	CHECK_EQ(engine->sessionCount(), 2);
	stack::scenario(rig, 7, 20);
	REQUIRE_OK(engine->refresh(true));
	REQUIRE_OK(engine->seekRecording(engine->timeline().total()));
	CHECK_EQ(rp::stateDiff(engine->state(), rig.pipeline->shadow()), "");
	rig.close(false);
	REQUIRE_OK(engine->refresh(true));
	CHECK(second->status().ended);
	sameAsTheFinishedFile(*engine, rig, rng);
}

TEST(a_tap_that_throws_is_dropped_and_the_recording_is_exactly_what_it_would_have_been) {
	struct Outcome {
		std::vector<std::uint8_t> bytes;
		std::vector<Event> events;
		std::uint64_t counted = 0;
		bool failed = false;
	};
	enum class Mode { NoTap, TapFromTheStart, TapInTheMiddle };
	const auto run = [](Mode mode, ThrowingTap* tap) {
		stack::StackRig rig;
		rig.boot();
		const auto hand = [&] { rig.pipeline->process(rec::Message{rec::msg::AttachTap{std::shared_ptr<rec::ILiveTap>(tap, [](rec::ILiveTap*) {})}}); };
		if (mode == Mode::TapFromTheStart) hand();
		REQUIRE(rig.open({"Throws", "", ""}, {}, rf::levelObjects(30, 6)));
		stack::scenario(rig, 11, 25);
		if (mode == Mode::TapInTheMiddle) hand();
		stack::scenario(rig, 12, 40);
		rig.close(true);
		Outcome o;
		const std::string file = theFile(rig);
		o.bytes = rig.dir.bytes(file);
		auto reader = readerNow(rig);
		o.events = fu::allEvents(*reader);
		o.counted = rig.pipeline->counters().events;
		o.failed = rig.pipeline->failed();
		return o;
	};
	const Outcome plain = run(Mode::NoTap, nullptr);
	CHECK(!plain.failed);
	for (const Mode mode : {Mode::TapFromTheStart, Mode::TapInTheMiddle}) {
		for (const int after : {0, 1, 7, 30, 100000}) {
			ThrowingTap tap(after);
			const Outcome o = run(mode, &tap);
			CHECK(!o.failed);
			CHECK_EQ(o.counted, plain.counted);
			REQUIRE_EQ(o.events.size(), plain.events.size());
			for (std::size_t i = 0; i < o.events.size(); ++i) CHECK(exactlyEqual(o.events[i], plain.events[i]));
			if (mode == Mode::TapFromTheStart) CHECK(o.bytes == plain.bytes);  // the tap changed nothing about the file
			CHECK(tap.events <= after + 1);  // the call that threw was the last one: the pipeline let go of the tap
			if (after <= 7) CHECK_EQ(tap.events, after + 1);  // (there are more events than that after the attach)
			CHECK_EQ(tap.ends, tap.events == after + 1 ? 0 : 1);
			CHECK(tap.events > 0);
		}
	}
}

TEST(a_viewer_that_is_let_go_or_replaced_is_told_and_the_recording_goes_on) {
	stack::StackRig rig;
	rig.boot();
	REQUIRE(rig.open({"Detach", "", ""}, {}, rf::levelObjects(20, 7)));
	stack::scenario(rig, 1, 15);
	auto first = std::make_shared<LiveHub>();
	attach(rig, first);
	stack::scenario(rig, 2, 15);
	const std::uint64_t n = first->status().eventCount;
	CHECK(n > first->status().baseEvents);
	auto second = std::make_shared<LiveHub>();
	attach(rig, second);  // replaces the first
	CHECK(first->status().ended);
	CHECK(!first->status().failed);
	CHECK(!second->status().ended);
	stack::scenario(rig, 3, 15);
	CHECK_EQ(first->status().eventCount, n);
	const std::uint64_t m = second->status().eventCount;
	CHECK(m > second->status().baseEvents);
	detach(rig);
	CHECK(second->status().ended);
	CHECK(!second->status().failed);
	stack::scenario(rig, 4, 15);
	CHECK_EQ(second->status().eventCount, m);
	CHECK(!rig.pipeline->failed());
	CHECK(rig.pipeline->counters().events > m);  // the recorder kept recording
	rig.close(true);
	Rng rng(23);
	auto engine = ReplayEngine::createFromFile(readerNow(rig));
	REQUIRE_OK(engine);
	REQUIRE_OK((*engine)->seekRecording((*engine)->timeline().total()));
	CHECK_EQ(rp::stateDiff((*engine)->state(), stack::replayLastSession(rig.dir, theFile(rig))), "");
}

TEST(a_recording_that_fails_tells_the_viewer_and_the_viewer_keeps_what_it_has) {
	for (const bool attachFirst : {false, true}) {
		stack::StackRig rig;
		rig.boot();
		auto hub = std::make_shared<LiveHub>();
		if (attachFirst) attach(rig, hub);
		REQUIRE(rig.open({"Fails", "", ""}, {}, rf::levelObjects(30, 8)));
		stack::scenario(rig, 1, 12);
		if (!attachFirst) attach(rig, hub);
		const std::string file = theFile(rig);
		rig.dir.failWritesTo(file);  // the disk fills up
		int rounds = 0;
		while (!rig.pipeline->failed() && rounds++ < 60) stack::scenario(rig, 100 + static_cast<std::uint64_t>(rounds), 6);
		REQUIRE(rig.pipeline->failed());
		LiveHub::Status st = hub->status();
		CHECK(st.ended);
		CHECK(st.failed);
		CHECK(!hub->session()->complete());  // it stopped, it did not end
		const std::uint64_t had = st.eventCount;
		stack::scenario(rig, 999, 20);
		CHECK_EQ(hub->status().eventCount, had);  // nothing more comes
		// what the viewer has is a prefix of what was recorded: a viewer opened on it works
		bool live = true;
		auto engine = engineOn(readerNow(rig), hub, &live);
		CHECK(!live);
		REQUIRE_OK(engine->seekRecording(engine->timeline().total()));
		CHECK(engine->timeline().total() > 0);
	}
}

TEST(attaching_when_the_disk_is_already_full_tells_the_viewer_so) {
	stack::StackRig rig;
	rig.boot();
	REQUIRE(rig.open({"Full", "", ""}, {}, rf::levelObjects(20, 3)));
	stack::scenario(rig, 1, 10);
	rig.dir.failWritesTo(theFile(rig));  // the pipeline has not written anything since: it does not know yet
	REQUIRE(!rig.pipeline->failed());
	auto hub = std::make_shared<LiveHub>();
	attach(rig, hub);  // the hand-over flush finds out
	CHECK(rig.pipeline->failed());
	const LiveHub::Status st = hub->status();
	CHECK(st.attached);
	CHECK(st.failed);
	CHECK(st.ended);
	CHECK(!st.sessionKnown);
	// and a viewer that attaches to a pipeline that has failed already hears the same at once
	auto late = std::make_shared<LiveHub>();
	attach(rig, late);
	CHECK(late->status().attached);
	CHECK(late->status().failed);
	CHECK(late->status().ended);
}

TEST(a_hub_that_overflowed_is_not_joined_and_a_new_attach_goes_on_from_there) {
	Rng rng(24);
	stack::StackRig rig;
	rig.boot();
	REQUIRE(rig.open({"Overflow", "", ""}, {}, rf::levelObjects(40, 9)));
	stack::scenario(rig, 1, 10);
	auto small = std::make_shared<LiveHub>(3000);
	attach(rig, small);
	int rounds = 0;
	while (!small->status().overflowed && rounds++ < 40) stack::scenario(rig, 10 + static_cast<std::uint64_t>(rounds), 8);
	REQUIRE(small->status().overflowed);
	CHECK(!rig.pipeline->failed());  // the pipeline did not mind
	stack::scenario(rig, 77, 10);
	{
		bool live = true;
		auto engine = engineOn(readerNow(rig), small, &live);  // the file alone: not live, but complete up to the last flush
		CHECK(!live);
		const auto opened = openWithLive(readerNow(rig), small);
		REQUIRE_OK(opened);
		CHECK(opened->status.overflowed);
		CHECK(opened->attachAgain);
		CHECK(!opened->live);
	}
	auto again = std::make_shared<LiveHub>();
	attach(rig, again);
	bool live = false;
	auto engine = engineOn(readerNow(rig), again, &live);
	CHECK(live);
	stack::scenario(rig, 78, 20);
	REQUIRE_OK(engine->refresh(true));
	REQUIRE_OK(engine->seekRecording(engine->timeline().total()));
	CHECK_EQ(rp::stateDiff(engine->state(), rig.pipeline->shadow()), "");
	rig.close(true);
	REQUIRE_OK(engine->refresh(true));
	sameAsTheFinishedFile(*engine, rig, rng);
}

// ---------------------------------------------------------------------------------------------
// two threads: the real writer thread and real files
// ---------------------------------------------------------------------------------------------

namespace {

rec::msg::BeginSession beginMessage(const rec::IClock& clock, int objects) {
	rec::msg::BeginSession b;
	b.at = clock.steadyMs();
	b.params.wallClockUnixMs = clock.wallUnixMs();
	b.params.gdVersion = 2091;
	b.params.modVersion = "t";
	for (int i = 1; i <= objects; ++i) {
		ObjectRecord r;
		r.rid = static_cast<ObjectId>(i);
		r.key = 1;
		r.x = static_cast<float>(15 * i);
		b.initial.objects.push_back(r);
	}
	b.initial.nextRid = static_cast<ObjectId>(objects + 1);
	return b;
}

} // namespace

TEST(a_viewer_on_the_main_thread_follows_what_the_writer_thread_writes_to_a_real_file) {
	fu::TempDir dir;
	const std::filesystem::path path = dir.path / "live.gdtl";
	rec::SystemClock clock;
	rec::WriterThread wt(rec::WriterThreadConfig{}, rec::PipelineConfig{}, [&](const rec::SessionParams&) -> Result<std::unique_ptr<Writer>> {
		auto f = StdFile::open(path, StdFile::Mode::CreateTruncate);
		if (!f) return unexpected(f.error());
		return Writer::create(std::move(*f), fu::testHeader());
	}, clock);
	REQUIRE(wt.start());
	const auto openFile = [&] {
		auto f = StdFile::open(path, StdFile::Mode::ReadOnly);
		REQUIRE_OK(f);
		auto r = Reader::open(std::move(*f));
		REQUIRE_OK(r);
		return std::make_shared<const Reader>(std::move(*r));
	};

	ObjectId nextRid = 1000;
	std::vector<ObjectRecord> made;
	std::uint64_t action = 0;
	const auto edit = [&](int n) {
		for (int i = 0; i < n; ++i) {
			rec::msg::Edit e;
			e.at = clock.steadyMs();
			e.action = ++action;
			rec::msg::Observed o;
			if (!made.empty() && action % 3 == 0) {
				o.record = made[action % made.size()];
				o.record.x += 7.0f;
				made[action % made.size()] = o.record;
			} else {
				o.record.rid = nextRid++;
				o.record.key = static_cast<std::uint32_t>(1 + action % 5);
				o.record.x = static_cast<float>(action * 3 % 4000);
				o.record.y = static_cast<float>(action % 300);
				made.push_back(o.record);
			}
			e.observed.push_back(o);
			CHECK(wt.push(std::move(e), true));
		}
	};

	CHECK(wt.push(beginMessage(clock, 50), false));
	edit(120);
	auto hub = std::make_shared<LiveHub>();
	CHECK(wt.push(rec::msg::AttachTap{hub}, false));
	for (int i = 0; i < 5000 && !hub->status().attached; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
	REQUIRE(hub->status().attached);

	// a second reader of the hub, on its own thread, while the writer thread feeds it
	std::atomic<bool> stopReading{false};
	std::atomic<std::uint64_t> readerErrors{0}, readerRounds{0};
	struct Joining {  // a failed REQUIRE below must not leave a running thread behind
		std::atomic<bool>& stop;
		std::thread th;
		~Joining() {
			stop = true;
			if (th.joinable()) th.join();
		}
	};
	Joining reading{stopReading, std::thread([&] {
		std::uint64_t last = 0;
		auto live = hub->session();
		while (!stopReading.load()) {
			const LiveHub::Status st = hub->status();
			if (st.eventCount < last) ++readerErrors;  // a hub never loses events
			last = st.eventCount;
			if (st.sessionKnown && st.eventCount > st.baseEvents) {
				std::vector<Event> some;
				if (!live->readEvents(st.baseEvents, 64, some)) ++readerErrors;
				const std::size_t kfs = live->keyframeCount();
				if (kfs > 0 && !live->loadKeyframe(kfs - 1)) ++readerErrors;
			}
			++readerRounds;
			std::this_thread::yield();
		}
	})};

	bool live = false;
	REQUIRE(hub->status().sessionKnown);
	auto engine = engineOn(openFile(), hub, &live);
	CHECK(live);
	std::uint64_t lastTotal = engine->timeline().total();
	for (int round = 0; round < 60; ++round) {
		edit(25);
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
		REQUIRE_OK(engine->refresh(true));
		CHECK(engine->timeline().total() >= lastTotal);
		lastTotal = engine->timeline().total();
		if (round % 5 == 0) REQUIRE_OK(engine->seekRecording(lastTotal));
	}
	CHECK(wt.push(rec::msg::EndSession{clock.steadyMs(), clock.wallUnixMs(), SessionEndReason::SavedAndExited}, false));
	wt.sync();
	stopReading = true;
	reading.th.join();
	CHECK_EQ(readerErrors.load(), 0);
	CHECK(readerRounds.load() > 0);
	REQUIRE_OK(engine->refresh(true));
	CHECK(hub->status().ended);
	CHECK(!hub->status().failed);
	wt.stop();

	// what the viewer followed is what the finished file says
	auto fresh = ReplayEngine::createFromFile(openFile());
	REQUIRE_OK(fresh);
	CHECK_EQ(lv::timelineDiff(engine->timeline(), (*fresh)->timeline()), "");
	Rng rng(25);
	const std::uint64_t total = (*fresh)->timeline().total();
	CHECK(total > 0);
	for (int i = 0; i < 40; ++i) {
		const std::uint64_t rt = i == 0 ? total : rng.below(total + 1);
		REQUIRE_OK(engine->seekRecording(rt));
		REQUIRE_OK((*fresh)->seekRecording(rt));
		CHECK_EQ(rp::stateDiff(engine->state(), (*fresh)->state()), "");
	}
	REQUIRE_OK((*fresh)->seekRecording(total));
	CHECK_EQ((*fresh)->state().objects.size(), 50 + made.size());  // the level it began with and everything that was created
}
