// One monotonic clock, in milliseconds, for everything on the viewer's side of the game glue: the times of input events, of
// frames and of the replay view's own clock. They must be the same clock: the viewer compares them (the seek governor, tooltips,
// the double-click window).
#pragma once
#include <chrono>

namespace ltl::gd {

inline double steadyNowMs() {
	using Clock = std::chrono::steady_clock;
	static Clock::time_point const t0 = Clock::now();
	return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

} // namespace ltl::gd
