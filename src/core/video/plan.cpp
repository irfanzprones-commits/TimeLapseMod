#include "core/video/plan.hpp"

#include <algorithm>
#include <cmath>

namespace ltl::video {

namespace {
constexpr std::uint64_t kMaxFrames = 60ull * 60 * 60 * 3;  // three hours of video at 60 fps
}

bool FramePlan::build(const replay::Timeline& timeline, const PlanSpec& spec, std::string& error) {
	replay::WarpConfig cfg;
	cfg.idleCompression = spec.skipIdle;
	cfg.idleThresholdMs = static_cast<std::uint64_t>(std::max(0.5, spec.idleAfterSeconds) * 1000.0);
	cfg.idleCompressedMs = static_cast<std::uint64_t>(std::max(0.0, spec.idleToSeconds) * 1000.0);
	warp_ = replay::TimeWarp::build(timeline, cfg);
	pieces_.clear();
	total_ = hold_ = 0;
	fps_ = std::clamp(spec.fps, 1, 240);

	const std::uint64_t end = warp_.totalRecording();
	std::vector<TimeRange> ranges = spec.ranges;
	if (ranges.empty()) ranges.push_back({0, end});
	double warped = 0.0;
	for (const TimeRange& r : ranges) {
		Piece p;
		p.from = std::min(r.fromMs, end);
		p.to = std::min(r.toMs, end);
		if (p.to <= p.from) continue;
		p.w0 = warp_.toWarped(p.from);
		p.step = warp_.toWarped(p.to) - p.w0;  // the whole length for now
		warped += p.step;
		pieces_.push_back(p);
	}
	if (pieces_.empty()) {
		error = end == 0 ? "The recording is empty" : "The chosen times are outside the recording";
		return false;
	}
	speed_ = spec.fitSeconds > 0 ? std::max(warped / (spec.fitSeconds * 1000.0), 0.001) : std::clamp(spec.speed, 0.001, 100000.0);
	double expected = 0.0;
	for (const Piece& p : pieces_) expected += p.step / speed_ * fps_ / 1000.0;
	if (expected > static_cast<double>(kMaxFrames)) {
		error = "The video would be over three hours: use a higher speed";
		return false;
	}
	for (Piece& p : pieces_) {
		const double length = p.step;
		p.count = std::max<std::uint64_t>(1, static_cast<std::uint64_t>(length / speed_ * fps_ / 1000.0 + 0.5));
		p.step = length / static_cast<double>(p.count);
		p.first = total_;
		total_ += p.count;
	}
	// one frame for the very end of the last piece, then the hold
	hold_ = 1 + static_cast<std::uint64_t>(std::clamp(spec.holdEndSeconds, 0, 600)) * static_cast<std::uint64_t>(fps_);
	total_ += hold_;
	return true;
}

FramePlan::Frame FramePlan::at(std::uint64_t index) const {
	if (pieces_.empty()) return {};
	if (index >= total_ - hold_) return {pieces_.back().to, false};
	std::size_t lo = 0, hi = pieces_.size() - 1;
	while (lo < hi) {
		const std::size_t mid = (lo + hi + 1) / 2;
		if (pieces_[mid].first <= index) lo = mid;
		else hi = mid - 1;
	}
	const Piece& p = pieces_[lo];
	const std::uint64_t k = index - p.first;
	if (k == 0) return {p.from, true};
	const std::uint64_t rt = warp_.toRecording(p.w0 + p.step * static_cast<double>(k));
	return {std::clamp(rt, p.from, p.to), false};
}

} // namespace ltl::video
