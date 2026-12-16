// Phase 2 tests: the small parts the recorder is built from - the bounded queue, the id registry, the
// hook table - and the writer thread (real threads; run under ThreadSanitizer with `tests/build_tests.sh tsan`).
#include <atomic>
#include <future>
#include <set>
#include <thread>
#include "fake_editor.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace ltl::rec;

// =============================================================================================
// BoundedQueue
// =============================================================================================

TEST(queue_delivers_in_order_and_reports_timeouts) {
	BoundedQueue<int> q(100);
	CHECK(q.push(1, 1, true));
	CHECK(q.push(2, 1, true));
	CHECK(q.push(3, 0, false));
	int v = 0;
	CHECK(q.pop(v, std::chrono::milliseconds(0)) == BoundedQueue<int>::Pop::Item);
	CHECK_EQ(v, 1);
	CHECK(q.pop(v, std::chrono::milliseconds(0)) == BoundedQueue<int>::Pop::Item);
	CHECK_EQ(v, 2);
	CHECK(q.pop(v, std::chrono::milliseconds(0)) == BoundedQueue<int>::Pop::Item);
	CHECK_EQ(v, 3);
	CHECK(q.pop(v, std::chrono::milliseconds(5)) == BoundedQueue<int>::Pop::Timeout);
	CHECK_EQ(q.stats().pushed, 3u);
	CHECK_EQ(q.stats().popped, 3u);
}

TEST(queue_refuses_droppable_items_over_the_weight_cap_but_never_control_items) {
	BoundedQueue<int> q(10);
	CHECK(q.push(1, 8, true));
	CHECK(!q.push(2, 5, true));   // 8 + 5 > 10 and something is waiting: refused
	CHECK(q.push(3, 5, false));   // not droppable: accepted whatever the weight
	CHECK(q.push(4, 100, false));
	CHECK_EQ(q.stats().dropped, 1u);
	CHECK_EQ(q.size(), 3u);
	CHECK(q.stats().peakWeight >= 113u);
	int v;
	while (q.pop(v, std::chrono::milliseconds(0)) == BoundedQueue<int>::Pop::Item) {}
	CHECK(q.push(5, 1000, true));  // an empty queue always accepts: one huge edit must get through
	CHECK_EQ(q.weight(), 1000u);
}

TEST(queue_close_drains_then_reports_closed) {
	BoundedQueue<int> q(10);
	q.push(1, 1, true);
	q.close();
	CHECK(!q.push(2, 1, false));  // closed
	int v = 0;
	CHECK(q.pop(v, std::chrono::milliseconds(0)) == BoundedQueue<int>::Pop::Item);
	CHECK(q.pop(v, std::chrono::milliseconds(0)) == BoundedQueue<int>::Pop::Closed);
}

TEST(queue_wake_interrupts_a_waiting_pop) {
	BoundedQueue<int> q(10);
	std::atomic<bool> returned{false};
	BoundedQueue<int>::Pop result = BoundedQueue<int>::Pop::Item;
	std::thread t([&] {
		int v;
		result = q.pop(v, std::chrono::milliseconds(5000));
		returned = true;
	});
	std::this_thread::sleep_for(std::chrono::milliseconds(30));
	CHECK(!returned.load());
	const auto t0 = std::chrono::steady_clock::now();
	q.wake();
	t.join();
	CHECK(returned.load());
	CHECK(result == BoundedQueue<int>::Pop::Timeout);
	CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(2000));
}

TEST(queue_one_producer_one_consumer_keeps_order) {
	BoundedQueue<int> q(1'000'000);
	constexpr int kN = 50'000;
	std::thread producer([&] {
		for (int i = 0; i < kN; ++i) q.push(int{i}, 1, false);
		q.close();
	});
	int expect = 0;
	int v;
	for (;;) {
		auto r = q.pop(v, std::chrono::milliseconds(1000));
		if (r == BoundedQueue<int>::Pop::Closed) break;
		if (r == BoundedQueue<int>::Pop::Item) {
			if (v != expect) { CHECK_EQ(v, expect); break; }
			++expect;
		}
	}
	producer.join();
	CHECK_EQ(expect, kN);
}

// =============================================================================================
// IdRegistry
// =============================================================================================

