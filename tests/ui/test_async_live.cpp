// Phase 7 tests: opening a recording that is still being written, together with the viewer's live tap (AsyncOpen::liveJob).
// The recorder is the Tee of the replay tests (a real Writer and a real LiveHub, fed the way the pipeline feeds them).
#include <atomic>
#include <chrono>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include "core/ui/async_open.hpp"
#include "file_util.hpp"
#include "harness.hpp"
#include "ui_live_rig.hpp"

using namespace ltl;
using namespace ltl::ui;
using namespace std::chrono_literals;

namespace {

bool waitFor(const AsyncOpen& a, int ms = 8000) {
	for (int i = 0; i < ms && !a.finished(); ++i) std::this_thread::sleep_for(1ms);
	return a.finished();
}

using ReaderResult = Result<std::shared_ptr<const gdtl::Reader>>;

// The reader is opened here, on the test's own thread, and handed to the job when it asks: opening one uses the check macros, whose
// counters are not for other threads (ThreadSanitizer says so). The file has what it has now, as when the job opens it.
AsyncOpen::ReaderSource readerOf(lv::Tee& tee) {
	std::shared_ptr<const gdtl::Reader> reader = tee.reader();
	return [reader]() -> ReaderResult { return reader; };
}

} // namespace

TEST(a_live_job_opens_the_recording_with_the_hubs_session_and_the_engine_goes_on_growing) {
	sim::Script sc = ut::liveScript(11, 1, 300);
	lv::Tee tee(sc);
	tee.playTo(tee.units() / 2);
	auto hub = tee.attach();  // attached first, as the game's side does; the file is read after that
	auto live = std::make_shared<std::atomic<bool>>(false);
	AsyncOpen job(AsyncOpen::liveJob(readerOf(tee), hub, {}, live));
	REQUIRE(waitFor(job));
	REQUIRE(job.state() == AsyncOpen::State::Done);
	CHECK(job.error().empty());
	CHECK(live->load());
	std::unique_ptr<replay::ReplayEngine> engine = job.take();
	REQUIRE(engine != nullptr);
	const std::uint64_t before = engine->timeline().total();
	CHECK(before > 0);
	CHECK(!engine->timeline().sessions.back().complete);  // the session is still being recorded
	// the recorder goes on: the engine sees it grow (it reads the hub, not the file)
	tee.playTo(tee.units());
	REQUIRE_OK(engine->refresh(true));
	CHECK(engine->timeline().total() > before);
	CHECK(engine->timeline().sessions.back().complete);
	// and the picture is the one a direct opening of the same two things gives
	auto direct = replay::openWithLive(tee.reader(), hub);
	REQUIRE_OK(direct);
	auto reference = replay::ReplayEngine::create(std::move(direct->sessions));
	REQUIRE_OK(reference);
	CHECK_EQ(lv::timelineDiff(engine->timeline(), (*reference)->timeline()), "");
}

TEST(a_live_job_says_when_nothing_was_being_recorded_and_shows_the_file_as_it_is) {
	sim::Script sc = ut::liveScript(12, 1, 120);
	lv::Tee tee(sc);
	tee.playTo(tee.units());  // the whole session, ended
	tee.close();
	auto hub = tee.attach();  // nothing is being recorded now
	auto live = std::make_shared<std::atomic<bool>>(true);
	AsyncOpen job(AsyncOpen::liveJob(readerOf(tee), hub, {}, live));
	REQUIRE(waitFor(job));
	REQUIRE(job.state() == AsyncOpen::State::Done);
	CHECK(!live->load());  // set to what the opening found, over what it was
	std::unique_ptr<replay::ReplayEngine> engine = job.take();
	REQUIRE(engine != nullptr);
	CHECK(engine->timeline().total() > 0);
	CHECK(engine->timeline().sessions.back().complete);
}

TEST(a_live_job_takes_the_engine_settings_and_works_without_a_place_to_say_if_it_was_live) {
	sim::Script sc = ut::liveScript(13, 1, 150);
	lv::Tee tee(sc);
	tee.playTo(tee.units() / 2);
	auto hub = tee.attach();
	replay::EngineConfig cfg;
	cfg.clock.defaultSpeed = 4.0;
	cfg.warp.idleCompression = false;
	AsyncOpen job(AsyncOpen::liveJob(readerOf(tee), hub, cfg));  // (no `live` given)
	REQUIRE(waitFor(job));
	REQUIRE(job.state() == AsyncOpen::State::Done);
	std::unique_ptr<replay::ReplayEngine> engine = job.take();
	REQUIRE(engine != nullptr);
	CHECK_EQ(engine->clock().speed(), 4.0);
	// the same recording with the default settings plays at the default speed
	AsyncOpen plain(AsyncOpen::liveJob(readerOf(tee), hub));
	REQUIRE(waitFor(plain));
	std::unique_ptr<replay::ReplayEngine> other = plain.take();
	REQUIRE(other != nullptr);
	CHECK_EQ(other->clock().speed(), 1.0);
}

