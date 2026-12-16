// Pure logic: the replay engine (design sec. 6.6, 6.7). It turns "a recording" into "the level as it was at time t":
//
//   sessions (ISessionData: a file, a live recording, or both)  ->  Timeline (one scan)  ->  TimeWarp (idle compression,
//   adaptive speed)  ->  PlaybackClock (speed, fit, pause)  ->  state + ChangeSet (what the renderer needs to draw)
//
// Position = recording time `rt` (ms; sessions laid end to end). The state at `rt` is defined as: apply, in file order,
// every event and every session-start keyframe whose time is <= rt. Playing forward, seeking forward and seeking backward
// all give exactly that state (the tests compare random seeks with a full replay from the start of the file).
// A seek restores the nearest keyframe at or before the target and applies the events after it, so its cost is bounded
// by the recorder's keyframe spacing (2000 events or 5 minutes of editing), not by the length of the recording.
//
// Single-threaded: use an engine from one thread (the game's main thread). A LiveHub is the only thing that crosses
// threads. The first scan (create) can run on a worker thread; hand the engine over afterwards. No GD headers.
#pragma once
#include <atomic>
#include <memory>
#include <vector>
#include "core/gdtl/state.hpp"
#include "core/replay/changes.hpp"
#include "core/replay/clock.hpp"
#include "core/replay/source.hpp"
#include "core/replay/timeline.hpp"
#include "core/replay/warp.hpp"

namespace ltl::replay {

struct EngineConfig {
	WarpConfig warp;
	ClockConfig clock;
	std::size_t readBatch = 512;                  // events read at a time while playing
	std::uint64_t restoreThresholdEvents = 2048;  // a seek restores from a keyframe when that skips at least this many events
	std::uint64_t warpRebuildIntervalMs = 250;    // a growing (live) timeline rebuilds its warp at most this often
};

// Lets another thread watch and cancel the opening scan.
struct ScanControl {
	std::atomic<bool> cancel{false};
	std::atomic<std::uint64_t> eventsDone{0};
	std::atomic<std::uint64_t> eventsTotal{0};
};

struct Position {
	double warped = 0.0;
	std::uint64_t recording = 0;
	std::size_t session = 0;     // index into timeline().sessions
	std::uint64_t t = 0;         // time inside that session
	double fraction = 0.0;       // warped / total warped
	bool atEnd = false;
};

struct EngineStats {
	std::uint64_t eventsApplied = 0;
	std::uint64_t restores = 0;          // seeks that loaded a keyframe
	std::uint64_t forwardSeeks = 0;      // seeks that just played forward
	std::uint64_t keyframesLoaded = 0;
	std::uint64_t resetsPlayed = 0;      // session-start keyframes applied while playing across a session boundary
};

class ReplayEngine {
public:
	// Scans the sessions once (this reads every event) and puts the replay at time 0.
	static Result<std::unique_ptr<ReplayEngine>> create(std::vector<std::shared_ptr<ISessionData>> sessions, const EngineConfig& cfg = {},
		ScanControl* scan = nullptr);
	static Result<std::unique_ptr<ReplayEngine>> createFromFile(std::shared_ptr<const gdtl::Reader> reader, const EngineConfig& cfg = {},
		ScanControl* scan = nullptr);

	// ---- the transport ----
	PlaybackClock& clock() { return clock_; }
	const PlaybackClock& clock() const { return clock_; }

	// ---- moving ----
	// One frame: advances the clock by `realDtMs` and brings the state to where the clock now is.
	Result<void> tick(std::uint64_t realDtMs);
	Result<void> seekRecording(std::uint64_t rt);
	Result<void> seekWarped(double warped);
	Result<void> seekFraction(double fraction);  // 0..1 of the warped timeline (the scrubber)
	// A live recording grew: take in what arrived (rebuilds the timeline and the warp, rate-limited unless `force`).
	// Returns whether anything new arrived.
	Result<bool> refresh(bool force = false);
	// Changes the idle compression / adaptive speed. The position stays at the same recording time.
	void setWarpConfig(const WarpConfig& cfg);

	// ---- what the renderer reads ----
	const gdtl::State& state() const { return state_; }
	// Everything that changed since the last takeChanges(). Accumulates (net effect) until taken.
	ChangeSet takeChanges();
	const ChangeSet& pendingChanges() const { return pending_; }

	const Timeline& timeline() const { return timeline_; }
	const TimeWarp& warp() const { return warp_; }
	Position position() const;
	const EngineStats& stats() const { return stats_; }
	const EngineConfig& config() const { return cfg_; }
	std::size_t sessionCount() const { return sessions_.size(); }

private:
	ReplayEngine() = default;

	struct Cursor {
		std::size_t session = 0;
		std::uint64_t local = 0;    // index of the next event of that session
		bool resetDone = false;     // the session's start keyframe has been applied (or the session has none)
	};
	struct SessionInfo {
		static constexpr std::size_t kNone = static_cast<std::size_t>(-1);
		std::size_t startKeyframe = kNone;   // index of the keyframe that starts the session (reason SessionStart)
		std::uint64_t startEvent = 0;        // ... the events it reflects
		TimeMs startT = 0;
		std::uint64_t scanned = 0;           // events fed to the timeline
		std::size_t keyframesScanned = 0;
		bool ended = false;                  // the builder has closed this session
	};
	struct Lookahead {
		std::size_t session = static_cast<std::size_t>(-1);
		std::uint64_t first = 0;
		std::vector<gdtl::Event> events;
	};
	struct RestorePoint {
		bool found = false;
		std::size_t session = 0;
		std::size_t keyframe = 0;
		KeyframeInfo info;
	};

	Result<void> scan(ScanControl* ctl);
	Result<void> scanNew(std::size_t i, bool final, ScanControl* ctl);
	void updateSessionInfo(std::size_t i);
	void rebuildWarp(bool keepPosition);

	Result<bool> fill(const Cursor& cur);
	Result<void> advanceTo(gdtl::State& st, Cursor& cur, std::uint64_t target, ChangeSet* changes);
	RestorePoint findRestorePoint(std::uint64_t rt) const;
	Result<void> restore(std::uint64_t rt);
	Result<void> moveTo(std::uint64_t rt, bool allowRestore);

	EngineConfig cfg_;
	std::vector<std::shared_ptr<ISessionData>> sessions_;
	std::vector<SessionInfo> info_;
	TimelineBuilder builder_;
	Timeline timeline_;
	TimeWarp warp_;
	PlaybackClock clock_;

	gdtl::State state_;
	Cursor cur_;
	std::uint64_t appliedRt_ = 0;
	ChangeSet pending_;
	Lookahead look_;
	EngineStats stats_;
	std::uint64_t sinceWarpRebuildMs_ = 0;
	bool warpDirty_ = false;
};

} // namespace ltl::replay
