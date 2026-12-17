// Pure logic: the background thread that owns the Pipeline, and with it every byte of disk I/O the
// recorder does. The editor thread talks to it only through push(), which takes a mutex for a few
// instructions and never waits for the disk (queue.hpp). No GD headers.
//
// The thread also runs one one-shot timer for the recorder (the "settle" timer that reads a finished
// drag a moment after the last hook call). The timer callback runs on THIS thread, so it may only do
// thread-safe things: the platform glue uses it to ask the game's main thread to call Recorder::poll().
#pragma once
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include "core/rec/pipeline.hpp"
#include "core/rec/queue.hpp"

namespace ltl::rec {

struct WriterThreadConfig {
	std::size_t maxQueueWeight = 2'000'000;  // droppable messages are refused above this many objects in flight
	std::uint64_t maxWaitMs = 1'000;         // the longest the thread sleeps without looking at its deadlines
	// Runs once on the writer thread before it takes its first message (an exception is swallowed). The Windows
	// glue uses it to lower the thread's priority, so recording can never compete with the game's own threads.
	std::function<void()> onThreadStart;
};

class WriterThread final : public IMessageSink {
public:
	WriterThread(const WriterThreadConfig& cfg, const PipelineConfig& pipelineCfg, std::shared_ptr<ISessionStorage> storage, const IClock& clock, LogFn log = {});
	WriterThread(const WriterThreadConfig& cfg, const PipelineConfig& pipelineCfg, WriterFactory factory, const IClock& clock, LogFn log = {});
	~WriterThread() override;
	WriterThread(const WriterThread&) = delete;
	WriterThread& operator=(const WriterThread&) = delete;

	// Starts the thread (idempotent). Returns false if the system refused to create it.
	bool start();

	// IMessageSink. Never blocks. False = refused (queue over its cap, or the thread is stopping).
	bool push(Message&& m, bool droppable) override;
	// False once the pipeline latched a failure (disk full, ...): the recorder then stops capturing.
	bool healthy() const override { return !failed_.load(std::memory_order_acquire) && !stopped_.load(std::memory_order_acquire); }

	// Blocks until every message accepted before this call has been processed (tests, shutdown paths).
	void sync();

	// Drains the queue, ends a session that is still open (reason GameClosed), closes the file and joins
	// the thread. Idempotent; the destructor calls it.
	void stop();

	// Runs `fn` on the writer thread once, `delayMs` from now. Replaces a timer that is still pending.
	void setTimer(std::uint64_t delayMs, std::function<void()> fn);
	void clearTimer();

	PipelineCounters counters() const { return pipeline_.counters(); }
	BoundedQueue<Message>::Stats queueStats() const { return queue_.stats(); }

private:
	void run();
	std::uint64_t msUntilTimer() const;
	void fireTimerIfDue();
	void markProcessed();

	WriterThreadConfig cfg_;
	const IClock& clock_;
	LogFn log_;
	Pipeline pipeline_;
	BoundedQueue<Message> queue_;
	std::thread thread_;
	std::atomic<bool> started_{false};
	std::atomic<bool> stopped_{false};
	std::atomic<bool> failed_{false};
	std::atomic<bool> exited_{false};  // the thread function has returned

	std::atomic<std::uint64_t> accepted_{0};
	std::uint64_t processed_ = 0;  // guarded by syncMu_
	std::mutex syncMu_;
	std::condition_variable syncCv_;

	mutable std::mutex timerMu_;
	std::function<void()> timerFn_;
	std::uint64_t timerAt_ = 0;
	bool timerSet_ = false;
};

} // namespace ltl::rec