TEST(a_live_job_that_cannot_read_the_file_fails_with_the_reason_and_hands_over_nothing) {
	sim::Script sc = ut::liveScript(14, 1, 60);
	lv::Tee tee(sc);
	tee.playTo(tee.units() / 2);
	auto hub = tee.attach();
	auto live = std::make_shared<std::atomic<bool>>(false);
	AsyncOpen refused(AsyncOpen::liveJob([]() -> ReaderResult { return fail(ErrorCode::Io, "the file is gone"); }, hub, {}, live));
	REQUIRE(waitFor(refused));
	CHECK(refused.state() == AsyncOpen::State::Failed);
	CHECK(refused.error().find("the file is gone") != std::string::npos);
	CHECK(refused.take() == nullptr);
	CHECK(!live->load());
	AsyncOpen nothing(AsyncOpen::liveJob(nullptr, hub));
	REQUIRE(waitFor(nothing));
	CHECK(nothing.state() == AsyncOpen::State::Failed);
	CHECK_EQ(nothing.error(), "InvalidState: no recording to open");  // said in words, and with its code
	// a file that is not there at all
	fu::TempDir dir;
	AsyncOpen missing(AsyncOpen::liveFileJob(dir.path / "nothing-here.gdtl", hub));
	REQUIRE(waitFor(missing));
	CHECK(missing.state() == AsyncOpen::State::Failed);
	CHECK(!missing.error().empty());
}

TEST(a_live_job_asks_for_the_recording_once) {
	sim::Script sc = ut::liveScript(18, 1, 80);
	lv::Tee tee(sc);
	tee.playTo(tee.units() / 2);
	auto hub = tee.attach();
	std::atomic<int> reads{0};
	std::shared_ptr<const gdtl::Reader> reader = tee.reader();
	AsyncOpen job(AsyncOpen::liveJob(
		[&reads, reader]() -> ReaderResult {
			++reads;
			return reader;
		},
		hub));
	REQUIRE(waitFor(job));
	REQUIRE(job.state() == AsyncOpen::State::Done);
	CHECK_EQ(reads.load(), 1);
}

TEST(a_live_file_job_reads_the_file_at_its_path_and_passes_the_hub_the_settings_and_the_answer_on) {
	sim::Script sc = ut::liveScript(17, 1, 200);
	lv::Tee tee(sc);
	tee.playTo(tee.units() / 2);
	auto hub = tee.attach();  // everything written so far is in the file now
	fu::TempDir dir;
	const auto path = dir.path / "live.gdtl";
	{
		std::ofstream out(path, std::ios::binary);
		const auto& bytes = tee.file()->data;
		out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		REQUIRE(out.good());
	}
	replay::EngineConfig cfg;
	cfg.clock.defaultSpeed = 4.0;
	auto live = std::make_shared<std::atomic<bool>>(false);
	AsyncOpen job(AsyncOpen::liveFileJob(path, hub, cfg, live));
	REQUIRE(waitFor(job));
	REQUIRE(job.state() == AsyncOpen::State::Done);
	CHECK(job.error().empty());
	CHECK(live->load());  // the file's last session is the one the hub follows
	std::unique_ptr<replay::ReplayEngine> engine = job.take();
	REQUIRE(engine != nullptr);
	CHECK_EQ(engine->clock().speed(), 4.0);
	const std::uint64_t before = engine->timeline().total();
	CHECK(before > 0);
	CHECK(!engine->timeline().sessions.back().complete);
	// the recorder goes on: the engine learns of it from the hub (the file on the disk is not read again)
	tee.playTo(tee.units());
	REQUIRE_OK(engine->refresh(true));
	CHECK(engine->timeline().total() > before);
	CHECK(engine->timeline().sessions.back().complete);
}

TEST(a_live_job_on_a_file_that_was_read_before_the_hub_attached_is_an_error_not_a_wrong_picture) {
	sim::Script sc = ut::liveScript(15, 1, 200);
	lv::Tee tee(sc);
	tee.playTo(tee.units() / 3);
	tee.flush();
	auto early = tee.reader();  // read BEFORE the attach: it lacks what the hub does not have either
	tee.playTo(tee.units() / 2);
	auto hub = tee.attach();
	AsyncOpen job(AsyncOpen::liveJob([early]() -> ReaderResult { return early; }, hub));
	REQUIRE(waitFor(job));
	CHECK(job.state() == AsyncOpen::State::Failed);
	CHECK(!job.error().empty());
	CHECK(job.take() == nullptr);
}

TEST(a_live_job_can_be_cancelled_and_the_progress_counts_the_scan) {
	sim::Script sc = ut::liveScript(16, 1, 400);
	lv::Tee tee(sc);
	tee.playTo(tee.units() / 2);
	auto hub = tee.attach();
	std::atomic<bool> release{false};
	std::shared_ptr<const gdtl::Reader> reader = tee.reader();
	AsyncOpen job(AsyncOpen::liveJob(
		[&release, reader]() -> ReaderResult {
			while (!release.load()) std::this_thread::sleep_for(1ms);
			return reader;
		},
		hub));
	CHECK(!job.finished());
	job.cancel();
	release = true;
	REQUIRE(waitFor(job));
	CHECK(job.state() == AsyncOpen::State::Cancelled);
	CHECK(job.take() == nullptr);
	// not cancelled: the scan is counted and ends at the whole
	AsyncOpen whole(AsyncOpen::liveJob(readerOf(tee), hub));
	REQUIRE(waitFor(whole));
	REQUIRE(whole.state() == AsyncOpen::State::Done);
	CHECK(whole.progress() >= 0.0);
	CHECK(whole.progress() <= 1.0);
}
