// Phase 6 tests: opening a recording on a worker thread (AsyncOpen).
#include <atomic>
#include <cmath>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include "core/gdtl/io.hpp"
#include "core/ui/async_open.hpp"
#include "file_util.hpp"
#include "harness.hpp"
#include "ui_rig.hpp"

using namespace ltl;
using namespace ltl::ui;
using namespace std::chrono_literals;

namespace {

using EngineResult = Result<std::unique_ptr<replay::ReplayEngine>>;

bool waitFor(const AsyncOpen& a, int ms = 8000) {
	for (int i = 0; i < ms && !a.finished(); ++i) std::this_thread::sleep_for(1ms);
	return a.finished();
}

bool waitUntil(const std::atomic<bool>& flag, int ms = 4000) {
	for (int i = 0; i < ms && !flag.load(); ++i) std::this_thread::sleep_for(1ms);
	return flag.load();
}

// A recording written to a real file (closed, or flushed only when `close` is false: as it is while the game is still recording).
std::filesystem::path writeFile(const std::filesystem::path& dir, const sim::Script& sc, bool close, std::unique_ptr<gdtl::Writer>* keep = nullptr) {
	const std::filesystem::path path = dir / "rec.gdtl";
	auto f = gdtl::StdFile::open(path, gdtl::StdFile::Mode::CreateTruncate);
	REQUIRE_OK(f);
	auto w = gdtl::Writer::create(std::move(*f), fu::testHeader());
	REQUIRE_OK(w);
	fu::playScript(**w, sc);
	if (close) CHECK_OK((*w)->close());
	else CHECK_OK((*w)->flush());
	if (keep) *keep = std::move(*w);
	return path;
}

} // namespace

TEST(a_job_runs_beside_the_caller_and_the_caller_is_never_blocked) {
	rp::Recorded rec = rp::record(ut::smallScript(30));
	std::atomic<bool> release{false}, started{false};
	AsyncOpen a([&](replay::ScanControl& ctl) -> EngineResult {
		started = true;
		while (!release.load()) std::this_thread::sleep_for(1ms);
		return replay::ReplayEngine::createFromFile(rec.reader, {}, &ctl);
	});
	CHECK(!a.finished());  // the constructor returned before the job did
	CHECK(a.state() == AsyncOpen::State::Running);
	CHECK(a.take() == nullptr);  // nothing to take while it runs
	CHECK(a.error().empty());
	CHECK(a.progress() < 0.0);   // the total is not known yet
	REQUIRE(waitUntil(started));
	CHECK(!a.finished());
	release = true;
	REQUIRE(waitFor(a));
	CHECK(a.state() == AsyncOpen::State::Done);
	CHECK(a.error().empty());
	std::unique_ptr<replay::ReplayEngine> e = a.take();
	REQUIRE(e != nullptr);
	CHECK(e->timeline().total() > 0);
	CHECK(a.take() == nullptr);  // exactly once
	CHECK(a.state() == AsyncOpen::State::Done);
}

TEST(the_progress_is_the_share_of_the_events_scanned_and_never_more_than_all) {
	std::atomic<int> step{0};
	AsyncOpen a([&](replay::ScanControl& ctl) -> EngineResult {
		ctl.eventsTotal = 200;
		ctl.eventsDone = 50;
		step = 1;
		while (step.load() < 2) std::this_thread::sleep_for(1ms);
		ctl.eventsDone = 500;  // a scan that counted more than it announced
		step = 3;
		while (step.load() < 4) std::this_thread::sleep_for(1ms);
		return fail(ErrorCode::Io, "stop here");
	});
	for (int i = 0; i < 4000 && step.load() < 1; ++i) std::this_thread::sleep_for(1ms);
	REQUIRE_EQ(step.load(), 1);
	CHECK(std::fabs(a.progress() - 0.25) < 1e-12);
	step = 2;
	for (int i = 0; i < 4000 && step.load() < 3; ++i) std::this_thread::sleep_for(1ms);
	CHECK_EQ(a.progress(), 1.0);
	step = 4;
	REQUIRE(waitFor(a));
}