TEST(registry_hands_out_increasing_ids_that_are_never_reused) {
	IdRegistry reg;
	reg.reset(1);
	const auto a = reg.assign(0x1000, 11).rid;
	const auto b = reg.assign(0x1040, 12).rid;
	CHECK_EQ(a, 1u);
	CHECK_EQ(b, 2u);
	CHECK_EQ(reg.erase(0x1000), 1u);
	CHECK_EQ(reg.erase(0x1000), 0u);
	const auto c = reg.assign(0x1000, 13).rid;  // the address is reused: a NEW id
	CHECK_EQ(c, 3u);
	CHECK_EQ(reg.nextRid(), 4u);
	CHECK_EQ(reg.find(0x1000)->identity, 13u);
	CHECK(reg.find(0x2000) == nullptr);
	reg.reset(100);
	CHECK_EQ(reg.size(), 0u);
	CHECK_EQ(reg.assign(1, 1).rid, 100u);
}

TEST(registry_membership_scan_finds_the_unseen) {
	IdRegistry reg;
	reg.reset(1);
	for (Handle h = 1; h <= 5; ++h) reg.assign(h, h);
	reg.beginScan();
	for (Handle h : {Handle{1}, Handle{3}, Handle{5}}) reg.markSeen(*reg.find(h));
	auto gone = reg.takeUnseen();
	std::sort(gone.begin(), gone.end());
	CHECK((gone == std::vector<ObjectId>{2, 4}));
	CHECK_EQ(reg.size(), 3u);
	CHECK(reg.find(2) == nullptr);
	reg.beginScan();  // a scan that sees nothing removes everything
	CHECK_EQ(reg.takeUnseen().size(), 3u);
	CHECK_EQ(reg.size(), 0u);
}

TEST(registry_new_entries_survive_the_scan_that_created_them) {
	IdRegistry reg;
	reg.reset(1);
	reg.assign(1, 1);
	reg.beginScan();
	auto& fresh = reg.assign(2, 2);  // assigned while scanning
	reg.markSeen(fresh);
	reg.markSeen(*reg.find(1));
	CHECK(reg.takeUnseen().empty());
	CHECK(reg.isSeen(*reg.find(2)));
}

TEST(registry_forgetting_hashes) {
	IdRegistry reg;
	reg.reset(1);
	auto& e = reg.assign(1, 1);
	e.hashValid = true;
	e.sentHash = 5;
	reg.invalidateHashes();
	CHECK(!reg.find(1)->hashValid);
}

// =============================================================================================
// the hook table
// =============================================================================================

TEST(hook_table_is_consistent) {
	std::set<std::string> seen;
	for (std::size_t i = 0; i < kHookSpecs.size(); ++i) {
		const HookSpec& s = kHookSpecs[i];
		CHECK_EQ(static_cast<std::size_t>(s.id), i);
		const std::string key = std::string(s.cls) + "::" + std::string(s.name) + "(" + std::string(s.params) + ")";
		CHECK(seen.insert(key).second);  // no function listed twice
		if (s.role == Role::Boundary) {
			CHECK_EQ(s.reads, 0u);
			CHECK(s.gesture == Gesture::None);
		}
		if (s.role == Role::Defer || s.role == Role::Watch) {
			CHECK((s.reads & reads::kSelection) != 0);  // a deferred read has nothing else to look at
			CHECK(s.gesture != Gesture::None);
		}
		if (s.role == Role::Flush) CHECK(s.gesture == Gesture::None);
		if (s.reads & (reads::kUndo | reads::kRedo)) CHECK((s.reads & reads::kMembership) != 0);  // undo may create / delete anything
		CHECK(!(s.reads & reads::kUndo) || !(s.reads & reads::kRedo));
		if (s.origin != kNoOrigin) CHECK(s.origin >= 0 && s.origin <= 2);
	}
	for (const LifecycleHook& l : kLifecycleHooks) {
		const std::string key = std::string(l.cls) + "::" + std::string(l.name) + "(" + std::string(l.params) + ")";
		CHECK(seen.insert(key).second);  // not also a scope
	}
	CHECK(specOf(Hook::UiMoveObject).role == Role::Defer);
	CHECK(specOf(Hook::LayerRemoveObject).role == Role::Flush);
	CHECK(specOf(Hook::UiEditGroup).role == Role::Watch);
	CHECK_EQ(kHookSpecs.size(), static_cast<std::size_t>(Hook::Count));
}

// =============================================================================================
// WriterThread
// =============================================================================================

namespace {

struct TRig {
	SystemClock clock;
	std::shared_ptr<MemoryFileState> file = std::make_shared<MemoryFileState>();
	std::mutex fileMu;  // the writer thread owns the file; tests read it only after sync()/stop()
	std::unique_ptr<WriterThread> wt;
	int factoryCalls = 0;

