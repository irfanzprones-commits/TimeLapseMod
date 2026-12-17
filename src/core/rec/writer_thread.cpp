#include "core/rec/writer_thread.hpp"

#include <algorithm>
#include <chrono>
#include <limits>

namespace ltl::rec {

namespace {
constexpr std::uint64_t kNever = std::numeric_limits<std::uint64_t>::max();
}

WriterThread::WriterThread(const WriterThreadConfig& cfg, const PipelineConfig& pipelineCfg, std::shared_ptr<ISessionStorage> storage, const IClock& clock, LogFn log)
	: cfg_(cfg), clock_(clock), log_(log), pipeline_(pipelineCfg, std::move(storage), clock, log), queue_(cfg.maxQueueWeight) {}

WriterThread::WriterThread(const WriterThreadConfig& cfg, const PipelineConfig& pipelineCfg, WriterFactory factory, const IClock& clock, LogFn log)
	: WriterThread(cfg, pipelineCfg, makeFactoryStorage(std::move(factory)), clock, std::move(log)) {}

WriterThread::~WriterThread() { stop(); }

bool WriterThread::start() {
	if (started_.exchange(true)) return !stopped_.load();
	try {
		thread_ = std::thread([this] { run(); });
	} catch (const std::exception& e) {
		started_ = false;
		failed_ = true;
		if (log_) log_(LogLevel::Error, std::string("could not start the recorder thread, recording is off: ") + e.what());
		return false;
	}
	return true;
}

bool WriterThread::push(Message&& m, bool droppable) {
	if (stopped_.load(std::memory_order_acquire) || !started_.load(std::memory_order_acquire)) return false;
	const std::size_t weight = weightOf(m);
	// Count the message before it can possibly be processed, so sync() never waits for a number it cannot reach.
	accepted_.fetch_add(1, std::memory_order_acq_rel);
	if (!queue_.push(std::move(m), weight, droppable)) {
		accepted_.fetch_sub(1, std::memory_order_acq_rel);
		return false;
	}
	return true;
}

void WriterThread::markProcessed() {
	{
		std::lock_guard<std::mutex> lock(syncMu_);
		++processed_;
	}
	syncCv_.notify_all();
}

void WriterThread::sync() {
	if (!started_.load()) return;
	const std::uint64_t target = accepted_.load(std::memory_order_acquire);
	std::unique_lock<std::mutex> lock(syncMu_);
	syncCv_.wait(lock, [&] { return processed_ >= target || exited_.load(std::memory_order_acquire) || stopped_.load(std::memory_order_acquire); });
}

void WriterThread::stop() {
	if (!started_.load()) {
		stopped_ = true;
		return;
	}
	if (!stopped_.exchange(true)) {
		queue_.close();
		syncCv_.notify_all();
	}
	if (thread_.joinable()) thread_.join();
}

void WriterThread::setTimer(std::uint64_t delayMs, std::function<void()> fn) {
	{
		std::lock_guard<std::mutex> lock(timerMu_);
		timerFn_ = std::move(fn);
		timerAt_ = clock_.steadyMs() + delayMs;
		timerSet_ = true;
	}
	queue_.wake();
}

void WriterThread::clearTimer() {
	std::lock_guard<std::mutex> lock(timerMu_);
	timerSet_ = false;
	timerFn_ = nullptr;
}

std::uint64_t WriterThread::msUntilTimer() const {
	std::lock_guard<std::mutex> lock(timerMu_);
	if (!timerSet_) return kNever;
	const std::uint64_t now = clock_.steadyMs();
	return timerAt_ > now ? timerAt_ - now : 0;
}

void WriterThread::fireTimerIfDue() {
	std::function<void()> fn;
	{
		std::lock_guard<std::mutex> lock(timerMu_);
		if (!timerSet_ || clock_.steadyMs() < timerAt_) return;
		fn = std::move(timerFn_);
		timerFn_ = nullptr;
		timerSet_ = false;
	}
	if (!fn) return;
	try {
		fn();
	} catch (...) {
		// A timer callback that throws must not take the writer thread down; the recorder's own safety nets still hold.
	}
}

void WriterThread::run() {
	if (cfg_.onThreadStart) {
		try {
			cfg_.onThreadStart();
		} catch (...) {
		}
	}
	for (;;) {
		Message m;
		BoundedQueue<Message>::Pop r = BoundedQueue<Message>::Pop::Timeout;
		try {
			const std::uint64_t waitMs = (std::min)({cfg_.maxWaitMs, pipeline_.msUntilFlushDue(), msUntilTimer()});
			r = queue_.pop(m, std::chrono::milliseconds(static_cast<std::chrono::milliseconds::rep>(waitMs)));
			if (r == BoundedQueue<Message>::Pop::Item) {
				pipeline_.process(std::move(m));  // noexcept: a failure latches the pipeline instead of throwing
				// Publish a failure BEFORE releasing sync(): whoever waited for this message must see its effects.
				if (pipeline_.failed()) failed_.store(true, std::memory_order_release);
				markProcessed();
			}
			if (r != BoundedQueue<Message>::Pop::Closed) {
				pipeline_.flushIfDue();
				fireTimerIfDue();
				if (pipeline_.failed()) failed_.store(true, std::memory_order_release);
			}
		} catch (...) {
			failed_.store(true, std::memory_order_release);  // e.g. bad_alloc in the queue; recording stops, the game does not
			if (log_) log_(LogLevel::Error, "recorder thread: unexpected exception, recording is off");
			break;
		}
		if (r == BoundedQueue<Message>::Pop::Closed) break;
	}
	pipeline_.finishOnExit();
	if (pipeline_.failed()) failed_.store(true, std::memory_order_release);
	{
		std::lock_guard<std::mutex> lock(syncMu_);
		exited_.store(true, std::memory_order_release);
	}
	syncCv_.notify_all();
}

} // namespace ltl::rec
