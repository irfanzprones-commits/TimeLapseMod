// Pure logic: the queue between the editor thread (one producer) and the writer thread (one consumer).
// push() never waits for the consumer: it takes a mutex for a few instructions and returns. When the
// queue holds more than `maxWeight` (about "objects in flight") it refuses droppable messages instead
// of growing without bound; messages that are not droppable (session control) are always accepted.
// No GD headers.
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>

namespace ltl::rec {

template <class T>
class BoundedQueue {
public:
	enum class Pop { Item, Timeout, Closed };

	struct Stats {
		std::uint64_t pushed = 0;
		std::uint64_t dropped = 0;
		std::uint64_t popped = 0;
		std::size_t peakWeight = 0;
		std::size_t peakCount = 0;
	};

	explicit BoundedQueue(std::size_t maxWeight) : maxWeight_(maxWeight) {}

	// Returns false (and drops `item`) only for a droppable item that would exceed the weight cap
	// while something else is already waiting, or after close().
	bool push(T&& item, std::size_t weight, bool droppable) {
		{
			std::lock_guard<std::mutex> lock(m_);
			if (closed_) { ++stats_.dropped; return false; }
			if (droppable && !q_.empty() && weight_ + weight > maxWeight_) { ++stats_.dropped; return false; }
			q_.push_back(Entry{std::move(item), weight});
			weight_ += weight;
			++stats_.pushed;
			if (weight_ > stats_.peakWeight) stats_.peakWeight = weight_;
			if (q_.size() > stats_.peakCount) stats_.peakCount = q_.size();
		}
		cv_.notify_one();
		return true;
	}

	// Waits up to `timeout` for an item. After close() the remaining items are still delivered; Closed is
	// returned once the queue is closed and empty.
	Pop pop(T& out, std::chrono::milliseconds timeout) {
		std::unique_lock<std::mutex> lock(m_);
		if (!cv_.wait_for(lock, timeout, [&] { return !q_.empty() || closed_ || woken_; })) return Pop::Timeout;
		if (q_.empty()) {
			if (closed_) return Pop::Closed;
			woken_ = false;  // woken by wake(): the caller's deadlines changed, so let it look at them
			return Pop::Timeout;
		}
		out = std::move(q_.front().item);
		weight_ -= q_.front().weight;
		q_.pop_front();
		++stats_.popped;
		return Pop::Item;
	}

	void close() {
		{
			std::lock_guard<std::mutex> lock(m_);
			closed_ = true;
		}
		cv_.notify_all();
	}

	// Wakes a waiting pop() without an item (the consumer's own deadline changed).
	void wake() {
		{
			std::lock_guard<std::mutex> lock(m_);
			woken_ = true;
		}
		cv_.notify_all();
	}

	Stats stats() const { std::lock_guard<std::mutex> lock(m_); return stats_; }
	std::size_t size() const { std::lock_guard<std::mutex> lock(m_); return q_.size(); }
	std::size_t weight() const { std::lock_guard<std::mutex> lock(m_); return weight_; }

private:
	struct Entry { T item; std::size_t weight; };
	mutable std::mutex m_;
	std::condition_variable cv_;
	std::deque<Entry> q_;
	std::size_t weight_ = 0;
	std::size_t maxWeight_;
	bool closed_ = false;
	bool woken_ = false;
	Stats stats_;
};

} // namespace ltl::rec
