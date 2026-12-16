// TEST SCAFFOLDING for the Phase 4 live-viewing tests. Nothing here is part of the mod.
//
//   * Tee:          plays a script into a real Writer (one .gdtl file in memory) and, once a viewer attached, into a
//                   LiveHub too - in the order the Pipeline does it (the file first, then the tap), with the same hand-over
//                   (flush, then tell the hub where things stand). It plays "units": a SessionStart event and the keyframe
//                   that follows it are one unit, because the Pipeline writes them in one message, so a viewer can never
//                   attach between them.
//   * Viewer:       a small model of the viewer the later phases build: it attaches, opens the file AFTER attaching,
//                   joins file and hub with openWithLive(), and attaches again when the hub says so.
//   * timelineDiff: the first difference between two timelines ("" when equal)
#pragma once
#include "scaffold.hpp"

namespace lv {

using namespace rp;

inline std::string timelineDiff(const Timeline& a, const Timeline& b) {
	std::ostringstream os;
	if (a.sessions.size() != b.sessions.size()) {
		os << "session count " << a.sessions.size() << " vs " << b.sessions.size() << "; ";
	} else {
		for (std::size_t i = 0; i < a.sessions.size(); ++i) {
			const SessionSpan& x = a.sessions[i];
			const SessionSpan& y = b.sessions[i];
			if (x.ordinal != y.ordinal || x.rtStart != y.rtStart || x.duration != y.duration || x.wallStartUnixMs != y.wallStartUnixMs ||
				x.recordingFlags != y.recordingFlags || x.complete != y.complete || x.endReason != y.endReason || x.events != y.events) {
				os << "session " << i << " (start " << x.rtStart << "/" << y.rtStart << ", duration " << x.duration << "/" << y.duration << ", events "
				   << x.events << "/" << y.events << ", complete " << x.complete << "/" << y.complete << "); ";
			}
		}
	}
	if (a.bookmarks != b.bookmarks) os << "bookmarks (" << a.bookmarks.size() << " vs " << b.bookmarks.size() << "); ";
	if (a.gaps != b.gaps) os << "gaps (" << a.gaps.size() << " vs " << b.gaps.size() << "); ";
	if (a.density != b.density) os << "density (" << a.density.size() << " vs " << b.density.size() << " bins); ";
	if (a.activityEvents != b.activityEvents) os << "activity events " << a.activityEvents << " vs " << b.activityEvents << "; ";
	return os.str();
}

class Tee {
public:
	explicit Tee(const sim::Script& sc, const WriterOptions& wo = {}) : sc_(sc) {
		auto w = Writer::create(std::make_unique<MemoryFile>(file_), fu::testHeader(), wo);
		REQUIRE_OK(w);
		writer_ = std::move(*w);
		for (std::size_t i = 0; i < sc_.steps.size();) {
			const sim::Step& s = sc_.steps[i];
			std::size_t n = 1;
			if (!s.isKeyframe && std::holds_alternative<SessionStart>(s.event.payload) && i + 1 < sc_.steps.size() && sc_.steps[i + 1].isKeyframe &&
				sc_.steps[i + 1].reason == KeyframeReason::SessionStart)
				n = 2;
			units_.emplace_back(i, i + n);
			i += n;
		}
	}

	std::size_t units() const { return units_.size(); }
	std::size_t played() const { return nextUnit_; }
	std::size_t stepsPlayed() const { return nextUnit_ == 0 ? 0 : units_[nextUnit_ - 1].second; }
	bool sessionOpen() const { return sessionOpen_; }
	std::uint64_t sessionEvents() const { return sessionEvents_; }
	std::uint32_t sessionOrdinal() const { return writer_->sessionCount() == 0 ? 0 : writer_->sessionCount() - 1; }  // of the open (or the last) session
	std::uint64_t lastT() const { return lastT_; }
	const ref::State& shadow() const { return shadow_; }
	const std::shared_ptr<MemoryFileState>& file() const { return file_; }
	const std::shared_ptr<LiveHub>& hub() const { return hub_; }
	const sim::Script& script() const { return sc_; }

	void playUnit() {
		REQUIRE(nextUnit_ < units_.size());
		for (std::size_t i = units_[nextUnit_].first; i < units_[nextUnit_].second; ++i) playStep(sc_.steps[i]);
		++nextUnit_;
	}
	void playTo(std::size_t unit) {
		while (nextUnit_ < unit) playUnit();
	}

	// What the Pipeline does when a viewer attaches: everything written so far goes to the file, then the hub is told where
	// things stand (a session being recorded: its number, how many events it has, the level now).
	std::shared_ptr<LiveHub> attach(std::uint64_t maxBytes = 256ull << 20) {
		auto hub = std::make_shared<LiveHub>(maxBytes);
		attachHub(hub);
		return hub;
	}
	void attachHub(const std::shared_ptr<LiveHub>& hub) {
		if (hub_) hub_->onEnd(false);  // a viewer that is replaced is told so
		rec::LiveAttach a;
		if (sessionOpen_) {
			REQUIRE_OK(writer_->flush(Durability::Os));
			a.sessionOpen = true;
			a.session = writer_->sessionCount() - 1;
			a.sessionEvents = sessionEvents_;
			a.t = lastT_;
			a.state = std::make_shared<const Snapshot>(shadow_.toSnapshot());
		}
		hub->onAttach(a);
		hub_ = hub;
	}
	void detach() {
		if (hub_) hub_->onEnd(false);
		hub_.reset();
	}

