#include "gd/open_job.hpp"

#include <chrono>
#include <thread>

#include "core/rec/flush_barrier.hpp"
#include "core/replay/live.hpp"
#include "core/store/session_store.hpp"

namespace ltl::gd {

namespace {
constexpr int kLiveAttachWaitMs = 5000;  // how long the open waits for the writer to take the live tap before it opens the file as it is
}

// The job the worker thread runs to open the recording of the editor that is open. It captures copies and shared pointers only:
// the recorder host may be torn down (game exit) while it runs.
//   1. wait until the writer has flushed what it was given: until the hub has heard that it is attached (the writer flushes the file
//      first) or, with no hub, until the barrier is released, so that the file holds what the recorder had written;
//   2. find the file THIS editor session writes: the store's last successful open must be newer than the one before the session;
//   3. open and scan it (the file is still being written: the reader takes what is flushed); with the hub, join the session being
//      recorded to it, so that the engine goes on with what is written from now on. `live` says whether that was done.
// The writer being too busy to take the hub within kLiveAttachWaitMs is not an error: the file is opened as it is (not live; the
// picture is then stale as soon as the hub does attach, and the viewer opens the recording again by itself).
ltl::ui::AsyncOpen::Job recordingOpenJob(RecordingSource src, ltl::replay::EngineConfig cfg, std::shared_ptr<std::atomic<bool>> live) {
	return [src = std::move(src), cfg, live = std::move(live)](ltl::replay::ScanControl& ctl) -> ltl::Result<std::unique_ptr<ltl::replay::ReplayEngine>> {
		using namespace std::chrono;
		bool hubReady = false;
		if (src.live) {
			const auto giveUp = steady_clock::now() + milliseconds(kLiveAttachWaitMs);
			while (!(hubReady = src.live->status().attached)) {
				if (ctl.cancel.load()) return ltl::fail(ltl::ErrorCode::InvalidState, "cancelled");
				if (steady_clock::now() >= giveUp) break;
				std::this_thread::sleep_for(milliseconds(5));
			}
		} else if (src.barrier) {
			const auto giveUp = steady_clock::now() + seconds(5);
			while (!src.barrier->wait(milliseconds(50))) {
				if (ctl.cancel.load()) return ltl::fail(ltl::ErrorCode::InvalidState, "cancelled");
				if (steady_clock::now() >= giveUp) break;  // the writer is busy: open what the file has
			}
		}
		if (!src.store) return ltl::fail(ltl::ErrorCode::InvalidState, "there is no recording store");
		const auto report = src.store->lastOpen();
		if (report.sequence <= src.openedBefore || report.file.empty())
			return ltl::fail(ltl::ErrorCode::InvalidState, "this editor session has no recording file (see the Geometry Dash log)");
		const auto path = src.dir / report.file;
		if (hubReady) return ltl::ui::AsyncOpen::liveFileJob(path, src.live, cfg, live)(ctl);
		return ltl::ui::AsyncOpen::fileJob(path, cfg)(ctl);
	};
}

} // namespace ltl::gd
