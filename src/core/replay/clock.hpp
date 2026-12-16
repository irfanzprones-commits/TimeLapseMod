// Pure logic: the playback clock. It knows nothing about the game, the recording or the wall clock: the caller says how
// much real time passed (one frame) and the clock says how far along the WARPED timeline (warp.hpp) playback moved.
//
//   * speed 0.25x .. 64x (a ladder for the buttons, any value for the setting), clamped
//   * fit-to-duration: pick the speed that plays the whole timeline in a given time (re-fitted when the timeline grows)
//   * a frame never advances more than maxFrameDtMs of real time (a hitch must not make the replay jump)
//   * the end of the timeline can stop playback (a finished recording) or hold it (a recording that is still growing)
// No GD headers.
#pragma once
#include <cstdint>

namespace ltl::replay {

inline constexpr double kSpeedLadder[] = {0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0, 32.0, 64.0};
inline constexpr int kSpeedLadderSize = static_cast<int>(sizeof(kSpeedLadder) / sizeof(kSpeedLadder[0]));

struct ClockConfig {
	double minSpeed = 0.25;
	double maxSpeed = 64.0;
	double defaultSpeed = 1.0;
	std::uint64_t maxFrameDtMs = 100;
};

enum class EndBehavior : std::uint8_t {
	Stop,  // reaching the end pauses the clock (a finished recording)
	Hold,  // the clock stays "playing" and waits at the end; when the end moves on, it moves on too (a live recording)
};

class PlaybackClock {
public:
	explicit PlaybackClock(ClockConfig cfg = {});

	// The length of the warped timeline. It can change while playing (live recording, a finished scan).
	void setEnd(double warpedEnd);
	double end() const { return end_; }
	void setEndBehavior(EndBehavior b) { endBehavior_ = b; }
	EndBehavior endBehavior() const { return endBehavior_; }

	void play();    // at the end of a finished timeline, play() starts again from 0
	void pause();
	void toggle();
	bool playing() const { return playing_; }

	void setSpeed(double speed);  // clamped to [minSpeed, maxSpeed]; leaves fit mode
	double speed() const { return speed_; }
	double speedUp();             // next rung of the ladder (or maxSpeed); leaves fit mode; returns the new speed
	double slowDown();

	// A speed that replaces speed() while it is set, without touching it: the live view's catch-up plays at 32x and the viewer's own
	// speed (and fit mode) is back as it was when the override is cleared. Clamped like setSpeed. setSpeed, speedUp, slowDown and the
	// fit mode keep working on the viewer's speed underneath.
	void setSpeedOverride(double speed);
	void clearSpeedOverride() { override_ = 0.0; }
	bool speedOverridden() const { return override_ > 0.0; }
	double effectiveSpeed() const { return override_ > 0.0 ? override_ : speed_; }  // what advance() uses

	// Plays the whole timeline in `targetMs` (speed = end / target, clamped). Stays in force while the timeline changes.
	void fitToDuration(std::uint64_t targetMs);
	void clearFit() { fit_ = false; }
	bool fitting() const { return fit_; }
	bool fitSaturated() const { return fit_ && saturated_; }  // the wanted speed is outside the allowed range

	void seek(double warped);  // clamped to [0, end]
	double position() const { return pos_; }
	bool atEnd() const { return pos_ >= end_; }

	// While set, playing never carries the position past `warped` (the live view stays a little behind the end of a recording that
	// is still being written). It is not the end: atEnd() and end() are unchanged, seek() is not limited, and a position that is
	// already beyond it stays where it is (it never moves backwards by itself). Playing keeps going: the position waits.
	void setCeiling(double warped) { ceiling_ = warped > 0.0 ? warped : 0.0; hasCeiling_ = true; }
	void clearCeiling() { hasCeiling_ = false; }
	bool hasCeiling() const { return hasCeiling_; }
	double ceiling() const { return ceiling_; }

	// Advances by one frame of real time. Returns how far the position moved (warped ms).
	double advance(std::uint64_t realDtMs);

	const ClockConfig& config() const { return cfg_; }

private:
	void refit();

	ClockConfig cfg_;
	double end_ = 0.0;
	double pos_ = 0.0;
	double speed_ = 1.0;
	double override_ = 0.0;   // 0: none
	double ceiling_ = 0.0;
	bool hasCeiling_ = false;
	bool playing_ = false;
	bool fit_ = false;
	bool saturated_ = false;
	std::uint64_t fitTargetMs_ = 30'000;
	EndBehavior endBehavior_ = EndBehavior::Stop;
};

} // namespace ltl::replay