	void flush() { REQUIRE_OK(writer_->flush(Durability::Os)); }
	void close() { REQUIRE_OK(writer_->close()); }
	// A reader opened now: what the file holds right now (a viewer opens the file the writer is still writing).
	std::shared_ptr<const Reader> reader() const { return readerOf(file_); }

private:
	void playStep(const sim::Step& s) {
		if (s.isKeyframe) {
			REQUIRE_OK(writer_->appendKeyframe(s.t, s.reason, s.snapshot));
			if (s.reason == KeyframeReason::SessionStart) shadow_ = ref::State::fromSnapshot(s.snapshot);
			lastT_ = (std::max)(lastT_, s.t);
			if (hub_) hub_->onKeyframe(s.t, s.reason, std::make_shared<const Snapshot>(s.snapshot));
			return;
		}
		const Event& e = s.event;
		if (std::holds_alternative<SessionStart>(e.payload)) {
			sessionOpen_ = true;
			sessionEvents_ = 0;
			lastT_ = 0;
			if (hub_) hub_->onSession(writer_->sessionCount());  // its number in the file: asked before the Writer counts it
		}
		REQUIRE_OK(writer_->appendEvent(e));
		shadow_.apply(e);
		++sessionEvents_;
		lastT_ = (std::max)(lastT_, e.t);
		if (hub_) hub_->onEvent(e);
		if (std::holds_alternative<SessionEnd>(e.payload)) {
			sessionOpen_ = false;
			REQUIRE_OK(writer_->flush(Durability::Os));
			if (hub_) hub_->onEnd(false);
		}
	}

	const sim::Script& sc_;
	std::shared_ptr<MemoryFileState> file_ = std::make_shared<MemoryFileState>();
	std::unique_ptr<Writer> writer_;
	std::shared_ptr<LiveHub> hub_;
	std::vector<std::pair<std::size_t, std::size_t>> units_;
	std::size_t nextUnit_ = 0;
	bool sessionOpen_ = false;
	std::uint64_t sessionEvents_ = 0;
	TimeMs lastT_ = 0;
	ref::State shadow_;
};

// A model of the viewer: attach first, open the file afterwards, join file and hub. When the hub says "attach again"
// (another session began, or the memory bound was hit) it does so and rebuilds its engine.
class Viewer {
public:
	explicit Viewer(Tee& tee, EngineConfig cfg = {}, std::uint64_t hubBytes = 256ull << 20) : tee_(tee), cfg_(cfg), hubBytes_(hubBytes) {}

	std::unique_ptr<ReplayEngine> engine;
	bool live = false;
	std::uint64_t reattaches = 0;
	std::shared_ptr<LiveHub> hub;

	void start() {
		hub = tee_.attach(hubBytes_);
		open();
	}

	// To call after the recorder did something: takes in what the hub has, or starts again when it must.
	void follow() {
		const LiveHub::Status st = hub->status();
		const bool again = st.restarted || st.overflowed || (!live && st.sessionKnown && !st.ended);
		if (again) {
			if (st.restarted || st.overflowed) ++reattaches;
			hub = tee_.attach(hubBytes_);
			open();
			return;
		}
		if (engine) REQUIRE_OK(engine->refresh(true));
	}

	void open() {
		for (int tries = 0; tries < 3; ++tries) {
			// no flush here: the contract is that a file opened after the attach holds at least what the hub does not
			auto opened = openWithLive(tee_.reader(), hub);
			REQUIRE_OK(opened);
			live = opened->live;
			const bool again = opened->attachAgain;
			auto e = ReplayEngine::create(std::move(opened->sessions), cfg_);
			REQUIRE_OK(e);
			engine = std::move(*e);
			if (!again) return;
			++reattaches;  // what was opened is stale (a session began, or the hub was full): attach again and open again
			hub = tee_.attach(hubBytes_);
		}
		REQUIRE(false);  // a fresh hub never asks for it
	}

private:
	Tee& tee_;
	EngineConfig cfg_;
	std::uint64_t hubBytes_;
};

// Compares the engine with the oracle of the first `steps` steps of the script: the timeline's end and the state at some times.
// seeks >= 20: the full set of interesting times (edges of the sessions, event and keyframe times, random ones);
// fewer: the end, the start of the last session and `seeks` random times (the cheap check a loop makes after every step).
// "" = all well.
inline std::string checkAgainstOracle(ReplayEngine& e, const sim::Script& sc, std::size_t steps, Rng& rng, std::size_t seeks) {
	const Oracle o(sc, steps);
	if (e.timeline().total() != o.total())
		return "the timeline ends at " + std::to_string(e.timeline().total()) + " but the recording has " + std::to_string(o.total()) + " ms";
	std::vector<std::uint64_t> targets;
	if (seeks >= 20) {
		targets = seekTargets(o, rng, seeks);
	} else {
		targets.push_back(o.total());
		if (!o.sessionStarts().empty()) targets.push_back(o.sessionStarts().back());
		for (std::size_t i = 0; i < seeks && !o.items().empty(); ++i) targets.push_back(o.items()[rng.below(o.items().size())].rt);
	}
	for (const std::uint64_t rt : targets) {
		const std::string d = seekDiff(e, o, rt);
		if (!d.empty()) return d;
	}
	return {};
}

} // namespace lv
