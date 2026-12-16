#include "core/ui/async_open.hpp"

#include <exception>
#include <utility>

#include "core/gdtl/io.hpp"
#include "core/gdtl/reader.hpp"

namespace ltl::ui {

AsyncOpen::AsyncOpen(Job job) {
	// The thread starts last, after every member it touches is constructed.
	worker_ = std::thread([this, j = std::move(job)]() mutable { run(std::move(j)); });
}

AsyncOpen::~AsyncOpen() {
	cancel();
	if (worker_.joinable()) worker_.join();
}

void AsyncOpen::run(Job job) {
	State outcome = State::Failed;
	try {
		if (!job) {
			error_ = "no job";
		} else {
			auto r = job(ctl_);
			if (r && *r) {
				engine_ = std::move(*r);
				outcome = State::Done;
			} else if (r) {
				error_ = "the recording could not be opened";
			} else if (ctl_.cancel.load()) {
				outcome = State::Cancelled;
			} else {
				error_ = describe(r.error());
			}
		}
	} catch (const std::exception& e) {
		error_ = std::string("unexpected error: ") + e.what();
	} catch (...) {
		error_ = "unexpected error";
	}
	if (outcome == State::Done && ctl_.cancel.load()) {  // cancelled just as it finished: nobody wants the engine
		engine_.reset();
		outcome = State::Cancelled;
	}
	state_.store(outcome, std::memory_order_release);  // publishes engine_ and error_
}

double AsyncOpen::progress() const {
	const std::uint64_t total = ctl_.eventsTotal.load();
	if (total == 0) return -1.0;
	const double p = static_cast<double>(ctl_.eventsDone.load()) / static_cast<double>(total);
	return p > 1.0 ? 1.0 : p;
}

std::unique_ptr<replay::ReplayEngine> AsyncOpen::take() {
	if (state() != State::Done) return nullptr;
	return std::move(engine_);
}

Result<std::shared_ptr<const gdtl::Reader>> AsyncOpen::readerAt(const std::filesystem::path& path) {
	LTL_ASSIGN(auto file, gdtl::StdFile::open(path, gdtl::StdFile::Mode::ReadOnly));
	LTL_ASSIGN(auto reader, gdtl::Reader::open(std::move(file)));
	return std::make_shared<const gdtl::Reader>(std::move(reader));
}

AsyncOpen::Job AsyncOpen::fileJob(std::filesystem::path path, replay::EngineConfig cfg) {
	return [path = std::move(path), cfg](replay::ScanControl& ctl) -> Result<std::unique_ptr<replay::ReplayEngine>> {
		LTL_ASSIGN(auto reader, readerAt(path));
		return replay::ReplayEngine::createFromFile(std::move(reader), cfg, &ctl);
	};
}

AsyncOpen::Job AsyncOpen::liveJob(ReaderSource openReader, std::shared_ptr<replay::LiveHub> hub, replay::EngineConfig cfg,
	std::shared_ptr<std::atomic<bool>> live) {
	return [openReader = std::move(openReader), hub = std::move(hub), cfg, live = std::move(live)](
	           replay::ScanControl& ctl) -> Result<std::unique_ptr<replay::ReplayEngine>> {
		if (!openReader) return fail(ErrorCode::InvalidState, "no recording to open");
		LTL_ASSIGN(auto reader, openReader());
		LTL_ASSIGN(auto opening, replay::openWithLive(std::move(reader), hub));
		if (live) live->store(opening.live);
		return replay::ReplayEngine::create(std::move(opening.sessions), cfg, &ctl);
	};
}

AsyncOpen::Job AsyncOpen::liveFileJob(std::filesystem::path path, std::shared_ptr<replay::LiveHub> hub, replay::EngineConfig cfg,
	std::shared_ptr<std::atomic<bool>> live) {
	return liveJob([path = std::move(path)] { return readerAt(path); }, std::move(hub), cfg, std::move(live));
}

} // namespace ltl::ui
