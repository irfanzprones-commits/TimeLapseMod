// Pure logic: which moment of the recording each frame of an exported video shows. No GD headers.
//
// The pieces to keep are given in recording time. Inside them the video runs at `speed` times the recording; with idle
// skipping, a stretch without edits longer than `idleAfterSeconds` is first shortened to `idleToSeconds`.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "core/replay/timeline.hpp"
#include "core/replay/warp.hpp"
#include "core/video/options.hpp"

namespace ltl::video {

struct PlanSpec {
	int fps = 60;
	double speed = 8.0;
	int fitSeconds = 0;  // above 0: choose the speed so that the pieces take this long
	std::vector<TimeRange> ranges;
	bool skipIdle = true;
	double idleAfterSeconds = 5.0;
	double idleToSeconds = 0.5;
	int holdEndSeconds = 2;  // the last picture stays this long
};

class FramePlan {
public:
	// False, with a one-line reason, when there is nothing to show or the video would be absurdly long.
	bool build(const replay::Timeline& timeline, const PlanSpec& spec, std::string& error);

	struct Frame {
		std::uint64_t recordingMs = 0;
		bool cut = false;  // the picture jumps here (first frame of a piece)
	};
	std::uint64_t frames() const { return total_; }
	Frame at(std::uint64_t index) const;
	double seconds() const { return static_cast<double>(total_) / fps_; }
	double speed() const { return speed_; }

private:
	struct Piece {
		std::uint64_t first = 0, count = 0;  // frames
		double w0 = 0, step = 0;             // warped position of the first frame and per frame
		std::uint64_t from = 0, to = 0;      // recording time
	};
	replay::TimeWarp warp_;
	std::vector<Piece> pieces_;
	std::uint64_t total_ = 0, hold_ = 0;
	double fps_ = 60.0, speed_ = 1.0;
};

} // namespace ltl::video
