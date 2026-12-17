// Pure logic: the writer-side half of the recorder. It owns the shadow State (everything a replay would
// know), turns observed editor states into events by diffing against it, decides when to write
// keyframes, and owns the .gdtl Writer. Single-threaded: Phase 2 runs it on the background writer thread
// (writer_thread.hpp); tests drive it directly. No GD headers.
//
// Invariant that keeps keyframes honest: every event is applied to the shadow State at the moment it is
// appended, so "shadow == replay of everything written so far" holds by construction, and a keyframe
// built from the shadow is exactly what the format requires.
#pragma once
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include "core/gdtl/state.hpp"
#include "core/gdtl/writer.hpp"
#include "core/rec/clock.hpp"
#include "core/rec/cost_meter.hpp"
#include "core/rec/log.hpp"
#include "core/rec/messages.hpp"
#include "core/rec/storage.hpp"
#include "core/result.hpp"

namespace ltl::rec {

struct PipelineConfig {
	std::uint32_t keyframeEveryEvents = 2000;        // 0 = never by count
	std::uint64_t keyframeEveryActiveMs = 300'000;   // active (not paused, not idle) time between keyframes; 0 = never by time
	std::uint64_t flushIntervalMs = 5'000;           // autosave: unflushed events reach the disk at least this often (what a crash can lose)
	bool durableFlush = true;                        // every flush also makes the bytes durable on the device (a power cut loses no more)
	std::size_t maxRecordsPerEvent = 50'000;         // bigger batches are split into several events of one action
	gdtl::WriterOptions writer;
};

struct PipelineCounters {
	std::uint64_t messages = 0;
	std::uint64_t sessions = 0;
	std::uint64_t events = 0;            // events appended, all types
	std::uint64_t keyframes = 0;
	std::uint64_t batches = 0;           // Edit messages processed
	std::uint64_t emptyBatches = 0;      // ... of which produced no event (nothing had changed)
	std::uint64_t ignored = 0;           // messages that arrived with no open session or after a failure
	std::uint64_t flushes = 0;
	std::uint64_t objectsCreated = 0, objectsDeleted = 0, objectsTransformed = 0, objectsPropertyChanged = 0;
	std::uint64_t thoroughBatches = 0;   // batches from an all-object pass
	std::uint64_t thoroughChanges = 0;   // object changes those passes found: what the hooks did NOT catch
	CostMeter processCost;               // time to handle one message (writer thread)
	bool failed = false;
	std::string error;
};

class Pipeline {
public:
	// `storage` supplies the Writer of every session; it runs when a session begins, on the thread that calls
	// process(), so creating or opening the file is background I/O too.
	Pipeline(const PipelineConfig& cfg, std::shared_ptr<ISessionStorage> storage, const IClock& clock, LogFn log = {});
	// Phase 2's shape: a plain factory (every session gets whatever Writer it returns).
	Pipeline(const PipelineConfig& cfg, WriterFactory factory, const IClock& clock, LogFn log = {});

	// Handles one message. Never throws: any failure (disk full, a bug) latches the pipeline into the
	// failed state, after which messages are counted and dropped and the editor is never affected.
	void process(Message&& m) noexcept;
	// Autosave cadence: flushes the writer when unflushed events are older than flushIntervalMs.
	void flushIfDue() noexcept;
	// Milliseconds until flushIfDue() has something to do (UINT64_MAX = nothing is waiting).
	std::uint64_t msUntilFlushDue() const;
	// The game is closing: ends an open session (reason GameClosed) and closes the file.
	void finishOnExit() noexcept;

	bool sessionOpen() const { return open_; }
	bool failed() const { return failed_; }
	// Thread-safe copy of the counters as of the end of the last process()/flush call.
	PipelineCounters counters() const;
	// The shadow state. Only valid to read while no other thread is inside process() (tests).
	const gdtl::State& shadow() const { return shadow_; }

private:
	void handle(msg::BeginSession&& m);
	void handle(msg::Edit&& m);
	void handle(msg::Pause&& m);
	void handle(msg::Resume&& m);
	void handle(msg::Bookmark&& m);
	void handle(msg::KeyframeNow&& m);
	void handle(msg::EndSession&& m);
	void handle(msg::AttachTap&& m);
	void handle(msg::DetachTap&& m);
	// Calls into the live tap; a tap that throws is dropped, never allowed to stop the recording.
	template <class F> void withTap(F&& f) noexcept;

	std::uint64_t rel(std::uint64_t at) const { return at >= startSteady_ ? at - startSteady_ : 0; }
	bool append(std::uint64_t t, std::uint64_t action, gdtl::EventPayload p);
	void keyframe(std::uint64_t t, gdtl::KeyframeReason reason);
	void scheduledKeyframe(std::uint64_t t);
	void flushWriter();
	void endOpenSession(std::uint64_t t, std::int64_t wallMs, gdtl::SessionEndReason reason);
	void fail(const Error& e);
	void publish();

	PipelineConfig cfg_;
	std::shared_ptr<ISessionStorage> storage_;
	const IClock& clock_;
	LogFn log_;

	std::unique_ptr<gdtl::Writer> writer_;
	gdtl::State shadow_;
	bool open_ = false;
	bool failed_ = false;
	bool paused_ = false;
	bool dirty_ = false;                 // events appended since the last flush
	std::uint64_t startSteady_ = 0;
	std::uint64_t lastT_ = 0;            // session-relative time of the last event
	std::uint64_t activeSinceKeyframe_ = 0;
	std::uint64_t eventsSinceKeyframe_ = 0;
	std::uint64_t lastFlushAt_ = 0;      // steady ms
	std::uint64_t sessionEvents_ = 0;    // events appended in the open session (the live tap's event index)
	std::shared_ptr<ILiveTap> tap_;      // a viewer watching live, if any (writer thread only)

	PipelineCounters counters_;          // owned by the processing thread
	mutable std::mutex publishMu_;
	PipelineCounters published_;
};

} // namespace ltl::rec
