// Pure logic: following a recording that is still being written (design sec. 6.7). No GD headers.
//
// A live viewer opens at the start of the session being recorded, plays it fast ("catching up", 32x by default) until it is a
// little behind the end, and from then on follows the end of the recording at that distance ("following"): the LIVE badge. Any act
// of the user that leaves the live edge (pause, drag, jump, a speed below 1x, ...) detaches the viewer; the LIVE button goes back.
//
//   Off         the recording is not being written (a finished file, or a live recording that ended)
//   CatchingUp  playing at the catch-up speed towards the follow point
//   Following   at the follow point: the end of the recording minus the lag, which the playing then keeps
//   Detached    live, but the viewer is somewhere else
//
// The follower decides nothing about the clock by itself. Each frame the session tells it where the end is and where the playhead
// is (update()), and gets back what the clock should do: a speed override (the catch-up), and a ceiling (the follow point, so
// that playing at any speed waits there instead of running into the end). The ceiling is what makes "a second behind" hold
// at every speed from 1x up.
//
// A recording only grows when something is recorded: the follow point would never reach the last edit before the next one. So the
// lag shrinks away while the end stands still: after `lag` of real time without growth the ceiling is the end itself.
#pragma once
#include <cstdint>
#include <functional>
#include "core/replay/live.hpp"
#include "core/ui/transport.hpp"

namespace ltl::ui {

struct LiveConfig {
	bool follow = true;           // open a live recording at its live edge and keep following it (the LIVE button works either way)
	double catchUpSpeed = 32.0;   // the speed of the catch-up
	double lagMs = 1000.0;        // follow this far (playing time) behind the end of the recording
	bool operator==(const LiveConfig&) const = default;
};

// What the viewer is told about the recording, once per frame.
struct LiveStatus {
	bool live = false;   // the recording is still being written and the viewer sees it grow
	bool stale = false;  // it is not going to be (another session began, or the memory bound was hit): open the recording again
	bool operator==(const LiveStatus&) const = default;
};
using LiveStatusFn = std::function<LiveStatus()>;

// The hub's state as the viewer needs it. `openedLive` says the engine was opened with the hub's session in it (LiveOpening::live).
// A hub that failed or ended normally is not "stale": what it held is all there will be. A recording that was opened without a
// session of the hub's is stale as soon as one is there, because that session is not in what is shown.
LiveStatus liveStatusOf(const replay::LiveHub::Status& s, bool openedLive);

class LiveFollower {
public:
	static constexpr double kArriveMs = 100.0;  // caught up: this close to the lag
	static constexpr double kSlipMs = 400.0;    // fallen behind: this far past the lag (a frame hitch, a gap in the recording that closed)

	explicit LiveFollower(LiveConfig cfg = {});
	void setConfig(const LiveConfig& cfg);
	const LiveConfig& config() const { return cfg_; }

	LiveState state() const { return state_; }
	bool active() const { return state_ != LiveState::Off; }  // the recording is live (in any of the three ways)
	bool engaged() const { return state_ == LiveState::Following || state_ == LiveState::CatchingUp; }

	void begin();    // the recording is live: caught up with (config.follow) or detached
	void end();      // it is not live any more
	void detach();   // the user left the live edge
	void engage();   // go live: catch up with the end, then follow it

	struct Frame {
		double edgeMs = 0.0;      // the end of the warped timeline
		double positionMs = 0.0;  // where the clock is
		double userSpeed = 1.0;   // the viewer's own speed (not the catch-up's)
		bool playing = false;
		bool seeking = false;     // a seek of the user's is on its way (or a drag is on): the position is about to change
		double quietMs = 0.0;     // real time since the end of the timeline last moved
	};
	struct Plan {
		bool overrideSpeed = false;
		double speed = 0.0;
		bool ceiling = false;
		double ceilingMs = 0.0;
	};
	// Moves the state on and says what the clock should do. Off and Detached ask for nothing (no override, no ceiling).
	Plan update(const Frame& f);

	// Where following holds the playhead: the end minus the lag, less the part of the lag the recording has been quiet for.
	double followPoint(double edgeMs, double quietMs) const;

private:
	LiveConfig cfg_;
	LiveState state_ = LiveState::Off;
};

} // namespace ltl::ui
