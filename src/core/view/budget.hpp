// Pure logic: a per-frame time budget. No GD headers.
// The scene does its work in small steps ("operations": create a sprite, move a sprite, ...) and asks allow() before every
// one. allow() says no once the frame has used up its time, so a frame costs about `limitMs` however much work is waiting;
// what is left waits for the next frame. Two guarantees: at least `minOps` operations are always allowed (a tiny budget
// cannot starve the scene), and the clock is read only at operation number minOps, minOps + stride, minOps + 2 * stride, ...
// so a frame can run over its limit by at most `stride - 1` operations. The clock is injected so tests can use a made-up one.
#pragma once
#include <cstddef>
#include <functional>
#include <utility>

namespace ltl::view {

class FrameBudget {
public:
	using NowFn = std::function<double()>;  // monotonic milliseconds

	explicit FrameBudget(NowFn now = {}) : now_(std::move(now)) {}

	void begin(double limitMs, std::size_t minOps, std::size_t stride = 4) {
		limitMs_ = limitMs;
		minOps_ = minOps;
		stride_ = stride == 0 ? 1 : stride;
		ops_ = 0;
		exhausted_ = false;
		start_ = now_ ? now_() : 0.0;
	}

	// May the caller do one more operation? (Counts it when the answer is yes.)
	bool allow() {
		if (ops_ >= minOps_) {
			if (exhausted_) return false;
			if ((ops_ - minOps_) % stride_ == 0 && now_ && now_() - start_ >= limitMs_) {
				exhausted_ = true;
				return false;
			}
		}
		++ops_;
		return true;
	}

	bool exhausted() const { return exhausted_; }
	std::size_t ops() const { return ops_; }
	double spentMs() const { return now_ ? now_() - start_ : 0.0; }

private:
	NowFn now_;
	double limitMs_ = 0.0;
	std::size_t minOps_ = 0;
	std::size_t stride_ = 4;
	std::size_t ops_ = 0;
	bool exhausted_ = false;
	double start_ = 0.0;
};

} // namespace ltl::view
