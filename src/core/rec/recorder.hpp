// Pure logic: the editor-thread half of the recorder. It is what the hooks talk to. No GD headers.
//
// What the hooks do (and the only things they do): open a Scope for the game function that was called,
// say which objects it created / deleted / touched, and let the scope end. Everything else - reading
// objects, hashing, parsing, building messages - happens here, once per user action, at the end of the
// OUTERMOST scope (or a moment later for continuous gestures); all disk I/O happens on the writer
// thread, which this class only reaches through IMessageSink::push().
//
// Safety rules this class keeps (design sec. 6; each one is exercised by tests/rec/test_recorder.cpp):
//  * Nothing here can block or break the editor: every public entry point catches everything; a failure
//    stops the recording (state Stopped) and the game carries on.
//  * A game object is only read while it is live: handles from hook arguments/results are read at the end
//    of the scope that received them; later reads use handles that came out of the editor's own lists
//    during that very call. The registry compares handle values and never turns one back into a pointer.
//  * The log is eventually consistent between save points and exact at them: a "thorough pass" (read
//    every object, find what the hooks missed) runs before the editor saves, when the session ends and
//    when a manual pause is lifted. Its findings are counted (RecorderStats::thoroughFound is mirrored by
//    PipelineCounters::thoroughChanges) so a hook that stops firing after a game update is visible.
//  * It never writes to the level: it only reads.
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include "core/rec/clock.hpp"
#include "core/rec/cost_meter.hpp"
#include "core/rec/editor_model.hpp"
#include "core/rec/hook_spec.hpp"
#include "core/rec/log.hpp"
#include "core/rec/messages.hpp"
#include "core/rec/registry.hpp"

namespace ltl::rec {

struct RecorderConfig {
	std::uint32_t settleMs = 250;             // a gesture is read this long after its last hook call
	std::uint32_t watchMs = 20'000;           // after a popup that edits objects opens: poll the selection this long ...
	std::uint32_t watchPollMs = 1'000;        // ... this often ...
	std::size_t watchMaxSelection = 300;      // ... unless more objects than this are selected (a poll reads every one of them)
	std::uint64_t idleMs = 120'000;           // no recorded activity for this long = the gap is marked as idle
	bool thoroughOnSave = true;               // read every object before the editor saves
	std::uint32_t burstFlushes = 8;           // this many flush scopes ...
	std::uint32_t burstWindowMs = 50;         // ... inside this window = a bulk operation: read once, at the end
	std::uint32_t gdVersion = 2091;           // SessionStart.gdVersion
	std::string modVersion = "0.0.0";
	std::uint32_t recordingFlags = 0;         // rec_flag::* (cosmetic channels are off in Phase 2)
	std::uint32_t cosmeticSampleMs = 0;
	std::uint32_t costSampleMask = 63;        // time every 64th hook scope (0 = time all of them)
};

struct RecorderStats {
	std::uint64_t scopes = 0;                 // outermost scopes that did work
	std::uint64_t nestedScopes = 0;
	std::uint64_t deferredScopes = 0;         // outermost scopes that left their reads to the settle timer
	std::uint64_t flushes = 0;                // reads done (all kinds)
	std::uint64_t emptyFlushes = 0;           // ... that found nothing new
	std::uint64_t entryFlushes = 0;           // ... triggered because a different action started
	std::uint64_t timerFlushes = 0;
	std::uint64_t boundaryFlushes = 0;        // ... because the selection was about to change / pause / bookmark
	std::uint64_t burstDeferred = 0;          // flush scopes turned into one read because they came too fast
	std::uint64_t objectsRead = 0;            // getSaveString calls
	std::uint64_t objectsUnchanged = 0;       // ... whose result matched what was sent before (nothing written)
	std::uint64_t objectsSent = 0;
	std::uint64_t readFailures = 0;
	std::uint64_t parseFailures = 0;
	std::uint64_t createdNoted = 0, deletedNoted = 0;
	std::uint64_t unknownInSelection = 0;     // a selected object the registry had never seen: a creation the hooks missed
	std::uint64_t membershipScans = 0, membershipNew = 0, membershipGone = 0;
	std::uint64_t membershipSkipped = 0;      // membership reads that were not needed: the hooks had accounted for every creation / deletion (counts agree)
	std::uint64_t thoroughPasses = 0, thoroughObjectsRead = 0;
	std::uint64_t thoroughFound = 0;          // objects a thorough pass had to send or delete: what the hooks did not catch
	std::uint64_t resyncs = 0;
	std::uint64_t droppedMessages = 0;        // the writer queue refused an edit (overload)
	std::uint64_t idleGaps = 0;
	std::uint64_t watchPolls = 0;
	std::uint64_t exceptions = 0;
	CostMeter hookCost;                       // enter + leave of a scope that did not read (sampled)
	CostMeter flushCost;                      // one read-and-send
	CostMeter thoroughCost;                   // one thorough pass
	bool stopped = false;                     // the recorder switched itself off (see lastError)
	std::string lastError;
};

class Recorder {
public:
	enum class State : std::uint8_t { NoSession, Active, Paused, Stopped };