	explicit TRig(PipelineConfig pc = {}, WriterThreadConfig wc = {}) {
		auto st = file;
		wt = std::make_unique<WriterThread>(wc, pc, [this, st](const ltl::rec::SessionParams&) -> Result<std::unique_ptr<Writer>> {
			++factoryCalls;
			return Writer::create(std::make_unique<MemoryFile>(st), fu::testHeader());
		}, clock);
	}
};

msg::BeginSession beginMsg(const IClock& clock, int objects) {
	msg::BeginSession b;
	b.at = clock.steadyMs();
	b.params.wallClockUnixMs = clock.wallUnixMs();
	b.params.gdVersion = 2091;
	for (int i = 1; i <= objects; ++i) {
		ObjectRecord r;
		r.rid = static_cast<ObjectId>(i);
		r.key = 1;
		r.x = static_cast<float>(i);
		b.initial.objects.push_back(r);
	}
	b.initial.nextRid = static_cast<ObjectId>(objects + 1);
	return b;
}

} // namespace

TEST(writer_thread_processes_messages_on_its_own_thread_and_syncs) {
	TRig rig;
	REQUIRE(rig.wt->start());
	CHECK(rig.wt->push(beginMsg(rig.clock, 5), false));
	for (ObjectId i = 10; i < 60; ++i) {
		msg::Edit e;
		e.at = rig.clock.steadyMs();
		msg::Observed o;
		o.record.rid = i;
		o.record.key = 2;
		o.record.x = static_cast<float>(i);
		e.observed.push_back(o);
		CHECK(rig.wt->push(std::move(e), true));
	}
	rig.wt->sync();
	CHECK_EQ(rig.wt->counters().batches, 50u);
	CHECK(rig.wt->push(msg::EndSession{rig.clock.steadyMs(), rig.clock.wallUnixMs(), SessionEndReason::SavedAndExited}, false));
	rig.wt->stop();
	const fake::Replay rp = fake::replayFile(rig.file);
	CHECK_EQ(rp.finalState.objects.size(), 55u);
	CHECK(rig.wt->healthy() == false);  // stopped
}

TEST(writer_thread_runs_its_start_hook_once_on_its_own_thread_before_any_message) {
	std::atomic<int> calls{0};
	std::atomic<bool> onOtherThread{false};
	std::atomic<int> factoryCallsAtHook{-1};
	const std::thread::id mainThread = std::this_thread::get_id();
	TRig* rigPtr = nullptr;  // set before start(): the thread is created after it
	WriterThreadConfig wc;
	wc.onThreadStart = [&] {
		++calls;
		onOtherThread = std::this_thread::get_id() != mainThread;
		factoryCallsAtHook = rigPtr ? rigPtr->factoryCalls : -2;  // the writer thread's own counter: no message was handled yet
		throw std::runtime_error("a failing start hook must not stop the writer");
	};
	PipelineConfig pc;
	TRig rig(pc, wc);
	rigPtr = &rig;
	REQUIRE(rig.wt->start());
	CHECK(rig.wt->push(beginMsg(rig.clock, 2), false));
	rig.wt->sync();
	CHECK_EQ(calls.load(), 1);
	CHECK(onOtherThread.load());
	CHECK_EQ(factoryCallsAtHook.load(), 0);  // the hook ran before the first message was handled
	CHECK_EQ(rig.factoryCalls, 1);           // and the thread went on to handle it although the hook threw
	CHECK(rig.wt->healthy());
	rig.wt->stop();
}

TEST(writer_thread_stop_ends_an_open_session_and_closes_the_file) {
	TRig rig;
	REQUIRE(rig.wt->start());
	rig.wt->push(beginMsg(rig.clock, 3), false);
	rig.wt->stop();  // the game is closing: no EndSession was sent
	MemoryFile mf(rig.file);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	CHECK(r->report().usedFooter);
	const auto events = fu::allEvents(*r);
	const auto* end = std::get_if<SessionEnd>(&events.back().payload);
	REQUIRE(end != nullptr);
	CHECK(end->reason == SessionEndReason::GameClosed);
}

