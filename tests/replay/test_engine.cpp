// Phase 4 tests: the replay engine (src/core/replay/engine.*) against an independent oracle.
// The "done when" of the phase: random seeks match a full replay.
#include <limits>
#include "gen.hpp"
#include "scaffold.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace ltl::replay;

namespace {

constexpr std::uint64_t kHuge = (std::numeric_limits<std::uint64_t>::max)();

WriterOptions chunkSize(std::size_t events) {
	WriterOptions w;
	w.maxEventsPerChunk = events;
	return w;
}

// A mix of recordings: 1..4 sessions, short and long, keyframes dense and rare, levels edited outside the recorder between
// sessions, cosmetic events, small and big event chunks, files closed and files left as a crash leaves them.
struct Variant {
	rp::Recorded rec;
	EngineConfig cfg;
};

Variant variantFor(std::uint64_t seed) {
	Rng r(seed * 7919 + 13);
	static const std::uint32_t kfEvery[] = {5, 12, 40, 150, 100000};
	static const std::size_t chunks[] = {8, 64, 4096};
	static const std::uint64_t thresholds[] = {1, 20, 2048, kHuge};
	static const std::size_t batches[] = {1, 7, 512};
	Variant v;
	const auto sessions = static_cast<std::uint32_t>(1 + r.below(4));
	const auto events = static_cast<std::uint32_t>(20 + r.below(260));
	v.rec = rp::record(rp::scriptOf(seed, sessions, events, kfEvery[r.below(5)], r.chance(0.5), r.chance(0.3)), chunkSize(chunks[r.below(3)]), r.chance(0.7));
	v.cfg.restoreThresholdEvents = thresholds[r.below(4)];
	v.cfg.readBatch = batches[r.below(3)];
	return v;
}

} // namespace

TEST(random_seeks_match_a_full_replay) {
	long seeks = 0;
	for (std::uint64_t seed = 1; seed <= 60; ++seed) {
		Variant v = variantFor(seed);
		const rp::Oracle o(v.rec.script);
		auto e = rp::engineOf(v.rec, v.cfg);
		CHECK_EQ(e->timeline().total(), o.total());
		CHECK_EQ(e->timeline().sessions.size(), o.sessionStarts().size());
		Rng r(seed ^ 0xABCDEF);
		for (const std::uint64_t rt : rp::seekTargets(o, r, 40)) {
			CHECK_EQ(rp::seekDiff(*e, o, rt), "");
			++seeks;
		}
	}
	CHECK(seeks > 2000);
}

TEST(every_moment_of_small_recordings_replays_exactly) {
	for (std::uint64_t seed = 1; seed <= 12; ++seed) {
		rp::Recorded rec = rp::record(rp::scriptOf(seed, 2, 45, 10, seed % 2 == 0, seed % 3 == 0, 5), chunkSize(8), seed % 4 != 0);
		const rp::Oracle o(rec.script);
		EngineConfig cfg;
		cfg.restoreThresholdEvents = seed % 2 ? 1 : kHuge;
		auto e = rp::engineOf(rec, cfg);
		std::vector<std::uint64_t> times;
		for (const auto& it : o.items()) {
			times.push_back(it.rt);
			times.push_back(it.rt + 1);
			if (it.rt > 0) times.push_back(it.rt - 1);
		}
		std::sort(times.begin(), times.end());
		times.erase(std::unique(times.begin(), times.end()), times.end());
		Rng r(seed);
		rp::shuffle(times, r);
		for (const std::uint64_t rt : times) {
			CHECK_EQ(rp::seekDiff(*e, o, rt), "");
		}
	}
}

TEST(seeking_forward_then_backward_in_sweeps_matches) {
	// monotone sweeps in both directions: the pattern of dragging a scrubber
	for (std::uint64_t seed = 100; seed < 108; ++seed) {
		Variant v = variantFor(seed);
		const rp::Oracle o(v.rec.script);
		auto e = rp::engineOf(v.rec, v.cfg);
		const std::uint64_t total = o.total();
		for (std::uint64_t step = 0; step <= 40; ++step) CHECK_EQ(rp::seekDiff(*e, o, total * step / 40), "");
		for (std::uint64_t step = 40; step-- > 0;) CHECK_EQ(rp::seekDiff(*e, o, total * step / 40), "");
	}
}

