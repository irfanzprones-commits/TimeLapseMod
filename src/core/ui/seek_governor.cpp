#include "core/ui/seek_governor.hpp"

#include <algorithm>
#include <cmath>

namespace ltl::ui {

namespace {
double clamp01(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }
} // namespace

void SeekGovernor::begin() {
	have_ = false;
	final_ = false;
	dragging_ = true;
	sought_ = false;
	earliest_ = 0.0;
}

void SeekGovernor::request(double fraction) {
	if (std::isnan(fraction)) return;
	target_ = clamp01(fraction);
	have_ = true;
	final_ = false;
}

void SeekGovernor::jump(double fraction) {
	if (std::isnan(fraction)) return;
	sought_ = false;
	request(fraction);
}

void SeekGovernor::end(double fraction) {
	dragging_ = false;
	if (!std::isnan(fraction)) target_ = clamp01(fraction);
	else if (!have_) return;  // nothing was asked for and nothing is given
	have_ = true;
	final_ = true;
}

void SeekGovernor::reset() {
	have_ = false;
	final_ = false;
	dragging_ = false;
	sought_ = false;
	earliest_ = 0.0;
	lastCost_ = 0.0;
}

std::optional<double> SeekGovernor::next(double nowMs) {
	if (!have_) return std::nullopt;
	if (!final_ && nowMs < earliest_) return std::nullopt;
	if (sought_ && std::fabs(target_ - lastSought_) <= cfg_.epsilon) {
		have_ = false;
		final_ = false;
		return std::nullopt;
	}
	have_ = false;
	final_ = false;
	inFlight_ = target_;
	return target_;
}

void SeekGovernor::done(double nowMs, double costMs) {
	sought_ = true;
	lastSought_ = inFlight_;
	lastCost_ = costMs > 0.0 && std::isfinite(costMs) ? costMs : 0.0;
	earliest_ = nowMs + (std::min)(lastCost_ * cfg_.costFactor, cfg_.maxIntervalMs);
}

} // namespace ltl::ui
