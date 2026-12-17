// Pure logic: a fixed-size cost histogram for measuring how long the mod's own hook code takes on the
// editor thread ("no measurable editor slowdown" must be something the user can read off the log).
// Constant memory however long the editor stays open: samples go into power-of-two nanosecond buckets.
// Not thread-safe: one meter is used from the editor thread only. No GD headers.
#pragma once
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <string>

namespace ltl::rec {

class CostMeter {
public:
	static constexpr int kBuckets = 40;  // bucket i holds samples in [2^i, 2^(i+1)) ns; the last is open-ended

	void add(std::uint64_t ns) {
		++count_;
		sumNs_ += ns;
		if (ns > maxNs_) maxNs_ = ns;
		int b = ns == 0 ? 0 : static_cast<int>(std::bit_width(ns)) - 1;
		if (b >= kBuckets) b = kBuckets - 1;
		++buckets_[static_cast<std::size_t>(b)];
	}

	std::uint64_t count() const { return count_; }
	std::uint64_t maxNs() const { return maxNs_; }
	double meanNs() const { return count_ == 0 ? 0.0 : static_cast<double>(sumNs_) / static_cast<double>(count_); }

	// Upper bound of the bucket holding the p-th percentile (p in [0,100]); an over-estimate by at most 2x.
	std::uint64_t percentileNs(double p) const {
		if (count_ == 0) return 0;
		auto rank = static_cast<std::uint64_t>(p / 100.0 * static_cast<double>(count_));
		if (rank < 1) rank = 1;
		if (rank > count_) rank = count_;
		std::uint64_t seen = 0;
		for (int i = 0; i < kBuckets; ++i) {
			seen += buckets_[static_cast<std::size_t>(i)];
			if (seen >= rank) {
				const std::uint64_t upper = (i + 1 >= 63) ? ~std::uint64_t{0} : (std::uint64_t{1} << (i + 1));
				return upper < maxNs_ ? upper : maxNs_;  // never report more than the largest sample
			}
		}
		return maxNs_;
	}

	void merge(const CostMeter& o) {
		count_ += o.count_;
		sumNs_ += o.sumNs_;
		if (o.maxNs_ > maxNs_) maxNs_ = o.maxNs_;
		for (std::size_t i = 0; i < buckets_.size(); ++i) buckets_[i] += o.buckets_[i];
	}

private:
	std::array<std::uint64_t, kBuckets> buckets_{};
	std::uint64_t count_ = 0, sumNs_ = 0, maxNs_ = 0;
};

// Measures the scope it lives in. `sampleMask` thins out very frequent hooks: with mask 63 only every
// 64th call is timed (so the meter itself costs next to nothing); 0 times every call.
class ScopedCost {
public:
	ScopedCost(CostMeter& m, std::uint32_t& counter, std::uint32_t sampleMask = 0) {
		if ((++counter & sampleMask) == 0) {
			meter_ = &m;
			start_ = std::chrono::steady_clock::now();
		}
	}
	~ScopedCost() {
		if (meter_) {
			const auto d = std::chrono::steady_clock::now() - start_;
			meter_->add(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count()));
		}
	}
	void cancel() { meter_ = nullptr; }  // the scope turned out to contain work that has its own meter
	ScopedCost(const ScopedCost&) = delete;
	ScopedCost& operator=(const ScopedCost&) = delete;
private:
	CostMeter* meter_ = nullptr;
	std::chrono::steady_clock::time_point start_{};
};

} // namespace ltl::rec