	// RAII for one hooked game function. Move-only, noexcept; an empty scope (recording is off) does nothing.
	class Scope {
	public:
		Scope() noexcept = default;
		Scope(Scope&& o) noexcept : r_(o.r_), h_(o.h_), gen_(o.gen_) { o.r_ = nullptr; }
		Scope& operator=(Scope&& o) noexcept {
			if (this != &o) {
				close();
				r_ = o.r_; h_ = o.h_; gen_ = o.gen_;
				o.r_ = nullptr;
			}
			return *this;
		}
		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;
		~Scope() { close(); }
		explicit operator bool() const noexcept { return r_ != nullptr; }
	private:
		friend class Recorder;
		Scope(Recorder* r, Hook h, std::uint32_t gen) noexcept : r_(r), h_(h), gen_(gen) {}
		void close() noexcept {
			if (r_) {
				Recorder* r = r_;
				r_ = nullptr;
				r->leave(h_, gen_);
			}
		}
		Recorder* r_ = nullptr;
		Hook h_ = Hook::Count;
		std::uint32_t gen_ = 0;
	};

	using ArmTimerFn = std::function<void(std::uint64_t delayMs)>;

	// `armTimer` asks the host to call poll() on the editor thread about `delayMs` from now (one-shot).
	Recorder(const RecorderConfig& cfg, IEditorModel& model, IMessageSink& sink, const IClock& clock, ArmTimerFn armTimer, LogFn log = {});
	Recorder(const Recorder&) = delete;
	Recorder& operator=(const Recorder&) = delete;

	// ---- session ------------------------------------------------------------------------------
	// Reads every object once (the only O(level) work on the editor thread besides thorough passes) and
	// starts the session. False if the recorder could not start (it then stays off).
	bool beginSession() noexcept;
	// Writes what is still pending, makes a last thorough pass (unless !readFinalState: the editor is
	// already being torn down), marks a trailing idle gap, and ends the session.
	void endSession(gdtl::SessionEndReason reason, bool readFinalState = true) noexcept;

	// Manual pause / resume (the playtest pauses too). Resuming after a manual pause reads every object
	// to catch up with what changed meanwhile; edits made while paused are written at the resume moment.
	void pause(gdtl::PauseReason reason) noexcept;
	void resume() noexcept;
	void bookmark(std::string label) noexcept;

	// ---- the hooks' interface ---------------------------------------------------------------------
	[[nodiscard]] Scope scope(Hook h) noexcept;
	// An object the running action created or touched, passed by a hook (argument or result of the game
	// function). Only valid inside a scope; the handle is read when the OUTERMOST scope ends.
	void noteTouched(Handle h) noexcept;
	// An object an undo/redo MAY touch, collected before the game runs it: read afterwards only if it is
	// still in the editor's list (the object may be the one the action deletes).
	void noteCandidate(Handle h) noexcept;
	// The game is about to delete `h` (call this BEFORE the original function runs).
	void noteDeleting(Handle h) noexcept;
	// The selection is about to change (or something else is about to look at it): write what is pending.
	void beforeSelectionChange() noexcept;
	// The editor's own save: thorough pass before, keyframe after.
	void beforeSave() noexcept;
	void afterSave() noexcept;
	void onPlaytestBegin() noexcept;
	void onPlaytestEnd() noexcept;

	// The host's timer fired (settle / watch).
	void poll() noexcept;