TEST(playing_through_matches_the_oracle_at_every_frame) {
	for (std::uint64_t seed = 200; seed < 230; ++seed) {
		Variant v = variantFor(seed);
		const rp::Oracle o(v.rec.script);
		auto e = rp::engineOf(v.rec, v.cfg);
		Rng r(seed);
		rp::Oracle::Cursor cursor(o);
		rp::Mirror mirror;
		e->clock().setSpeed(kSpeedLadder[r.below(static_cast<std::uint64_t>(kSpeedLadderSize))]);
		e->clock().play();
		std::uint64_t last = 0;
		long frames = 0;
		const std::uint64_t takeEvery = 1 + r.below(12);
		while (e->clock().playing() && frames < 2'000'000) {
			REQUIRE_OK(e->tick(1 + r.below(40)));
			++frames;
			const Position p = e->position();
			CHECK(p.recording >= last);
			last = p.recording;
			CHECK(e->warp().toWarped(p.recording) <= p.warped + 1e-3);  // never ahead of the clock
			CHECK_EQ(rp::stateDiff(e->state(), cursor.advanceTo(p.recording)), "");
			if (frames % static_cast<long>(takeEvery) == 0) CHECK_EQ(mirror.apply(e->takeChanges(), e->state()), "");
		}
		CHECK(!e->clock().playing());
		CHECK(e->clock().atEnd());
		CHECK_EQ(e->position().recording, o.total());
		CHECK_EQ(mirror.apply(e->takeChanges(), e->state()), "");
		CHECK_EQ(rp::stateDiff(e->state(), o.stateAt(o.total())), "");
	}
}

TEST(a_mirror_of_the_change_feed_follows_seeks_and_play) {
	for (std::uint64_t seed = 300; seed < 330; ++seed) {
		Variant v = variantFor(seed);
		const rp::Oracle o(v.rec.script);
		auto e = rp::engineOf(v.rec, v.cfg);
		Rng r(seed);
		rp::Mirror mirror;
		CHECK_EQ(mirror.apply(e->takeChanges(), e->state()), "");  // the first look at a new engine says "rebuild"
		CHECK_EQ(mirror.rebuilds, 1);
		for (int step = 0; step < 60; ++step) {
			const auto what = r.below(3);
			if (what == 0) {
				REQUIRE_OK(e->seekRecording(r.below(o.total() + 1)));
			} else if (what == 1) {
				REQUIRE_OK(e->seekFraction(static_cast<double>(r.below(1001)) / 1000.0));
			} else {
				e->clock().setSpeed(kSpeedLadder[r.below(static_cast<std::uint64_t>(kSpeedLadderSize))]);
				e->clock().play();
				for (auto n = 1 + r.below(30); n > 0; --n) REQUIRE_OK(e->tick(1 + r.below(60)));
			}
			if (r.chance(0.6)) CHECK_EQ(mirror.apply(e->takeChanges(), e->state()), "");  // otherwise the changes pile up
		}
		CHECK_EQ(mirror.apply(e->takeChanges(), e->state()), "");
		CHECK_EQ(rp::stateDiff(e->state(), o.stateAt(e->position().recording)), "");
	}
}

TEST(a_seek_costs_no_more_than_the_keyframe_spacing) {
	// keyframes every 25 events: whatever the target, a seek applies about that many events, not the whole recording
	rp::Recorded rec = rp::record(rp::scriptOf(77, 3, 600, 25, false, false, 4), chunkSize(64));
	const rp::Oracle o(rec.script);
	EngineConfig cfg;
	cfg.restoreThresholdEvents = 1;  // restore whenever a keyframe lies ahead
	auto e = rp::engineOf(rec, cfg);
	// the largest number of events between a keyframe and the next one, in any session
	std::uint64_t widest = 0;
	const auto sessions = openFileSessions(rec.reader);
	REQUIRE_OK(sessions);
	for (const auto& sess : *sessions) {
		std::uint64_t prev = 0;
		for (std::size_t i = 0; i < sess->keyframeCount(); ++i) {
			widest = (std::max)(widest, sess->keyframe(i).eventIndex - prev);
			prev = sess->keyframe(i).eventIndex;
		}
		widest = (std::max)(widest, sess->eventCount() - prev);
	}
	CHECK(widest >= 25 && widest < 120);  // groups of events of one action make it a little more than 25
	Rng r(5);
	std::uint64_t worst = 0;
	for (int i = 0; i < 300; ++i) {
		const std::uint64_t before = e->stats().eventsApplied;
		CHECK_EQ(rp::seekDiff(*e, o, r.below(o.total() + 1)), "");
		worst = (std::max)(worst, e->stats().eventsApplied - before);
	}
	CHECK(worst <= widest + 2);
	CHECK(worst > 0);
	CHECK(e->stats().restores > 100);
}

