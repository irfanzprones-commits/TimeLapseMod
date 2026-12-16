// Pure logic: the map between RECORDING time (what happened, in ms, sessions laid end to end) and WARPED time (what the
// viewer plays, in ms at 1x). The recording is never changed: idle compression and adaptive speed exist only here
// (design sec. 6.6, "idle compression is applied only when playing back").
//
//   * Idle compression: a stretch without activity longer than `idleThresholdMs` is played in `idleCompressedMs`.
//   * Adaptive speed (optional, off by default): busy stretches (many edits per second) are stretched, quiet ones are
//     shortened, within bounds, relative to the recording's own typical pace.
//
// The map is piecewise linear, monotone, and cheap to query (binary search). No GD headers.
#pragma once
#include <cstdint>
#include <vector>
#include "core/replay/timeline.hpp"

namespace ltl::replay {

struct WarpConfig {
	bool idleCompression = true;
	std::uint64_t idleThresholdMs = 3'000;   // a gap longer than this is compressed (never below kMinGapMs: shorter gaps are not recorded)
	std::uint64_t idleCompressedMs = 500;    // ... to this much playing time at 1x (never more than the threshold)
	bool adaptive = false;
	double adaptiveMin = 0.25;               // slowest: 1/4 of the recording's pace
	double adaptiveMax = 4.0;                // fastest: 4x the recording's pace
	double adaptiveStrength = 0.5;           // 0 = no adaptation, 1 = proportional to the edit density
	std::uint64_t adaptiveMinEvents = 30;    // fewer activity events than this: the pace says nothing, so no adaptation
};

WarpConfig sanitized(WarpConfig c);

class TimeWarp {
public:
	TimeWarp() = default;
	static TimeWarp build(const Timeline& tl, const WarpConfig& cfg);

	std::uint64_t totalRecording() const { return totalRt_; }
	double totalWarped() const { return totalW_; }

	// Monotone non-decreasing. Inside a compressed gap the position moves linearly.
	double toWarped(std::uint64_t rt) const;
	// The largest recording time whose warped time is <= w (so a zero-length gap is jumped over). w is clamped to [0, total].
	std::uint64_t toRecording(double w) const;

	std::size_t segmentCount() const { return segs_.size(); }
	// How many ms of recording time the compressed gaps hide (for the UI: "idle time skipped").
	std::uint64_t skippedMs() const { return skippedRt_; }

private:
	struct Seg {
		std::uint64_t rt0 = 0;
		double w0 = 0;
		double rate = 1;  // warped ms per recording ms
	};
	std::vector<Seg> segs_;
	std::uint64_t totalRt_ = 0;
	double totalW_ = 0;
	std::uint64_t skippedRt_ = 0;
};

} // namespace ltl::replay
