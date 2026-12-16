// Pure logic: sample accumulator used by the Phase 0 benchmark (and later by the
// per-frame time-budget code). No GD headers.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace ltl {

struct Summary {
	std::size_t n = 0;
	double mean = 0, p50 = 0, p95 = 0, p99 = 0, max = 0;
};

class SampleSet {
	std::vector<double> v_;
public:
	void reserve(std::size_t n) { v_.reserve(n); }
	void add(double x) { v_.push_back(x); }
	void clear() { v_.clear(); }
	std::size_t size() const { return v_.size(); }

	// Nearest-rank percentile, p in [0,100]. Empty set -> 0.
	static double percentileSorted(const std::vector<double>& s, double p) {
		if (s.empty()) return 0.0;
		if (p <= 0) return s.front();
		if (p >= 100) return s.back();
		auto rank = static_cast<std::size_t>(std::ceil(p / 100.0 * static_cast<double>(s.size())));
		return s[(std::max<std::size_t>)(rank, 1) - 1];
	}

	Summary summarize() const {
		Summary r;
		r.n = v_.size();
		if (v_.empty()) return r;
		std::vector<double> s = v_;
		std::sort(s.begin(), s.end());
		double sum = 0;
		for (double x : s) sum += x;
		r.mean = sum / static_cast<double>(s.size());
		r.p50 = percentileSorted(s, 50);
		r.p95 = percentileSorted(s, 95);
		r.p99 = percentileSorted(s, 99);
		r.max = s.back();
		return r;
	}
};

} // namespace ltl