TEST(forward_seeks_play_forward_when_the_jump_is_short_and_restore_when_it_is_long) {
	rp::Recorded rec = rp::record(rp::scriptOf(9, 1, 900, 30, false, false, 4), chunkSize(64));
	const rp::Oracle o(rec.script);
	EngineConfig cfg;
	cfg.restoreThresholdEvents = 100;
	auto e = rp::engineOf(rec, cfg);
	const auto restores0 = e->stats().restores;
	// a small step forward: no restore
	CHECK_EQ(rp::seekDiff(*e, o, o.total() / 100), "");
	CHECK_EQ(e->stats().restores, restores0);
	CHECK(e->stats().forwardSeeks >= 1);
	// a long jump forward: restores from a keyframe
	CHECK_EQ(rp::seekDiff(*e, o, o.total() * 9 / 10), "");
	CHECK_EQ(e->stats().restores, restores0 + 1);
	// back: always a restore
	CHECK_EQ(rp::seekDiff(*e, o, o.total() / 2), "");
	CHECK_EQ(e->stats().restores, restores0 + 2);
	// with the threshold out of reach a forward seek never restores
	EngineConfig never;
	never.restoreThresholdEvents = kHuge;
	auto f = rp::engineOf(rec, never);
	const auto r0 = f->stats().restores;
	CHECK_EQ(rp::seekDiff(*f, o, o.total() * 9 / 10), "");
	CHECK_EQ(f->stats().restores, r0);
}

// ---------------------------------------------------------------------------------------------
// recordings that are not the happy case
// ---------------------------------------------------------------------------------------------

namespace {

// Every seek target, one play-through and a mirror check for one recording: the engine must agree with the oracle everywhere.
void expectReplaysLikeTheOracle(const rp::Recorded& rec, std::uint64_t seed, const EngineConfig& cfg = {}) {
	const rp::Oracle o(rec.script);
	auto e = rp::engineOf(rec, cfg);
	CHECK_EQ(e->timeline().total(), o.total());
	Rng r(seed);
	for (const std::uint64_t rt : rp::seekTargets(o, r, 60)) CHECK_EQ(rp::seekDiff(*e, o, rt), "");
	// and a play-through from the start
	REQUIRE_OK(e->seekRecording(0));
	rp::Oracle::Cursor cursor(o);
	rp::Mirror mirror;
	CHECK_EQ(mirror.apply(e->takeChanges(), e->state()), "");
	e->clock().setSpeed(16);
	e->clock().play();
	long frames = 0;
	while (e->clock().playing() && frames++ < 1'000'000) {
		REQUIRE_OK(e->tick(1 + r.below(30)));
		CHECK_EQ(rp::stateDiff(e->state(), cursor.advanceTo(e->position().recording)), "");
		CHECK_EQ(mirror.apply(e->takeChanges(), e->state()), "");
	}
	CHECK_EQ(e->position().recording, o.total());
}

} // namespace

TEST(recordings_without_keyframes_replay_from_the_start) {
	for (std::uint64_t seed = 400; seed < 408; ++seed) {
		const sim::Script base = rp::scriptOf(seed, 3, 120, 15, false, false, 12, true);  // no outside edits: events alone explain the levels
		// 1. no keyframe at all
		expectReplaysLikeTheOracle(rp::record(rp::withoutKeyframes(base, [](const sim::Step&, std::uint32_t) { return true; }), chunkSize(16)), seed);
		// 2. only the start keyframes (nothing in between)
		expectReplaysLikeTheOracle(rp::record(rp::withoutKeyframes(base, [](const sim::Step& s, std::uint32_t) { return s.reason != KeyframeReason::SessionStart; }), chunkSize(16)), seed);
		// 3. the middle session has no start keyframe, the others have
		expectReplaysLikeTheOracle(rp::record(rp::withoutKeyframes(base, [](const sim::Step& s, std::uint32_t session) {
			return session == 1 && s.reason == KeyframeReason::SessionStart;
		}), chunkSize(16)), seed);
		// 4. the first session has none (a file from before start keyframes existed)
		expectReplaysLikeTheOracle(rp::record(rp::withoutKeyframes(base, [](const sim::Step& s, std::uint32_t session) {
			return session == 0 && s.reason == KeyframeReason::SessionStart;
		}), chunkSize(16)), seed);
		// 5. no keyframes in the middle session at all (neither start nor interval)
		expectReplaysLikeTheOracle(rp::record(rp::withoutKeyframes(base, [](const sim::Step&, std::uint32_t session) { return session == 1; }), chunkSize(16)), seed);
	}
}

