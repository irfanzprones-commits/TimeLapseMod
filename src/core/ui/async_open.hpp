// Pure logic: opening a recording for the viewer without stopping the game. No GD headers.
//
// The first scan of a recording reads every event (replay::ReplayEngine::create): seconds for a big file. It runs on a worker
// thread of its own; the main thread asks state() and progress() each frame and, once Done, takes the finished engine.
//   * the worker never touches the game, the viewer or the recorder: it gets a job (a function) and returns an engine
//   * cancel() (and the destructor, which also joins) makes the scan stop at its next check
//   * an exception in the job is an error like any other (state Failed), it does not leave the thread
//   * the engine is handed over exactly once, and only by the thread that owns the AsyncOpen
#pragma once
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include "core/gdtl/reader.hpp"
#include "core/replay/engine.hpp"
#include "core/replay/live.hpp"

namespace ltl::ui {

class AsyncOpen {
public:
	enum class State : std::uint8_t { Running, Done, Failed, Cancelled };
	using Job = std::function<Result<std::unique_ptr<replay::ReplayEngine>>(replay::ScanControl&)>;

	// Starts the worker at once.
	explicit AsyncOpen(Job job);
	~AsyncOpen();
	AsyncOpen(const AsyncOpen&) = delete;
	AsyncOpen& operator=(const AsyncOpen&) = delete;

	State state() const { return state_.load(std::memory_order_acquire); }
	bool finished() const { return state() != State::Running; }
	// 0..1 of the events of the opening scan; negative while the total is not known yet.
	double progress() const;
	void cancel() { ctl_.cancel.store(true); }

	// The finished engine; null unless the state is Done, and null the second time.
	std::unique_ptr<replay::ReplayEngine> take();
	// Why it failed (state Failed); empty otherwise, and while it is still running (the worker writes it until then).
	const std::string& error() const {
		static const std::string none;
		return finished() ? error_ : none;
	}

	// The .gdtl file at `path` (which may still be being written: the reader recovers what is flushed), opened for reading.
	static Result<std::shared_ptr<const gdtl::Reader>> readerAt(const std::filesystem::path& path);

	// A job that opens the .gdtl file at `path` (which may still be being written) and scans it.
	static Job fileJob(std::filesystem::path path, replay::EngineConfig cfg = {});

	// A job that opens a recording that is being written together with the viewer's live tap (replay::openWithLive): the engine shows what
	// the file holds and goes on with what the hub is given. `openReader` is called when the job runs. The hub's tap must have been
	// attached, and have heard the attach (hub->status().attached), BEFORE then: the writer flushes the file when it attaches, and that is
	// what makes the file hold everything the hub does not. `live`, when given, is set to whether the engine took the hub's session in
	// (false: no session was being recorded when the tap attached, the engine shows the file as it is).
	using ReaderSource = std::function<Result<std::shared_ptr<const gdtl::Reader>>()>;
	static Job liveJob(ReaderSource openReader, std::shared_ptr<replay::LiveHub> hub, replay::EngineConfig cfg = {},
		std::shared_ptr<std::atomic<bool>> live = nullptr);
	static Job liveFileJob(std::filesystem::path path, std::shared_ptr<replay::LiveHub> hub, replay::EngineConfig cfg = {},
		std::shared_ptr<std::atomic<bool>> live = nullptr);

private:
	void run(Job job);

	replay::ScanControl ctl_;
	std::atomic<State> state_{State::Running};
	std::unique_ptr<replay::ReplayEngine> engine_;
	std::string error_;
	std::thread worker_;
};

} // namespace ltl::ui