TEST(writer_thread_refuses_after_stop_and_before_start_and_tolerates_double_calls) {
	TRig rig;
	CHECK(!rig.wt->push(beginMsg(rig.clock, 1), false));  // not started
	rig.wt->sync();                                       // must not hang
	REQUIRE(rig.wt->start());
	CHECK(rig.wt->start());  // idempotent
	rig.wt->stop();
	rig.wt->stop();
	CHECK(!rig.wt->push(beginMsg(rig.clock, 1), false));
	rig.wt->sync();
	CHECK(!rig.wt->healthy());
}

TEST(writer_thread_flushes_by_itself_when_the_editor_goes_quiet) {
	PipelineConfig pc;
	pc.flushIntervalMs = 40;
	WriterThreadConfig wc;
	wc.maxWaitMs = 20;
	TRig rig(pc, wc);
	REQUIRE(rig.wt->start());
	rig.wt->push(beginMsg(rig.clock, 2), false);
	rig.wt->sync();
	msg::Edit e;
	e.at = rig.clock.steadyMs();
	e.gone = {1};
	rig.wt->push(std::move(e), true);
	rig.wt->sync();
	// no further message: the thread's own deadline must flush the event within a few intervals
	bool flushed = false;
	for (int i = 0; i < 100 && !flushed; ++i) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		flushed = rig.wt->counters().flushes >= 2;  // the start, then the idle flush
	}
	CHECK(flushed);
	rig.wt->stop();
}

