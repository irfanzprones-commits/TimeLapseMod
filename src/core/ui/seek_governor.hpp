// Pure logic: how often a scrubber that is dragged may ask the replay engine to seek. No GD headers.
//
// A seek restores a keyframe and plays forward from it: at 50,000 objects that is 10-13 ms, 59 ms in the worst case
// (docs/bench-view-output.txt), more than a frame. A mouse sends many moves per frame, so the scrubber would otherwise do
// many seeks per frame. The rules:
//   * the newest wish wins: only the last position asked for since the last seek is looked at
//   * at most one seek per call of next() (the host calls it once per frame)
//   * after a seek that cost c ms the next one waits costFactor * c ms (never more than maxIntervalMs): seeking uses at most about
//     1 / (1 + costFactor) of the time while the pointer moves
//   * when the drag ends the last position is always reached, without waiting
//   * a position equal to the one just sought is not sought again (during a drag: the picture is already there)
#pragma once
#include <optional>

namespace ltl::ui {

struct SeekGovernorConfig {
	double costFactor = 2.0;
	double maxIntervalMs = 250.0;
	double epsilon = 1e-9;  // fractions closer than this are the same position
};

class SeekGovernor {
public:
	explicit SeekGovernor(SeekGovernorConfig cfg = {}) : cfg_(cfg) {}

	// A drag starts: forgets what was sought before.
	void begin();
	// The pointer is at `fraction` (0..1 of the timeline; anything else is clamped, NaN is ignored).
	void request(double fraction);
	// The drag ends at `fraction`: the position is sought at the next call whatever the cost of the last seek was.
	void end(double fraction);
	// A single wish that is not part of a drag (a key: jump, bookmark, start, end). Paced like request(), but a position equal to the
	// one sought last is sought again: the clock may have moved on since.
	void jump(double fraction);
	// Forgets everything (the recording was replaced, the viewer closed).
	void reset();

	// The seek to make now, if any. Call at most once per frame. After making it, call done().
	std::optional<double> next(double nowMs);
	void done(double nowMs, double costMs);

	bool pending() const { return have_; }
	bool dragging() const { return dragging_; }
	double lastCostMs() const { return lastCost_; }

private:
	SeekGovernorConfig cfg_;
	bool have_ = false;
	bool final_ = false;
	bool dragging_ = false;
	double target_ = 0.0;
	bool sought_ = false;
	double lastSought_ = 0.0;
	double earliest_ = 0.0;
	double lastCost_ = 0.0;
	double inFlight_ = 0.0;
};

} // namespace ltl::ui