TEST(recordings_cut_off_by_a_crash_replay_up_to_the_cut) {
	for (std::uint64_t seed = 500; seed < 516; ++seed) {
		const sim::Script base = rp::scriptOf(seed, 3, 90, 20, seed % 2 == 0);
		Rng r(seed);
		// the cut falls anywhere: before the first keyframe, between a session's start event and its keyframe, mid-session,
		// right before the end of a session, inside the last session
		std::vector<std::size_t> cuts = {1, 2, 3, base.steps.size() - 1, base.steps.size() - 2};
		for (int i = 0; i < 6; ++i) cuts.push_back(1 + static_cast<std::size_t>(r.below(base.steps.size() - 1)));
		for (const std::size_t cut : cuts) {
			rp::Recorded rec = rp::record(rp::truncated(base, cut), chunkSize(1 + static_cast<std::size_t>(r.below(40))), false);
			expectReplaysLikeTheOracle(rec, seed + cut);
		}
	}
}

TEST(a_session_whose_start_keyframe_is_missing_replays_its_events) {
	// the last session lost its start keyframe (and nothing else): its events are all there, so they must play
	const sim::Script base = rp::scriptOf(610, 2, 80, 25, false, false, 12, true);
	const sim::Script noStart = rp::withoutKeyframes(base, [](const sim::Step& s, std::uint32_t session) {
		return session == 1 && s.reason == KeyframeReason::SessionStart;
	});
	expectReplaysLikeTheOracle(rp::record(rp::truncated(noStart, noStart.steps.size() - 3), chunkSize(16), false), 610);
	// ... and a last session that has no keyframe at all (a crash before its first keyframe reached the disk can leave that)
	const sim::Script noKeyframes = rp::withoutKeyframes(base, [](const sim::Step&, std::uint32_t session) { return session == 1; });
	expectReplaysLikeTheOracle(rp::record(rp::truncated(noKeyframes, noKeyframes.steps.size() - 3), chunkSize(16), false), 611);
}

TEST(an_empty_recording_is_a_valid_recording) {
	auto st = std::make_shared<MemoryFileState>();
	auto w = Writer::create(std::make_unique<MemoryFile>(st), fu::testHeader());
	REQUIRE_OK(w);
	REQUIRE_OK((*w)->close());
	auto reader = rp::readerOf(st);
	auto e = ReplayEngine::createFromFile(reader);
	REQUIRE_OK(e);
	ReplayEngine& eng = **e;
	CHECK_EQ(eng.sessionCount(), 0);
	CHECK_EQ(eng.timeline().total(), 0);
	CHECK_EQ(eng.warp().totalWarped(), 0.0);
	CHECK(eng.state().objects.empty());
	CHECK_OK(eng.seekRecording(0));
	CHECK_OK(eng.seekRecording(12345));
	CHECK_OK(eng.seekFraction(0.5));
	eng.clock().play();
	CHECK_OK(eng.tick(16));
	CHECK_OK(eng.tick(16));
	const Position p = eng.position();
	CHECK_EQ(p.recording, 0);
	CHECK_EQ(p.session, 0);
	CHECK_EQ(p.fraction, 0.0);
	auto grew = eng.refresh(true);
	REQUIRE_OK(grew);
	CHECK(!*grew);
	CHECK(eng.takeChanges().rebuild);
}