TEST(writer_thread_timer_runs_on_the_writer_thread_once) {
	WriterThreadConfig wc;
	wc.maxWaitMs = 500;  // the timer must wake the thread by itself, not wait for this
	TRig rig({}, wc);
	REQUIRE(rig.wt->start());
	std::promise<std::thread::id> fired;
	auto fut = fired.get_future();
	std::atomic<int> count{0};
	const auto t0 = std::chrono::steady_clock::now();
	rig.wt->setTimer(30, [&] {
		if (count.fetch_add(1) == 0) fired.set_value(std::this_thread::get_id());
	});
	REQUIRE(fut.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
	const auto elapsed = std::chrono::steady_clock::now() - t0;
	CHECK(fut.get() != std::this_thread::get_id());
	CHECK(elapsed >= std::chrono::milliseconds(25));
	CHECK(elapsed < std::chrono::milliseconds(400));
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	CHECK_EQ(count.load(), 1);  // one-shot
	rig.wt->stop();
}

TEST(writer_thread_timer_can_be_replaced_and_cleared) {
	TRig rig;
	REQUIRE(rig.wt->start());
	std::atomic<int> a{0}, b{0}, c{0};
	rig.wt->setTimer(40, [&] { ++a; });
	rig.wt->setTimer(40, [&] { ++b; });  // replaces the first
	rig.wt->setTimer(40, [&] { ++c; });
	rig.wt->clearTimer();                // cancels the third
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	CHECK_EQ(a.load(), 0);
	CHECK_EQ(b.load(), 0);
	CHECK_EQ(c.load(), 0);
	rig.wt->setTimer(10, [&] { ++a; throw std::runtime_error("a timer callback that throws"); });
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	CHECK_EQ(a.load(), 1);
	CHECK(rig.wt->healthy());  // the thread survived the exception
	rig.wt->stop();
}

TEST(writer_thread_overload_refuses_edits_but_never_control_messages) {
	// block the writer thread inside the file factory, so nothing is consumed while we push
	std::promise<void> gate;
	std::shared_future<void> open = gate.get_future().share();
	std::atomic<bool> inFactory{false};
	SystemClock clock;
	auto file = std::make_shared<MemoryFileState>();
	WriterThreadConfig wc;
	wc.maxQueueWeight = 100;
	WriterThread wt(wc, PipelineConfig{}, [&, file](const ltl::rec::SessionParams&) -> Result<std::unique_ptr<Writer>> {
		inFactory = true;
		open.wait();
		return Writer::create(std::make_unique<MemoryFile>(file), fu::testHeader());
	}, clock);
	REQUIRE(wt.start());
	wt.push(beginMsg(clock, 1), false);
	while (!inFactory.load()) std::this_thread::yield();
	int accepted = 0, refused = 0;
	for (int i = 0; i < 50; ++i) {
		msg::Edit e;
		e.at = clock.steadyMs();
		for (ObjectId k = 0; k < 30; ++k) {  // weight 30 each: the cap of 100 is hit quickly
			msg::Observed o;
			o.record.rid = 1000 + static_cast<ObjectId>(i * 30) + k;
			o.record.key = 1;
			e.observed.push_back(o);
		}
		if (wt.push(std::move(e), true)) ++accepted; else ++refused;
	}
	CHECK(refused > 0);
	CHECK(accepted >= 1);
	CHECK(wt.push(msg::Bookmark{clock.steadyMs(), "control"}, false));  // control messages always get in
	CHECK(wt.push(msg::EndSession{clock.steadyMs(), clock.wallUnixMs(), SessionEndReason::SavedAndExited}, false));
	CHECK(wt.queueStats().dropped >= static_cast<std::uint64_t>(refused));
	gate.set_value();
	wt.sync();
	wt.stop();
	const fake::Replay rp = fake::replayFile(file);
	CHECK_EQ(fake::countEvents<Bookmark>(rp.events), 1u);
}

TEST(writer_thread_reports_a_failed_disk_through_healthy) {
	SystemClock clock;
	auto file = std::make_shared<MemoryFileState>();
	WriterThread wt(WriterThreadConfig{}, PipelineConfig{}, [file](const ltl::rec::SessionParams&) -> Result<std::unique_ptr<Writer>> {
		return Writer::create(std::make_unique<MemoryFile>(file), fu::testHeader());
	}, clock);
	REQUIRE(wt.start());
	wt.push(beginMsg(clock, 3), false);
	wt.sync();
	CHECK(wt.healthy());
	file->writeBudget = 20;
	msg::Edit e;
	e.at = clock.steadyMs();
	for (ObjectId k = 0; k < 500; ++k) {
		msg::Observed o;
		o.record.rid = 100 + k;
		o.record.key = 1;
		o.record.x = static_cast<float>(k);
		e.observed.push_back(o);
	}
	wt.push(std::move(e), true);
	wt.push(msg::KeyframeNow{clock.steadyMs(), KeyframeReason::Manual, true, std::nullopt}, false);
	wt.sync();
	CHECK(!wt.healthy());
	CHECK(wt.counters().failed);
	wt.stop();
}

// The production topology without the game: the recorder on this thread, the pipeline on the writer
// thread, a fake editor in between. The same scripted sessions as in test_recorder.cpp.
TEST(writer_thread_full_sessions_through_the_recorder) {
	for (std::uint64_t seed = 1; seed <= 12; ++seed) {
		ManualClock clock;  // thread-safe: the writer thread reads it too
		auto file = std::make_shared<MemoryFileState>();
		PipelineConfig pc;
		pc.keyframeEveryEvents = 25;
		WriterThreadConfig wc;
		wc.maxWaitMs = 5;
		WriterThread wt(wc, pc, [file](const ltl::rec::SessionParams&) -> Result<std::unique_ptr<Writer>> {
			return Writer::create(std::make_unique<MemoryFile>(file), fu::testHeader());
		}, clock);
		REQUIRE(wt.start());
		fake::FakeEditor ed;
		ed.clock = &clock;
		Recorder recorder(RecorderConfig{}, ed, wt, clock, ed.armFn());
		ed.R = &recorder;
		Rng r(seed * 31);
		for (int i = 0; i < 60; ++i) ed.spawn(fake::makeObject(static_cast<std::uint32_t>(1 + r.below(20)), 15.0f * static_cast<float>(i), 15));
		REQUIRE(recorder.beginSession());
		for (int a = 0; a < 120; ++a) {
			switch (r.below(8)) {
				case 0: case 1: ed.placeOne(fake::makeObject(static_cast<std::uint32_t>(1 + r.below(20)), static_cast<float>(r.range(0, 5000)), static_cast<float>(r.range(0, 600)))); break;
				case 2: if (!ed.order.empty()) ed.select({ed.order[r.below(ed.order.size())], ed.order[r.below(ed.order.size())]}); break;
				case 3: ed.drag(static_cast<float>(r.range(-90, 90)), static_cast<float>(r.range(-30, 30)), 5, 16, r.chance(0.5)); break;
				case 4: ed.deleteSelected(); break;
				case 5: ed.undo(r.chance(0.5)); break;
				case 6: ed.save(); break;
				default: ed.advance(static_cast<std::uint64_t>(r.range(1, 300))); break;
			}
		}
		ed.advance(2000);
		recorder.endSession(SessionEndReason::SavedAndExited);
		wt.sync();
		wt.stop();
		const fake::Replay rp = fake::replayFile(file);
		CHECK(fake::canonicalObjects(rp.finalState) == ed.canonicalObjects());
		CHECK_EQ(ed.deadReads, 0u);
		if (th::failures() != 0) break;
	}
}
