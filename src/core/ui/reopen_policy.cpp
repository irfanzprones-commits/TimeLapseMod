#include "core/ui/reopen_policy.hpp"

#include <algorithm>

namespace ltl::ui {

bool ReopenPolicy::ready(double nowMs) const noexcept {
	if (nowMs < lastMs_) return true;  // the clock went back: waiting for it to catch up could take for ever
	return nowMs - lastMs_ >= cfg_.minGapMs;
}

ReopenPolicy::Begin ReopenPolicy::begin(double nowMs, bool automatic) {
	Begin out;
	lastMs_ = nowMs;
	if (automatic) {
		autos_.push_back(nowMs);
		autos_.erase(std::remove_if(autos_.begin(), autos_.end(), [&](double t) { return nowMs - t > cfg_.windowMs; }), autos_.end());
		if (!gaveUp_ && autos_.size() >= cfg_.maxAutomatic) {
			gaveUp_ = true;
			out.justGaveUp = true;
		}
	}
	out.live = !gaveUp_;
	return out;
}

} // namespace ltl::ui
