// Pure logic: the viewer's transport on top of a ReplayView. No GD headers.
//
// The panel's Commands (play, speed, scrub, jump, bookmarks, camera, pan, zoom) end up here. The session owns nothing of the
// replay; it borrows the ReplayView and drives its engine's clock and its camera. Its rules:
//   * a seek is expensive (10-13 ms at 50,000 objects, 59 ms worst, docs/bench-view-output.txt), so every seek of the user goes
//     through the SeekGovernor, and beforeFrame() makes at most ONE seek per frame, however many events arrived
//   * a drag on the time line pauses the clock; the drag's end seeks to where the pointer is and then resumes playing if the
//     clock was playing (not when that is the end of the recording: play() there would start again from 0)
//   * play at the end of a finished recording starts again from the beginning, as a seek (the picture knows it jumped)
//   * jumps by a few seconds and to bookmarks are relative to where the last asked-for seek goes, so holding a key moves on
//     instead of waiting for each seek
//   * the camera: any pan or zoom switches it to Free
//   * live: a recording that is still being written is taken in once per frame (engine.refresh), caught up with and followed by
//     the LiveFollower (live_follow.hpp); what the user does that leaves the live edge detaches it
//   * loop: a finished recording that reaches its end by playing starts again from the beginning
//
// Call order each frame: Viewer::beforeFrame -> session.beforeFrame (take in what was recorded, the one governed seek, follow the
// live edge) -> view.frame (the replay layer's update).
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include "core/ui/live_follow.hpp"
#include "core/ui/seek_governor.hpp"
#include "core/ui/transport.hpp"
#include "core/view/view.hpp"

namespace ltl::ui {

struct SessionConfig {
	std::uint64_t fitTargetMs = 30'000;  // what the fit button fits the recording into
	double jumpMs = 5000.0;              // JumpBack / JumpForward, in playing time (warped ms)
	double bookmarkNudgeMs = 0.5;        // a jump to a bookmark lands this far past it, so the position is not just before its time
	LiveConfig live;
	bool loop = false;                   // a finished recording starts again when it has played to its end
	SeekGovernorConfig governor;
};

class ViewerSession {
public:
	using NowFn = std::function<double()>;  // a monotonic clock in ms; it measures what a seek costs
	// `live` (optional) reports on the recording being written, if there is one: the engine must have been opened with it.
	ViewerSession(view::ReplayView& view, NowFn nowMs, SessionConfig cfg = {}, LiveStatusFn live = {});

	// ---- the commands
	void togglePlay();
	void speedUp();
	void slowDown();
	void resetSpeed();
	void toggleFit();
	void toggleSkipIdle();         // Skip AFK: the stretches without edits are played in a moment / at their real length
	bool skipIdle() const;
	void jump(double deltaWarpedMs);
	void goToStart();
	void goToEnd();
	void previousBookmark();
	void nextBookmark();
	void cameraNext();
	void goLive();                 // catch up with the end of a recording that is being written and follow it (a seek, then playing)
	void toggleLoop() { loop_ = !loop_; }
	void setLoop(bool on) { loop_ = on; }
	void scrubBegin();
	void scrubTo(double fraction);
	void scrubEnd(double fraction);
	void pan(view::Vec2 deltaPoints);                                      // the picture follows the pointer
	void zoom(double factor, view::Vec2 anchorPoint, const view::Rect& content);  // the point under the pointer stays where it is

	// Once per frame, before the view's frame(): the governed seek (if one is due) and the resume after a scrub.
	void beforeFrame(double nowMs);
	// After the view's frame(): notes whether the engine has failed (the replay stays at the last good picture).
	void noteFrame(const view::FrameReport& r);

	TransportInfo transport() const;
	bool loop() const { return loop_; }
	LiveState liveState() const { return follower_.state(); }
	// The recording is not going to grow in what is shown (another session began, or the memory bound was hit): open it again.
	bool liveStale() const { return liveStale_; }
	bool scrubbing() const { return scrubbing_; }
	bool seekPending() const { return governor_.pending(); }
	// The replay itself stopped (the view latches an engine error and stays at the last good picture): for good, until it is reopened.
	bool failed() const { return failed_; }
	const std::string& failure() const { return failure_; }  // why it stopped; empty when all is well
	// The last seek could not be made (a read error); the replay goes on, and the next seek that works clears this.
	const std::string& seekFailure() const { return seekFailure_; }

	std::uint64_t seeks() const { return seeks_; }
	double lastSeekMs() const { return governor_.lastCostMs(); }
	const SessionConfig& config() const { return cfg_; }
	void setConfig(const SessionConfig& cfg);
	view::ReplayView& view() { return view_; }

private:
	replay::PlaybackClock& clock() const;
	void noteSeek(const Result<void>& r);
	void requestFraction(double fraction);
	void requestRecording(std::uint64_t rt);
	void startLive();
	void endLive();
	void pollLive();
	bool refreshEngine(bool force);
	void followLive(double nowMs);
	void seekToLiveFollowPoint();
	void failWith(std::string why);
	double baseFraction() const;
	std::uint64_t baseRecording() const;

	view::ReplayView& view_;
	NowFn now_;
	SessionConfig cfg_;
	SeekGovernor governor_;

	bool scrubbing_ = false;
	bool resumeAfterScrub_ = false;   // the clock was playing when the drag began
	bool resumePending_ = false;      // the drag has ended; play again once its final seek is done
	double pendingFraction_ = 0.0;    // where the newest wish goes (valid while a seek is pending or a drag is on)
	bool havePending_ = false;

	LiveStatusFn liveFn_;
	LiveFollower follower_;
	bool liveStale_ = false;
	double lastEdgeMs_ = -1.0;        // the end of the timeline as of the last frame ...
	double lastGrowthMs_ = 0.0;       // ... and the frame time when it last moved
	bool haveGrowthStamp_ = false;
	bool loop_ = false;
	bool wasPlaying_ = false;         // the clock was playing as of the end of the last beforeFrame (a loop starts from a play that ended)

	bool failed_ = false;
	std::string failure_;
	std::string seekFailure_;
	std::uint64_t seeks_ = 0;
};

} // namespace ltl::ui