TEST(cancelling_stops_the_job_and_nothing_is_handed_over) {
	std::atomic<bool> started{false};
	AsyncOpen a([&](replay::ScanControl& ctl) -> EngineResult {
		started = true;
		while (!ctl.cancel.load()) std::this_thread::sleep_for(1ms);
		return fail(ErrorCode::Io, "stopped by the caller");
	});
	REQUIRE(waitUntil(started));
	a.cancel();
	REQUIRE(waitFor(a));
	CHECK(a.state() == AsyncOpen::State::Cancelled);
	CHECK(a.error().empty());  // being cancelled is not an error
	CHECK(a.take() == nullptr);
}

TEST(an_engine_that_arrives_just_after_the_cancel_is_dropped) {
	rp::Recorded rec = rp::record(ut::smallScript(31));
	AsyncOpen a([&](replay::ScanControl& ctl) -> EngineResult {
		auto e = replay::ReplayEngine::createFromFile(rec.reader, {}, &ctl);
		ctl.cancel.store(true);  // the user closed the viewer while the last bit was being done
		return e;
	});
	REQUIRE(waitFor(a));
	CHECK(a.state() == AsyncOpen::State::Cancelled);
	CHECK(a.take() == nullptr);
}

TEST(a_failing_job_is_a_failure_with_its_message) {
	AsyncOpen a([](replay::ScanControl&) -> EngineResult { return fail(ErrorCode::Io, "the disk said no"); });
	REQUIRE(waitFor(a));
	CHECK(a.state() == AsyncOpen::State::Failed);
	CHECK(a.error().find("the disk said no") != std::string::npos);
	CHECK(a.take() == nullptr);
}

TEST(a_job_that_throws_or_returns_nothing_is_a_failure_not_a_crash) {
	AsyncOpen a([](replay::ScanControl&) -> EngineResult { throw std::runtime_error("boom"); });
	REQUIRE(waitFor(a));
	CHECK(a.state() == AsyncOpen::State::Failed);
	CHECK(a.error().find("boom") != std::string::npos);
	CHECK(a.take() == nullptr);

	AsyncOpen b([](replay::ScanControl&) -> EngineResult { throw 42; });
	REQUIRE(waitFor(b));
	CHECK(b.state() == AsyncOpen::State::Failed);
	CHECK(!b.error().empty());

	AsyncOpen c([](replay::ScanControl&) -> EngineResult { return std::unique_ptr<replay::ReplayEngine>{}; });
	REQUIRE(waitFor(c));
	CHECK(c.state() == AsyncOpen::State::Failed);
	CHECK(!c.error().empty());

	AsyncOpen d{AsyncOpen::Job{}};
	REQUIRE(waitFor(d));
	CHECK(d.state() == AsyncOpen::State::Failed);
	CHECK(d.error().find("no job") != std::string::npos);
}

TEST(destroying_a_running_open_cancels_it_and_waits_for_the_thread) {
	std::atomic<bool> started{false}, sawCancel{false}, ended{false};
	const auto t0 = std::chrono::steady_clock::now();
	{
		AsyncOpen a([&](replay::ScanControl& ctl) -> EngineResult {
			started = true;
			while (!ctl.cancel.load()) std::this_thread::sleep_for(1ms);
			sawCancel = true;
			std::this_thread::sleep_for(20ms);
			ended = true;
			return fail(ErrorCode::Io, "cancelled");
		});
		REQUIRE(waitUntil(started));
	}  // the destructor asks the job to stop and joins
	CHECK(sawCancel.load());
	CHECK(ended.load());  // it was joined, not abandoned
	CHECK(std::chrono::steady_clock::now() - t0 < 3s);
}

