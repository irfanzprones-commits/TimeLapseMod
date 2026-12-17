// Pure logic: reading a recording that is still being written. No GD headers.
//
// The writer thread owns the file; a reader sees only what the writer has handed to the operating system. Attaching a live tap
// makes the pipeline do that first (Pipeline::handle(AttachTap): flush, then tell the tap), so "attach a tap and wait until it has
// heard the attach" is a barrier: everything the writer had been given before the attach is in the file after it.
//
// FlushBarrier is such a tap. It never receives an event: requestFlush() detaches it again right after attaching it. The viewer
// uses it before it opens the recording of the editor that is open when it has no live tap to attach (the live view is switched
// off, or the writer refused the tap); otherwise it attaches its LiveHub, a real tap, which flushes the same way.
//
// wait() is for the viewer's worker thread; requestFlush() is called by whoever feeds the sink (the editor thread), like every
// other message.
#pragma once
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

#include "core/rec/live_tap.hpp"
#include "core/rec/messages.hpp"

namespace ltl::rec {

class FlushBarrier final : public ILiveTap {
public:
	// Blocks until the writer has flushed (or told this tap that its feed is over: there is then nothing left to wait for), or
	// until `timeout` has passed. True if it was released in time.
	bool wait(std::chrono::milliseconds timeout) const {
		std::unique_lock lock(m_);
		return cv_.wait_for(lock, timeout, [this] { return released_; });
	}
	bool released() const {
		std::lock_guard lock(m_);
		return released_;
	}

	void onAttach(const LiveAttach&) override { release(); }
	void onSession(std::uint32_t) override {}
	void onEvent(const gdtl::Event&) override {}
	void onKeyframe(gdtl::TimeMs, gdtl::KeyframeReason, std::shared_ptr<const gdtl::Snapshot>) override {}
	void onEnd(bool) override { release(); }

private:
	void release() {
		{
			std::lock_guard lock(m_);
			released_ = true;
		}
		cv_.notify_all();
	}

	mutable std::mutex m_;
	mutable std::condition_variable cv_;
	bool released_ = false;
};

// Asks `sink` to flush what it has been given and returns the barrier to wait on; null when the sink refused (it has given up,
// so there is nothing to wait for and the file is what it is). Pushes two free control messages and never blocks.
inline std::shared_ptr<FlushBarrier> requestFlush(IMessageSink& sink) {
	auto barrier = std::make_shared<FlushBarrier>();
	if (!sink.push(Message{msg::AttachTap{barrier}}, false)) return nullptr;
	sink.push(Message{msg::DetachTap{barrier.get()}}, false);  // (only its own: a viewer's tap that came after it stays)
	// if this is refused the barrier simply stays attached and receives nothing it needs
	return barrier;
}

} // namespace ltl::rec
