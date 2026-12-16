// Phase 6 tests: the flush barrier the viewer uses before it opens the recording of the editor that is open.
// What it promises: when wait() returns true, everything the writer had been given before requestFlush() is in the file;
// it never changes what is recorded; it never blocks the caller of requestFlush(); it is released when nothing can come any more.
#include <atomic>
#include <chrono>
#include <thread>
#include "core/rec/flush_barrier.hpp"
#include "live_rig.hpp"
#include "stack.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace std::chrono_literals;

namespace {

std::string theFile(stack::StackRig& rig) {
	const auto names = rig.dir.list(".gdtl");
	REQUIRE_OK(names);
	REQUIRE_EQ(names->size(), 1);
	return names->front();
}

std::vector<Event> eventsInTheFile(stack::StackRig& rig) {
	auto r = rf::open(rig.dir, theFile(rig));
	REQUIRE_OK(r);
	return fu::allEvents(*r);
}

// Events that the pipeline has appended but the file does not hold yet: the autosave runs right after the first of them, the
// rest wait for the next one.
void leaveUnflushed(stack::StackRig& rig, std::uint64_t seed) {
	Rng r(seed);
	const auto place = [&](int n) {
		for (int i = 0; i < n; ++i)
			rig.ed->placeOne(fake::makeObject(static_cast<std::uint32_t>(1 + r.below(20)), static_cast<float>(r.range(0, 5000)), static_cast<float>(r.range(0, 600))));
	};
	rig.advance(6000);
	place(1);
	rig.advance(100);
	place(4);
	rig.advance(150);
}

struct RefusingSink final : rec::IMessageSink {
	int pushed = 0;
	bool push(rec::Message&&, bool) override {
		++pushed;
		return false;
	}
};

} // namespace

TEST(a_barrier_puts_everything_the_pipeline_was_given_into_the_file) {
	for (std::uint64_t seed = 1; seed <= 8; ++seed) {
		stack::StackRig rig;
		rig.boot();
		REQUIRE(rig.open({"Barrier " + std::to_string(seed), "", ""}, {}, rf::levelObjects(25, seed)));
		stack::scenario(rig, seed, 15);
		leaveUnflushed(rig, seed);
		REQUIRE(eventsInTheFile(rig).size() < rig.pipeline->counters().events);  // (the test is only worth something if this holds)
		auto barrier = rec::requestFlush(rig.sink);
		REQUIRE(barrier != nullptr);
		CHECK(barrier->wait(0ms));  // the rig is synchronous: released already
		CHECK_EQ(eventsInTheFile(rig).size(), rig.pipeline->counters().events);
	}
}

TEST(a_barrier_changes_nothing_that_is_recorded) {
	for (std::uint64_t seed = 1; seed <= 5; ++seed) {
		std::vector<Event> plain, barred;
		for (int variant = 0; variant < 2; ++variant) {
			stack::StackRig rig;
			rig.boot();
			REQUIRE(rig.open({"Same " + std::to_string(seed), "", ""}, {}, rf::levelObjects(20, seed)));
			for (int round = 0; round < 6; ++round) {
				stack::scenario(rig, seed * 10 + static_cast<std::uint64_t>(round), 8);
				if (variant == 1) {
					auto b = rec::requestFlush(rig.sink);
					REQUIRE(b != nullptr);
					CHECK(b->released());
				}
			}
			rig.close(true);
			(variant == 0 ? plain : barred) = eventsInTheFile(rig);
		}
		REQUIRE_EQ(plain.size(), barred.size());
		CHECK(fu::sameEvents(plain, barred, plain.size()));
	}
}

TEST(a_barrier_is_released_when_nothing_is_being_recorded) {
	stack::StackRig rig;
	rig.boot();  // no session was opened
	auto barrier = rec::requestFlush(rig.sink);
	REQUIRE(barrier != nullptr);
	CHECK(barrier->wait(0ms));
	// ... and once the session is over, too
	REQUIRE(rig.open({"Over", "", ""}, {}, rf::levelObjects(5, 1)));
	rig.close(true);
	auto after = rec::requestFlush(rig.sink);
	REQUIRE(after != nullptr);
	CHECK(after->wait(0ms));
	CHECK(rig.pipeline->counters().events > 0u);
}

TEST(a_barrier_nobody_releases_times_out_and_a_refusing_sink_gives_none) {
	rec::FlushBarrier lonely;
	const auto t0 = std::chrono::steady_clock::now();
	CHECK(!lonely.wait(30ms));
	CHECK(std::chrono::steady_clock::now() - t0 >= 25ms);
	CHECK(!lonely.released());
	lonely.onEnd(false);
	CHECK(lonely.wait(0ms));  // the feed ending releases it as well

	RefusingSink refusing;
	CHECK(rec::requestFlush(refusing) == nullptr);
	CHECK_EQ(refusing.pushed, 1);  // nothing else was tried
}

TEST(the_real_writer_thread_releases_a_barrier_waited_on_by_another_thread_and_the_file_is_complete) {
	fu::TempDir dir;
	const std::filesystem::path path = dir.path / "barrier.gdtl";
	rec::SystemClock clock;
	rec::WriterThread wt(rec::WriterThreadConfig{}, rec::PipelineConfig{}, [&](const rec::SessionParams&) -> Result<std::unique_ptr<Writer>> {
		auto f = StdFile::open(path, StdFile::Mode::CreateTruncate);
		if (!f) return unexpected(f.error());
		return Writer::create(std::move(*f), fu::testHeader());
	}, clock);
	REQUIRE(wt.start());

	rec::msg::BeginSession b;
	b.at = clock.steadyMs();
	b.params.wallClockUnixMs = clock.wallUnixMs();
	b.params.gdVersion = 2091;
	b.params.modVersion = "t";
	for (int i = 1; i <= 20; ++i) {
		ObjectRecord r;
		r.rid = static_cast<ObjectId>(i);
		r.key = 1;
		r.x = static_cast<float>(15 * i);
		b.initial.objects.push_back(r);
	}
	b.initial.nextRid = 21;
	CHECK(wt.push(std::move(b), false));

	std::uint64_t action = 0;
	ObjectId nextRid = 1000;
	for (int round = 0; round < 40; ++round) {
		for (int i = 0; i < 10; ++i) {
			rec::msg::Edit e;
			e.at = clock.steadyMs();
			e.action = ++action;
			rec::msg::Observed o;
			o.record.rid = nextRid++;
			o.record.key = static_cast<std::uint32_t>(1 + action % 5);
			o.record.x = static_cast<float>(action * 3 % 4000);
			e.observed.push_back(o);
			CHECK(wt.push(std::move(e), true));
		}
		auto barrier = rec::requestFlush(wt);
		REQUIRE(barrier != nullptr);
		// the waiting side is another thread, as in the viewer: it must see the release the writer thread gives
		std::atomic<bool> released{false};
		std::thread waiter([&] { released = barrier->wait(5000ms); });
		waiter.join();
		REQUIRE(released.load());
		// a reader that opens the file now sees every event pushed before the barrier
		auto f = StdFile::open(path, StdFile::Mode::ReadOnly);
		REQUIRE_OK(f);
		auto reader = Reader::open(std::move(*f));
		REQUIRE_OK(reader);
		CHECK_EQ(fu::allEvents(*reader).size(), wt.counters().events);
	}
	wt.stop();
}
