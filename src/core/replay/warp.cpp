#include "core/replay/warp.hpp"

#include <algorithm>
#include <cmath>

namespace ltl::replay {

WarpConfig sanitized(WarpConfig c) {
	c.idleThresholdMs = (std::max)(c.idleThresholdMs, kMinGapMs);
	c.idleThresholdMs = (std::min)(c.idleThresholdMs, std::uint64_t{24} * 3'600'000);
	c.idleCompressedMs = (std::min)(c.idleCompressedMs, c.idleThresholdMs);
	if (!(c.adaptiveMin >= 0.05)) c.adaptiveMin = 0.05;
	c.adaptiveMin = (std::min)(c.adaptiveMin, 1.0);
	if (!(c.adaptiveMax >= 1.0)) c.adaptiveMax = 1.0;
	c.adaptiveMax = (std::min)(c.adaptiveMax, 20.0);
	if (!(c.adaptiveStrength >= 0.0)) c.adaptiveStrength = 0.0;
	c.adaptiveStrength = (std::min)(c.adaptiveStrength, 1.0);
	return c;
}

namespace {

// Playing-speed multiplier of every kBinMs bin (> 1 = plays faster than the recording's own pace). Empty = 1 everywhere.
std::vector<double> adaptiveMultipliers(const Timeline& tl, const WarpConfig& cfg) {
	std::vector<double> mult;
	if (!cfg.adaptive || cfg.adaptiveStrength <= 0.0 || tl.activityEvents < cfg.adaptiveMinEvents || tl.density.empty()) return mult;
	const std::size_t bins = static_cast<std::size_t>((tl.total() + kBinMs - 1) / kBinMs);
	if (bins == 0) return mult;
	const auto at = [&](std::ptrdiff_t i) -> double {
		return (i >= 0 && static_cast<std::size_t>(i) < tl.density.size()) ? static_cast<double>(tl.density[static_cast<std::size_t>(i)]) : 0.0;
	};
	std::vector<double> smooth(bins);
	std::vector<double> busy;
	for (std::size_t i = 0; i < bins; ++i) {
		const auto k = static_cast<std::ptrdiff_t>(i);
		smooth[i] = (at(k - 1) + 2.0 * at(k) + at(k + 1)) / 4.0;
		if (smooth[i] > 0.0) busy.push_back(smooth[i]);
	}
	if (busy.empty()) return mult;
	std::nth_element(busy.begin(), busy.begin() + static_cast<std::ptrdiff_t>(busy.size() / 2), busy.end());
	const double ref = busy[busy.size() / 2];
	mult.resize(bins);
	for (std::size_t i = 0; i < bins; ++i)
		mult[i] = std::clamp(std::pow(ref / (std::max)(smooth[i], 0.25), cfg.adaptiveStrength), cfg.adaptiveMin, cfg.adaptiveMax);
	return mult;
}

} // namespace

TimeWarp TimeWarp::build(const Timeline& tl, const WarpConfig& configIn) {
	const WarpConfig cfg = sanitized(configIn);
	TimeWarp tw;
	tw.totalRt_ = tl.total();

	std::vector<Gap> gaps;
	if (cfg.idleCompression)
		for (const Gap& g : tl.gaps)
			if (g.length() > cfg.idleThresholdMs && g.rt0 < tw.totalRt_) gaps.push_back(Gap{g.rt0, (std::min)(g.rt1, tw.totalRt_)});
	const std::vector<double> mult = adaptiveMultipliers(tl, cfg);

	double w = 0.0;
	const auto push = [&](std::uint64_t rt0, double rate) {
		if (!tw.segs_.empty() && tw.segs_.back().rate == rate && rate > 0.0) return;  // same speed as the previous piece: one piece
		tw.segs_.push_back(Seg{rt0, w, rate});
	};
	const auto normal = [&](std::uint64_t a, std::uint64_t b) {
		if (a >= b) return;
		if (mult.empty()) {
			push(a, 1.0);
			w += static_cast<double>(b - a);
			return;
		}
		std::uint64_t x = a;
		while (x < b) {
			const std::size_t bin = static_cast<std::size_t>(x / kBinMs);
			const std::uint64_t y = (std::min)(b, static_cast<std::uint64_t>(bin + 1) * kBinMs);
			const double rate = bin < mult.size() ? 1.0 / mult[bin] : 1.0;
			push(x, rate);
			w += static_cast<double>(y - x) * rate;
			x = y;
		}
	};

	std::uint64_t pos = 0;
	for (const Gap& g : gaps) {
		normal(pos, g.rt0);
		const double len = (std::min)(static_cast<double>(cfg.idleCompressedMs), static_cast<double>(g.length()));
		push(g.rt0, len / static_cast<double>(g.length()));
		w += len;
		tw.skippedRt_ += g.length() - static_cast<std::uint64_t>(len);
		pos = g.rt1;
	}
	normal(pos, tw.totalRt_);
	tw.totalW_ = w;
	if (tw.segs_.empty() && tw.totalRt_ > 0) tw.segs_.push_back(Seg{0, 0.0, 1.0});
	return tw;
}

double TimeWarp::toWarped(std::uint64_t rt) const {
	if (segs_.empty()) return 0.0;
	if (rt >= totalRt_) return totalW_;
	auto it = std::upper_bound(segs_.begin(), segs_.end(), rt, [](std::uint64_t v, const Seg& s) { return v < s.rt0; });
	if (it != segs_.begin()) --it;
	return it->w0 + static_cast<double>(rt - it->rt0) * it->rate;
}

std::uint64_t TimeWarp::toRecording(double w) const {
	if (segs_.empty()) return 0;
	if (!(w > 0.0)) w = 0.0;  // also catches NaN
	if (w >= totalW_) return totalRt_;
	auto it = std::upper_bound(segs_.begin(), segs_.end(), w, [](double v, const Seg& s) { return v < s.w0; });
	if (it != segs_.begin()) --it;
	const std::uint64_t next = (it + 1 != segs_.end()) ? (it + 1)->rt0 : totalRt_;
	if (!(it->rate > 0.0)) return it->rt0;
	const double drt = (w - it->w0) / it->rate;
	std::uint64_t rt = it->rt0 + static_cast<std::uint64_t>(std::floor(drt + 1e-6));
	if (next > it->rt0 && rt >= next) rt = next - 1;
	return rt;
}

} // namespace ltl::replay