	// ---- queries ------------------------------------------------------------------------------
	State state() const { return state_; }
	bool active() const { return state_ == State::Active; }
	bool sessionOpen() const { return state_ == State::Active || state_ == State::Paused; }
	const RecorderStats& stats() const { return stats_; }
	// Reads and returns a copy with the live sink figures folded in (nothing else is shared).
	std::size_t registrySize() const { return registry_.size(); }
	bool hasPending() const { return pending_.any() || needResync_; }
	bool watching() const { return watching_; }  // a popup that edits the selection was opened and is being polled

private:
	enum class Why : std::uint8_t { Scope, Entry, Timer, Watch, Boundary, Thorough };
	struct Pending {
		std::uint8_t reads = 0;
		std::vector<gdtl::ObjectId> gone;
		Gesture gesture = Gesture::None;
		bool any() const { return reads != 0 || !gone.empty(); }
		void clear() { reads = 0; gone.clear(); gesture = Gesture::None; }
	};
	struct Wants {
		bool selection = false, membership = false, settings = false, undo = false, redo = false;
		bool all = false;      // thorough pass: read every object
		bool present = false;  // resync: also send the complete membership list
	};

	void enter(Hook h);
	void leave(Hook h, std::uint32_t gen) noexcept;
	void endOutermost();
	bool flush(Why why, std::optional<std::uint64_t> at = std::nullopt);
	bool thoroughPass(Why why);
	void buildEdit(msg::Edit& e, const Wants& w);
	void scanMembership(msg::Edit& e, bool all);
	void observe(Handle h, std::uint64_t identity, gdtl::CreateOrigin origin, msg::Edit& e);
	bool send(msg::Edit&& e, bool droppable);
	bool sendControl(Message&& m);
	void touchActivity(std::uint64_t now);
	void markIdleGap(std::uint64_t now);
	void armTimerIfNeeded(std::uint64_t delayMs, std::uint64_t now);
	bool burst(std::uint64_t now);
	void stopRecording(const char* where, const char* what) noexcept;
	std::uint64_t wallNow() const { return static_cast<std::uint64_t>(clock_.wallUnixMs()); }

	RecorderConfig cfg_;
	IEditorModel& model_;
	IMessageSink& sink_;
	const IClock& clock_;
	ArmTimerFn arm_;
	LogFn log_;

	State state_ = State::NoSession;
	gdtl::PauseReason pauseReason_ = gdtl::PauseReason::Manual;
	std::uint32_t generation_ = 0;     // bumped when a session starts or ends: scopes of an older session do nothing
	IdRegistry registry_;
	Pending pending_;
	RecorderStats stats_;

	// the running outermost scope
	int depth_ = 0;
	Hook outer_ = Hook::Count;
	std::uint8_t curReads_ = 0;
	bool originSet_ = false;
	gdtl::CreateOrigin origin_ = gdtl::CreateOrigin::Placed;
	std::vector<Handle> explicit_;     // valid only inside the outermost scope
	std::vector<Handle> candidates_;   // ditto; read only if still live
	std::uint64_t enterNow_ = 0;
	bool inFlush_ = false;
	gdtl::CreateOrigin flushOrigin_ = gdtl::CreateOrigin::Placed;  // origin for objects found new by the flush that is running

	// timing
	std::uint64_t lastActivity_ = 0;
	std::uint64_t settleDeadline_ = 0;
	std::uint64_t watchUntil_ = 0;
	bool watching_ = false;
	bool timerArmed_ = false;
	std::uint64_t timerArmedAt_ = 0;
	std::uint64_t burstStart_ = 0, burstLastAt_ = 0;
	std::uint32_t burstCount_ = 0;
	bool bursting_ = false;            // flush scopes are being merged into one read (a bulk operation is running)
	std::uint32_t enterCounter_ = 0, leaveCounter_ = 0;

	std::uint64_t actionCounter_ = 0;
	std::uint64_t flushSerial_ = 0;    // bumped by every read of the editor (see IdRegistry::Entry::readStamp)
	bool needResync_ = false;
	std::uint64_t settingsHash_ = 0;
	bool settingsHashValid_ = false;
	std::string scratch_;              // reused buffer for save strings
	struct Seen { Handle h; std::uint64_t identity; };
	std::vector<Seen> scan_;           // reused: what the last membership scan wants read
	std::vector<Seen> sel_;            // reused: the selection
};

} // namespace ltl::rec