TEST(a_session_that_lasts_no_time_is_fine) {
	// SessionStart at 0, a keyframe, SessionEnd at 0: nothing to play, but a level to show
	sim::Script sc;
	ref::State st;
	Rng rng(3);
	for (ObjectId rid = 1; rid <= 5; ++rid) st.objects[rid] = gen::object(rng, rid, 0);
	st.nextRid = 6;
	SessionStart ss;
	ss.wallClockUnixMs = 1'700'000'000'000;
	ss.gdVersion = 2091;
	ss.modVersion = "t";
	sim::Step a;
	a.event = Event{0, 0, ss};
	sim::Step k;
	k.isKeyframe = true;
	k.t = 0;
	k.reason = KeyframeReason::SessionStart;
	k.snapshot = st.toSnapshot();
	sim::Step z;
	z.event = Event{0, 0, SessionEnd{1'700'000'000'000, SessionEndReason::SavedAndExited}};
	sc.steps = {a, k, z};
	rp::Recorded rec = rp::record(std::move(sc));
	auto e = rp::engineOf(rec);
	CHECK_EQ(e->timeline().total(), 0);
	CHECK_EQ(e->state().objects.size(), 5);
	CHECK_OK(e->seekFraction(1.0));
	CHECK_EQ(e->state().objects.size(), 5);
	CHECK(e->position().atEnd);
}

TEST(positions_report_the_session_and_the_time_inside_it) {
	rp::Recorded rec = rp::record(rp::scriptOf(33, 3, 100, 20, true));
	const rp::Oracle o(rec.script);
	auto e = rp::engineOf(rec);
	REQUIRE_EQ(o.sessionStarts().size(), 3);
	Rng r(1);
	for (int i = 0; i < 100; ++i) {
		const std::uint64_t rt = r.below(o.total() + 1);
		REQUIRE_OK(e->seekRecording(rt));
		const Position p = e->position();
		std::size_t expectSession = 0;
		for (std::size_t s = 0; s < o.sessionStarts().size(); ++s)
			if (o.sessionStarts()[s] <= rt) expectSession = s;  // the later session wins at a boundary
		CHECK_EQ(p.recording, rt);
		CHECK_EQ(p.session, expectSession);
		CHECK_EQ(p.t, rt - o.sessionStarts()[expectSession]);
		const double expectFraction = e->warp().totalWarped() > 0 ? e->warp().toWarped(rt) / e->warp().totalWarped() : 0.0;
		CHECK(std::abs(p.fraction - expectFraction) < 1e-9);
		CHECK_EQ(p.atEnd, rt >= o.total());
	}
}

TEST(seeking_by_fraction_lands_where_the_scrubber_points) {
	rp::Recorded rec = rp::record(rp::scriptOf(34, 2, 150, 30, false));
	const rp::Oracle o(rec.script);
	auto e = rp::engineOf(rec);
	const double total = e->warp().totalWarped();
	CHECK(total > 0.0);
	for (const double f : {0.0, 0.001, 0.25, 0.5, 0.999, 1.0}) {
		REQUIRE_OK(e->seekFraction(f));
		const Position p = e->position();
		CHECK(std::abs(p.warped - f * total) < 1e-6);
		CHECK_EQ(p.recording, e->warp().toRecording(f * total));
		CHECK_EQ(rp::stateDiff(e->state(), o.stateAt(p.recording)), "");
	}
	// nonsense is clamped
	REQUIRE_OK(e->seekFraction(-3.0));
	CHECK_EQ(e->position().recording, 0);
	REQUIRE_OK(e->seekFraction(7.0));
	CHECK_EQ(e->position().recording, o.total());
	REQUIRE_OK(e->seekFraction(std::numeric_limits<double>::quiet_NaN()));
	CHECK_EQ(e->position().recording, 0);
	REQUIRE_OK(e->seekWarped(std::numeric_limits<double>::infinity()));
	CHECK_EQ(e->position().recording, o.total());
}

