#include "core/replay/clock.hpp"

#include <algorithm>
#include <cmath>

namespace ltl::replay {

PlaybackClock::PlaybackClock(ClockConfig cfg) : cfg_(cfg) {
	if (!(cfg_.minSpeed > 0.0)) cfg_.minSpeed = 0.25;
	if (!(cfg_.maxSpeed >= cfg_.minSpeed)) cfg_.maxSpeed = cfg_.minSpeed;
	if (cfg_.maxFrameDtMs == 0) cfg_.maxFrameDtMs = 1;
	speed_ = std::clamp(cfg_.defaultSpeed, cfg_.minSpeed, cfg_.maxSpeed);
}

void PlaybackClock::setEnd(double warpedEnd) {
	end_ = warpedEnd > 0.0 ? warpedEnd : 0.0;
	if (pos_ > end_) pos_ = end_;
	if (fit_) refit();
}

void PlaybackClock::refit() {
	const double raw = end_ / static_cast<double>(fitTargetMs_);
	saturated_ = raw < cfg_.minSpeed || raw > cfg_.maxSpeed;
	speed_ = std::clamp(raw, cfg_.minSpeed, cfg_.maxSpeed);
}

void PlaybackClock::fitToDuration(std::uint64_t targetMs) {
	fitTargetMs_ = targetMs == 0 ? 1 : targetMs;
	fit_ = true;
	refit();
}

void PlaybackClock::play() {
	if (atEnd() && end_ > 0.0 && endBehavior_ == EndBehavior::Stop) pos_ = 0.0;
	playing_ = true;
}

void PlaybackClock::pause() { playing_ = false; }

void PlaybackClock::toggle() {
	if (playing_) pause();
	else play();
}

void PlaybackClock::setSpeed(double speed) {
	fit_ = false;
	saturated_ = false;
	speed_ = std::clamp(std::isnan(speed) ? cfg_.defaultSpeed : speed, cfg_.minSpeed, cfg_.maxSpeed);
}

void PlaybackClock::setSpeedOverride(double speed) {
	override_ = std::clamp(std::isnan(speed) ? cfg_.defaultSpeed : speed, cfg_.minSpeed, cfg_.maxSpeed);
}

double PlaybackClock::speedUp() {
	fit_ = false;
	saturated_ = false;
	for (int i = 0; i < kSpeedLadderSize; ++i) {
		if (kSpeedLadder[i] > speed_ * 1.0000001) {
			speed_ = std::clamp(kSpeedLadder[i], cfg_.minSpeed, cfg_.maxSpeed);
			return speed_;
		}
	}
	speed_ = cfg_.maxSpeed;
	return speed_;
}

double PlaybackClock::slowDown() {
	fit_ = false;
	saturated_ = false;
	for (int i = kSpeedLadderSize - 1; i >= 0; --i) {
		if (kSpeedLadder[i] < speed_ / 1.0000001) {
			speed_ = std::clamp(kSpeedLadder[i], cfg_.minSpeed, cfg_.maxSpeed);
			return speed_;
		}
	}
	speed_ = cfg_.minSpeed;
	return speed_;
}

void PlaybackClock::seek(double warped) {
	if (!(warped > 0.0)) warped = 0.0;
	pos_ = (std::min)(warped, end_);
}

double PlaybackClock::advance(std::uint64_t realDtMs) {
	if (!playing_) return 0.0;
	const double dt = static_cast<double>((std::min)(realDtMs, cfg_.maxFrameDtMs));
	const double before = pos_;
	const double limit = hasCeiling_ ? (std::max)(pos_, (std::min)(ceiling_, end_)) : end_;
	pos_ = (std::min)(limit, pos_ + effectiveSpeed() * dt);
	if (pos_ >= end_ && endBehavior_ == EndBehavior::Stop) playing_ = false;
	return pos_ - before;
}

} // namespace ltl::replay
