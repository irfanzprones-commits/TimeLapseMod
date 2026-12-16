#include "core/ui/scrubber.hpp"

#include <algorithm>
#include <cmath>

#include "core/ui/format.hpp"

namespace ltl::ui {

ScrubberStamp stampOf(const replay::Timeline& tl, const replay::TimeWarp& warp, double trackWidth) {
	ScrubberStamp s;
	s.totalRecording = tl.total();
	s.totalWarped = warp.totalWarped();
	s.bookmarks = tl.bookmarks.size();
	s.sessions = tl.sessions.size();
	s.density = tl.density.size();
	s.width = trackWidth;
	return s;
}

double fractionAtX(double x, double width) {
	if (!(width > 0.0) || std::isnan(x)) return 0.0;
	const double f = x / width;
	return f < 0.0 ? 0.0 : (f > 1.0 ? 1.0 : f);
}

double xAtFraction(double fraction, double width) {
	if (!(width > 0.0) || std::isnan(fraction)) return 0.0;
	const double f = fraction < 0.0 ? 0.0 : (fraction > 1.0 ? 1.0 : fraction);
	return f * width;
}

namespace {

double fractionOf(const replay::TimeWarp& warp, std::uint64_t rt) {
	const double total = warp.totalWarped();
	if (!(total > 0.0)) return 0.0;
	const double f = warp.toWarped(rt) / total;
	return f < 0.0 ? 0.0 : (f > 1.0 ? 1.0 : f);
}

} // namespace

ScrubberModel buildScrubber(const replay::Timeline& tl, const replay::TimeWarp& warp, double trackWidth, const ScrubberConfig& cfg) {
	ScrubberModel m;
	m.width = trackWidth > 0.0 && std::isfinite(trackWidth) ? trackWidth : 0.0;
	m.totalWarped = warp.totalWarped();
	m.totalRecording = tl.total();
	if (m.width <= 0.0 || !(m.totalWarped > 0.0)) return m;

	// ---- bookmarks: sorted by time, neighbours closer than minTickGapPt form one mark
	std::vector<const replay::Mark*> marks;
	marks.reserve(tl.bookmarks.size());
	for (const auto& b : tl.bookmarks) marks.push_back(&b);
	std::stable_sort(marks.begin(), marks.end(), [](const replay::Mark* a, const replay::Mark* b) { return a->rt < b->rt; });
	for (const replay::Mark* b : marks) {
		const double x = fractionOf(warp, b->rt) * m.width;
		if (!m.bookmarks.empty() && x - m.bookmarks.back().x < cfg.minTickGapPt) {
			BookmarkMark& last = m.bookmarks.back();
			++last.count;
			last.label = std::to_string(last.count) + " bookmarks";
			continue;
		}
		BookmarkMark bm;
		bm.x = x;
		bm.rt = b->rt;
		bm.label = b->label;
		m.bookmarks.push_back(std::move(bm));
	}

	// ---- session starts (the first one is the start of the line)
	for (std::size_t i = 1; i < tl.sessions.size(); ++i) m.sessionStarts.push_back(fractionOf(warp, tl.sessions[i].rtStart) * m.width);

	// ---- the activity profile: events per second of RECORDING time in each column, as a fraction of the busiest column.
	// A column of the warped line covers [rt0, rt1] of the recording; the density bins (kBinMs of recording time) are summed
	// with prefix sums, a partly covered bin counting its covered part.
	const std::size_t cols = (std::min)(cfg.maxColumns, static_cast<std::size_t>((std::max)(1.0, std::ceil(m.width / cfg.columnPt))));
	m.columnWidth = m.width / static_cast<double>(cols);
	const auto& dens = tl.density;
	if (!dens.empty() && tl.total() > 0) {
		std::vector<double> prefix(dens.size() + 1, 0.0);
		for (std::size_t i = 0; i < dens.size(); ++i) prefix[i + 1] = prefix[i] + dens[i];
		auto cumulative = [&](std::uint64_t rt) {
			const double pos = static_cast<double>(rt) / static_cast<double>(replay::kBinMs);
			const std::size_t i = static_cast<std::size_t>(pos);
			if (i >= dens.size()) return prefix.back();
			return prefix[i] + dens[i] * (pos - static_cast<double>(i));
		};
		std::vector<double> rate(cols, 0.0);
		double peak = 0.0;
		for (std::size_t c = 0; c < cols; ++c) {
			const double w0 = m.totalWarped * static_cast<double>(c) / static_cast<double>(cols);
			const double w1 = m.totalWarped * static_cast<double>(c + 1) / static_cast<double>(cols);
			const std::uint64_t r0 = warp.toRecording(w0);
			const std::uint64_t r1 = warp.toRecording(w1);
			if (r1 <= r0) continue;
			rate[c] = (cumulative(r1) - cumulative(r0)) / static_cast<double>(r1 - r0);
			peak = (std::max)(peak, rate[c]);
		}
		m.activity.assign(cols, 0);
		if (peak > 0.0) {
			for (std::size_t c = 0; c < cols; ++c) {
				// the square root keeps a quiet stretch visible next to a burst
				const double v = std::sqrt(rate[c] / peak) * 255.0;
				m.activity[c] = static_cast<std::uint8_t>(v < 0.0 ? 0.0 : (v > 255.0 ? 255.0 : std::floor(v + 0.5)));
			}
		}
	}
	return m;
}

const BookmarkMark* markAt(const ScrubberModel& m, double x, double tolerancePt) {
	const BookmarkMark* best = nullptr;
	double bestD = tolerancePt;
	for (const auto& b : m.bookmarks) {
		const double d = std::fabs(b.x - x);
		if (d <= bestD) {
			bestD = d;
			best = &b;
		}
	}
	return best;
}

std::string hoverText(const ScrubberModel& m, const replay::TimeWarp& warp, double x, double bookmarkTolerancePt) {
	if (m.empty()) return {};
	const double f = fractionAtX(x, m.width);
	const std::uint64_t rt = warp.toRecording(f * m.totalWarped);
	std::string s = formatClock(rt) + " / " + formatClock(m.totalRecording);
	if (const BookmarkMark* b = markAt(m, x, bookmarkTolerancePt)) {
		s += " - ";
		s += b->label.empty() ? std::string("bookmark") : ellipsize(b->label, 40);
	}
	return s;
}

bool nextBookmark(const replay::Timeline& tl, std::uint64_t rt, std::uint64_t& out) {
	bool found = false;
	for (const auto& b : tl.bookmarks) {
		if (b.rt > rt && (!found || b.rt < out)) {
			out = b.rt;
			found = true;
		}
	}
	return found;
}

bool previousBookmark(const replay::Timeline& tl, std::uint64_t rt, std::uint64_t& out, std::uint64_t graceMs) {
	bool found = false;
	for (const auto& b : tl.bookmarks) {
		if (b.rt + graceMs <= rt && (!found || b.rt > out)) {
			out = b.rt;
			found = true;
		}
	}
	return found;
}

} // namespace ltl::ui