TEST(changing_the_warp_keeps_the_place_in_the_recording) {
	rp::Recorded rec = rp::record(rp::scriptOf(35, 2, 200, 30, false));
	const rp::Oracle o(rec.script);
	auto e = rp::engineOf(rec);
	const std::uint64_t mid = o.total() / 2;
	REQUIRE_OK(e->seekRecording(mid));
	const double before = e->warp().totalWarped();
	WarpConfig off;
	off.idleCompression = false;
	e->setWarpConfig(off);
	CHECK(e->warp().totalWarped() >= before);
	CHECK_EQ(e->warp().totalWarped(), static_cast<double>(o.total()));  // nothing compressed: warped time == recording time
	CHECK_EQ(e->position().recording, mid);
	CHECK(std::abs(e->position().warped - static_cast<double>(mid)) < 1e-6);
	CHECK_EQ(e->clock().end(), e->warp().totalWarped());
	CHECK_EQ(rp::stateDiff(e->state(), o.stateAt(mid)), "");
	// and playing on from there is still right
	e->clock().play();
	e->clock().setSpeed(8);
	rp::Oracle::Cursor cursor(o);
	for (int i = 0; i < 100000 && e->clock().playing(); ++i) {
		REQUIRE_OK(e->tick(16));
		CHECK_EQ(rp::stateDiff(e->state(), cursor.advanceTo(e->position().recording)), "");
	}
	CHECK_EQ(e->position().recording, o.total());
	// adaptive speed on top of it
	WarpConfig adaptive;
	adaptive.adaptive = true;
	e->setWarpConfig(adaptive);
	REQUIRE_OK(e->seekRecording(mid));
	CHECK_EQ(e->position().recording, mid);
	CHECK_EQ(rp::stateDiff(e->state(), o.stateAt(mid)), "");
}

TEST(the_opening_scan_reports_progress_and_can_be_cancelled) {
	rp::Recorded rec = rp::record(rp::scriptOf(36, 2, 200, 30, false));
	const rp::Oracle o(rec.script);
	ScanControl ctl;
	auto e = ReplayEngine::createFromFile(rec.reader, {}, &ctl);
	REQUIRE_OK(e);
	std::uint64_t events = 0;
	for (const auto& it : o.items())
		if (!it.step->isKeyframe) ++events;
	CHECK_EQ(ctl.eventsTotal.load(), events);
	CHECK_EQ(ctl.eventsDone.load(), events);
	ScanControl cancelled;
	cancelled.cancel.store(true);
	auto none = ReplayEngine::createFromFile(rec.reader, {}, &cancelled);
	CHECK(!none);
}

TEST(a_whole_play_through_applies_each_event_once_and_loads_one_keyframe_per_session) {
	rp::Recorded rec = rp::record(rp::scriptOf(37, 3, 150, 30, true));
	const rp::Oracle o(rec.script);
	auto e = rp::engineOf(rec);
	std::uint64_t events = 0;
	for (const auto& it : o.items())
		if (!it.step->isKeyframe) ++events;
	e->clock().setSpeed(64);
	e->clock().play();
	for (int i = 0; i < 1'000'000 && e->clock().playing(); ++i) REQUIRE_OK(e->tick(20));
	const EngineStats& s = e->stats();
	CHECK_EQ(s.restores, 1);                 // the one at the start
	CHECK_EQ(s.resetsPlayed, 2);             // the starts of sessions 2 and 3, applied while playing
	CHECK_EQ(s.keyframesLoaded, 3);          // one start keyframe per session
	CHECK_EQ(s.eventsApplied, events - 1);   // the start keyframe of the first session stands in for its SessionStart event
	CHECK_EQ(s.forwardSeeks, 0);
}

// ---------------------------------------------------------------------------------------------
// a disk that fails
// ---------------------------------------------------------------------------------------------

namespace {

class FlakySession final : public ISessionData {
public:
	explicit FlakySession(std::shared_ptr<ISessionData> inner) : in_(std::move(inner)) {}
	bool failEvents = false, failKeyframes = false;
	int eventReads = 0;

	SessionHeader header() const override { return in_->header(); }
	std::uint64_t eventCount() const override { return in_->eventCount(); }
	TimeMs duration() const override { return in_->duration(); }
	bool complete() const override { return in_->complete(); }
	Result<void> readEvents(std::uint64_t first, std::uint64_t count, std::vector<Event>& out) override {
		++eventReads;
		if (failEvents) return fail(ErrorCode::Io, "the disk said no (injected)");
		return in_->readEvents(first, count, out);
	}
	std::size_t keyframeCount() const override { return in_->keyframeCount(); }
	KeyframeInfo keyframe(std::size_t i) const override { return in_->keyframe(i); }
	Result<std::shared_ptr<const Snapshot>> loadKeyframe(std::size_t i) override {
		if (failKeyframes) return fail(ErrorCode::Io, "the disk said no (injected)");
		return in_->loadKeyframe(i);
	}
	bool refresh() override { return in_->refresh(); }

private:
	std::shared_ptr<ISessionData> in_;
};

} // namespace