TEST(a_file_job_opens_a_real_recording_the_same_way_as_memory) {
	fu::TempDir dir;
	const sim::Script sc = ut::smallScript(32);
	const std::filesystem::path path = writeFile(dir.path, sc, true);
	AsyncOpen a(AsyncOpen::fileJob(path));
	REQUIRE(waitFor(a));
	REQUIRE(a.state() == AsyncOpen::State::Done);
	std::unique_ptr<replay::ReplayEngine> e = a.take();
	REQUIRE(e != nullptr);
	rp::Recorded rec = rp::record(sc);
	std::unique_ptr<replay::ReplayEngine> mem = rp::engineOf(rec);
	CHECK_EQ(e->timeline().total(), mem->timeline().total());
	CHECK_EQ(e->timeline().sessions.size(), mem->timeline().sessions.size());
	CHECK_EQ(e->timeline().bookmarks.size(), mem->timeline().bookmarks.size());
	CHECK_EQ(a.progress(), 1.0);  // the whole scan was counted
}

TEST(a_file_job_opens_a_recording_that_is_still_being_written) {
	fu::TempDir dir;
	const sim::Script sc = ut::smallScript(33, 1, 100);
	std::unique_ptr<gdtl::Writer> keep;
	const std::filesystem::path path = writeFile(dir.path, sc, false, &keep);  // flushed, not closed: no footer yet
	AsyncOpen a(AsyncOpen::fileJob(path));
	REQUIRE(waitFor(a));
	CHECK(a.state() == AsyncOpen::State::Done);
	std::unique_ptr<replay::ReplayEngine> e = a.take();
	REQUIRE(e != nullptr);
	CHECK(e->timeline().total() > 0);
	keep.reset();
}

TEST(a_file_job_on_a_missing_or_damaged_file_fails_with_a_message) {
	fu::TempDir dir;
	AsyncOpen missing(AsyncOpen::fileJob(dir.path / "nothing-here.gdtl"));
	REQUIRE(waitFor(missing));
	CHECK(missing.state() == AsyncOpen::State::Failed);
	CHECK(!missing.error().empty());
	const std::filesystem::path junk = dir.path / "junk.gdtl";
	{
		std::ofstream f(junk, std::ios::binary);
		for (int i = 0; i < 4000; ++i) f.put(static_cast<char>((i * 31 + 7) & 0xFF));
	}
	AsyncOpen damaged(AsyncOpen::fileJob(junk));
	REQUIRE(waitFor(damaged));
	CHECK(damaged.state() == AsyncOpen::State::Failed);
	CHECK(!damaged.error().empty());
	CHECK(damaged.take() == nullptr);
	const std::filesystem::path empty = dir.path / "empty.gdtl";
	{
		std::ofstream f(empty, std::ios::binary);
	}
	AsyncOpen none(AsyncOpen::fileJob(empty));
	REQUIRE(waitFor(none));
	CHECK(none.state() == AsyncOpen::State::Failed);
}

TEST(many_opens_started_and_dropped_at_every_moment_do_not_hang_or_leak) {
	rp::Recorded rec = rp::record(ut::smallScript(34, 1, 60));
	int done = 0, dropped = 0;
	for (int i = 0; i < 60; ++i) {
		AsyncOpen a([&](replay::ScanControl& ctl) -> EngineResult {
			if (i % 3 == 0) std::this_thread::sleep_for(std::chrono::microseconds(100 * (i % 7)));
			return replay::ReplayEngine::createFromFile(rec.reader, {}, &ctl);
		});
		if (i % 2 == 0) {  // polled to the end
			REQUIRE(waitFor(a));
			if (a.state() == AsyncOpen::State::Done) {
				CHECK(a.take() != nullptr);
				++done;
			}
		} else {           // dropped at whatever point the job is at
			if (i % 4 == 1) a.cancel();
			++dropped;
		}
	}
	CHECK_EQ(done, 30);
	CHECK_EQ(dropped, 30);
}
