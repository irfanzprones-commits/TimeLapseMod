// Pure logic: watching a recording while it is written (design sec. 6.7).
//
// The LiveHub is the recorder pipeline's tap (rec/live_tap.hpp). The writer thread pushes what it writes into the hub;
// the viewer thread reads it through a LiveSession (an ISessionData) exactly like a session of a file, so playing,
// seeking and the change feed need no special case for "live". The hub keeps the live session in memory and
// is bounded: when it would use more than `maxApproxBytes` it stops taking events and reports `overflowed`, and the
// viewer attaches again (a fresh hub, a fresh keyframe) instead of the recording growing without limit in memory.
//
// Thread safety: the tap methods run on the writer thread, everything else on any thread; one mutex, held for the
// duration of a copy. The editor thread never touches the hub. No GD headers.
#pragma once
#include <memory>
#include <mutex>
#include <vector>
#include "core/rec/live_tap.hpp"
#include "core/replay/source.hpp"

namespace ltl::replay {

class LiveHub final : public rec::ILiveTap, public std::enable_shared_from_this<LiveHub> {
public:
	explicit LiveHub(std::uint64_t maxApproxBytes = 256ull << 20);

	// ---- rec::ILiveTap (writer thread) ----
	void onAttach(const rec::LiveAttach& a) override;
	void onSession(std::uint32_t ordinal) override;
	void onEvent(const gdtl::Event& e) override;
	void onKeyframe(gdtl::TimeMs t, gdtl::KeyframeReason reason, std::shared_ptr<const gdtl::Snapshot> snapshot) override;
	void onEnd(bool failed) override;

	struct Status {
		bool attached = false;       // the pipeline said hello
		bool sessionKnown = false;   // a live session is being tracked
		bool ended = false;          // the session is over (closed, failed, or a second session started)
		bool failed = false;         // recording stopped because of an error
		bool overflowed = false;     // the memory bound was hit: attach again
		bool restarted = false;      // another session began: attach again
		std::uint32_t ordinal = 0;
		std::uint64_t baseEvents = 0;   // the live data starts at this event index of the session (what came before is in the file)
		std::uint64_t eventCount = 0;
		gdtl::TimeMs duration = 0;
		std::uint64_t approxBytes = 0;
	};
	Status status() const;

	// The live session as a source. Cheap; call it as often as you like.
	std::shared_ptr<ISessionData> session();

private:
	friend class LiveSession;
	struct Kf {
		KeyframeInfo info;
		std::shared_ptr<const gdtl::Snapshot> snapshot;
	};

	mutable std::mutex mu_;
	std::uint64_t maxBytes_;
	bool attached_ = false, sessionKnown_ = false, ended_ = false, failed_ = false, overflow_ = false, restarted_ = false, complete_ = false;
	SessionHeader header_;
	std::uint64_t base_ = 0;
	std::vector<gdtl::Event> events_;
	std::vector<Kf> keyframes_;
	gdtl::TimeMs duration_ = 0;
	std::uint64_t approxBytes_ = 0;
};

class LiveSession final : public ISessionData {
public:
	explicit LiveSession(std::shared_ptr<LiveHub> hub) : hub_(std::move(hub)) {}

	SessionHeader header() const override;
	std::uint64_t eventCount() const override;
	TimeMs duration() const override;
	bool complete() const override;
	Result<void> readEvents(std::uint64_t first, std::uint64_t count, std::vector<gdtl::Event>& out) override;
	std::size_t keyframeCount() const override;
	KeyframeInfo keyframe(std::size_t i) const override;
	Result<std::shared_ptr<const gdtl::Snapshot>> loadKeyframe(std::size_t i) override;
	bool refresh() override;

	std::shared_ptr<LiveHub> hub() const { return hub_; }

private:
	std::shared_ptr<LiveHub> hub_;
	std::uint64_t seen_ = 0;
};

// A rough size of an event in memory, for the hub's bound (not exact; it only has to scale with the data).
std::uint64_t approxEventBytes(const gdtl::Event& e);

// What a viewer opens a recording that may still be written with: every session of the file, the last of them
// joined to the hub's live data when a session is being recorded.
struct LiveOpening {
	std::vector<std::shared_ptr<ISessionData>> sessions;
	bool live = false;        // the last session is still being recorded (the engine's refresh() will see it grow)
	// The hub saw another session begin, or hit its memory bound: it will not grow any more and the newest part of the
	// recording is not in what was opened. The viewer attaches a new hub and opens again (cheap: the attach flushes the
	// file and hands over the level as it is). A hub that failed or ended normally does not ask for this.
	bool attachAgain = false;
	LiveHub::Status status;   // the hub's state when it was read
};

// `reader` must have been opened AFTER the viewer's tap attached (the pipeline flushes the file when it attaches, so everything
// the hub does not hold is in the file). The session being recorded is cut at the point where the hub starts, so the events
// the writer thread wrote since do not count twice. Without a hub, or when the hub holds no session, it is just the file.
// Fails when the file was read before the attach (it lacks events the hub does not have either) or the hub's session is
// further on than the file knows: open the reader again.
Result<LiveOpening> openWithLive(std::shared_ptr<const gdtl::Reader> reader, const std::shared_ptr<LiveHub>& hub);

} // namespace ltl::replay