TEST(a_read_error_is_reported_and_playing_resumes_when_the_disk_does) {
	rp::Recorded rec = rp::record(rp::scriptOf(38, 2, 200, 40, true), chunkSize(8));
	const rp::Oracle o(rec.script);
	auto sessions = openFileSessions(rec.reader);
	REQUIRE_OK(sessions);
	std::vector<std::shared_ptr<FlakySession>> flaky;
	std::vector<std::shared_ptr<ISessionData>> wrapped;
	for (const auto& s : *sessions) {
		flaky.push_back(std::make_shared<FlakySession>(s));
		wrapped.push_back(flaky.back());
	}
	EngineConfig cfg;
	cfg.readBatch = 4;  // many small reads: the failure lands in the middle of things
	auto e = ReplayEngine::create(wrapped, cfg);
	REQUIRE_OK(e);
	ReplayEngine& eng = **e;
	const auto setFail = [&](bool events, bool keyframes) {
		for (auto& f : flaky) {
			f->failEvents = events;
			f->failKeyframes = keyframes;
		}
	};

	// playing: the error comes back, nothing throws, and once the disk is back the replay carries on correctly
	eng.clock().setSpeed(8);
	eng.clock().play();
	rp::Oracle::Cursor cursor(o);
	int errors = 0;
	for (int i = 0; i < 2'000'000 && eng.clock().playing(); ++i) {
		setFail(i % 7 == 3, false);
		const auto r = eng.tick(25);
		if (!r) {
			++errors;
			CHECK(r.error().code == ErrorCode::Io);
			continue;
		}
		CHECK_EQ(rp::stateDiff(eng.state(), cursor.advanceTo(eng.position().recording)), "");
	}
	CHECK(errors > 0);
	setFail(false, false);
	REQUIRE_OK(eng.tick(25));
	CHECK_EQ(rp::stateDiff(eng.state(), o.stateAt(eng.position().recording)), "");

	// seeking: a failed seek leaves the engine usable, and the same seek works afterwards
	Rng r(9);
	for (int i = 0; i < 60; ++i) {
		const std::uint64_t rt = r.below(o.total() + 1);
		setFail(r.chance(0.5), r.chance(0.5));
		if (!eng.seekRecording(rt)) {
			setFail(false, false);
			CHECK_EQ(rp::seekDiff(eng, o, rt), "");
		} else {
			CHECK_EQ(rp::stateDiff(eng.state(), o.stateAt(rt)), "");
		}
		setFail(false, false);
	}
}

TEST(a_state_built_from_a_snapshot_does_not_depend_on_the_order_of_its_objects) {
	// State::fromSnapshot inserts a sorted object list in O(1) per object; a list that is not sorted (or repeats a rid:
	// the last record of a rid wins, as with plain insertion) must still end up the same.
	Rng rng(101);
	for (int round = 0; round < 40; ++round) {
		Snapshot s;
		s.nextRid = 1 + rng.below(40);
		const std::size_t n = rng.below(300);
		std::map<ObjectId, ObjectRecord> expect;
		ObjectId maxRid = 0;
		for (std::size_t i = 0; i < n; ++i) {
			ObjectRecord o = gen::object(rng, 1 + rng.below(round % 3 == 0 ? 40 : 100000), 0);  // (round % 3 == 0: few rids, so many repeats)
			s.objects.push_back(o);
			expect[o.rid] = o;
			maxRid = (std::max)(maxRid, o.rid);
		}
		if (round % 2 == 0) {  // half of the rounds: the sorted case the format promises
			std::stable_sort(s.objects.begin(), s.objects.end(), [](const ObjectRecord& a, const ObjectRecord& b) { return a.rid < b.rid; });
			expect.clear();
			for (const ObjectRecord& o : s.objects) expect[o.rid] = o;
		}
		const State st = State::fromSnapshot(s);
		REQUIRE_EQ(st.objects.size(), expect.size());
		auto a = st.objects.begin();
		auto b = expect.begin();
		for (; a != st.objects.end(); ++a, ++b) {
			REQUIRE_EQ(a->first, b->first);
			CHECK(exactlyEqual(a->second, b->second));
		}
		CHECK_EQ(st.nextRid, (std::max)(s.nextRid, maxRid + (n ? 1 : 0)));
	}
}
