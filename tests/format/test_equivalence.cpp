// The format-level precursor of Phase 4's "random seeks match a full replay": a recording must
// carry enough information that  nearest keyframe + forward replay  ==  replay from the start.
#include "file_util.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace fu;

namespace {

struct Loaded {
	std::vector<Event> events;
	std::vector<std::uint32_t> eventSession;  // session of each event
	std::vector<Keyframe> keyframes;
};

Loaded load(const Reader& r) {
	Loaded L;
	for (std::size_t i = 0; i < r.index().chunks.size(); ++i) {
		const ChunkInfo& c = r.index().chunks[i];
		if (c.is(ChunkType::Events)) {
			auto evs = r.readEvents(i);
			REQUIRE_OK(evs);
			for (auto& e : *evs) { L.events.push_back(e); L.eventSession.push_back(c.h.session); }
		} else if (c.is(ChunkType::Keyframe)) {
			auto kf = r.readKeyframe(i);
			REQUIRE_OK(kf);
			L.keyframes.push_back(std::move(*kf));
		}
	}
	return L;
}

// Full replay from the first keyframe. after[n] = state after n events (meaningful from the first
// keyframe's ordinal on: before it the recording defines no state). At every later keyframe the
// replayed state must equal the keyframe exactly - unless `continuous` is false and the keyframe
// starts a session, in which case the session starts from its own snapshot (the level was reloaded).
std::vector<Snapshot> fullReplay(const Loaded& L, bool continuous) {
	std::vector<Snapshot> after(L.events.size() + 1);
	ref::State state;
	std::size_t applied = 0, nextKf = 0;
	auto atKeyframes = [&] {
		while (nextKf < L.keyframes.size() && L.keyframes[nextKf].eventSeq == applied) {
			const Keyframe& k = L.keyframes[nextKf];
			const bool restart = nextKf == 0 || (!continuous && k.reason == KeyframeReason::SessionStart);
			if (restart) state = ref::State::fromSnapshot(k.snapshot);
			else CHECK(exactlyEqual(state.toSnapshot(), k.snapshot));
			++nextKf;
		}
	};
	atKeyframes();
	after[0] = state.toSnapshot();
	for (std::size_t i = 0; i < L.events.size(); ++i) {
		state.apply(L.events[i]);
		++applied;
		atKeyframes();  // a keyframe at this ordinal is part of the state "after n events"
		after[applied] = state.toSnapshot();
	}
	CHECK_EQ(nextKf, L.keyframes.size());
	return after;
}

void checkSeeks(const Reader& r, const Loaded& L, const std::vector<Snapshot>& after, std::uint32_t sessions, std::uint64_t seed) {
	Rng pick(seed * 31 + 1);
	const std::uint64_t firstSeq = L.keyframes.front().eventSeq;

	// by event ordinal: nearest earlier keyframe + forward replay == full replay
	for (int i = 0; i < 80; ++i) {
		const std::size_t n = static_cast<std::size_t>(firstSeq + pick.below(L.events.size() + 1 - firstSeq));
		std::size_t best = L.keyframes.size();
		for (std::size_t k = 0; k < L.keyframes.size(); ++k)
			if (L.keyframes[k].eventSeq <= n) best = k;
		REQUIRE(best < L.keyframes.size());
		ref::State s = ref::State::fromSnapshot(L.keyframes[best].snapshot);
		for (std::size_t e = static_cast<std::size_t>(L.keyframes[best].eventSeq); e < n; ++e) s.apply(L.events[e]);
		CHECK(exactlyEqual(s.toSnapshot(), after[n]));
	}

	// by time through the reader's index: findKeyframe(session, t) + forward replay == full replay
	for (int i = 0; i < 80; ++i) {
		const std::uint32_t session = static_cast<std::uint32_t>(pick.below(sessions));
		TimeMs maxT = 0;
		for (std::size_t e = 0; e < L.events.size(); ++e) if (L.eventSession[e] == session) maxT = (std::max)(maxT, L.events[e].t);
		const TimeMs t = pick.below(maxT + 1);
		const std::pair<std::uint32_t, TimeMs> target{session, t};
		std::size_t n = 0;  // number of events at or before (session, t)
		while (n < L.events.size() && std::pair<std::uint32_t, TimeMs>{L.eventSession[n], L.events[n].t} <= target) ++n;
		auto chunk = r.findKeyframe(session, t);
		REQUIRE(chunk.has_value());
		auto kf = r.readKeyframe(*chunk);
		REQUIRE_OK(kf);
		const bool keyframeNotAfterTarget = std::pair<std::uint32_t, TimeMs>{kf->session, kf->t} <= target;
		CHECK(keyframeNotAfterTarget);
		CHECK(kf->eventSeq <= n);
		ref::State s = ref::State::fromSnapshot(kf->snapshot);
		for (std::size_t e = static_cast<std::size_t>(kf->eventSeq); e < n; ++e) s.apply(L.events[e]);
		CHECK(exactlyEqual(s.toSnapshot(), after[n]));
	}

	// every session starts with keyframe 0 at t = 0, right after its SessionStart event
	std::vector<bool> sawStart(sessions, false);
	for (const Keyframe& k : L.keyframes) {
		if (k.reason != KeyframeReason::SessionStart) continue;
		CHECK_EQ(k.t, 0u);
		CHECK(std::holds_alternative<SessionStart>(L.events[static_cast<std::size_t>(k.eventSeq) - 1].payload));
		sawStart[k.session] = true;
	}
	for (bool b : sawStart) CHECK(b);
}

void runCase(std::uint64_t seed, bool cosmetic, std::uint32_t keyframeEvery, std::size_t perChunk, std::uint32_t sessions, std::uint32_t events) {
	Rng rng(seed);
	sim::ScriptOptions o;
	o.sessions = sessions; o.eventsPerSession = events; o.cosmetic = cosmetic; o.keyframeEvery = keyframeEvery; o.maxCreate = 20;
	const sim::Script sc = sim::makeScript(rng, o);
	WriterOptions opt; opt.maxEventsPerChunk = perChunk;
	auto st = writeScript(sc, opt);
	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	REQUIRE(r->report().usedFooter);
	const Loaded L = load(*r);
	REQUIRE_EQ(L.events.size(), sc.eventCount);
	REQUIRE_EQ(L.keyframes.size(), sc.keyframes);
	CHECK(sameEvents(L.events, scriptEvents(sc), L.events.size()));

	const auto after = fullReplay(L, /*continuous=*/true);  // the simulated editor carries its state from session to session
	CHECK(exactlyEqual(after.back(), sc.finalState.toSnapshot()));
	checkSeeks(*r, L, after, sessions, seed);
}

} // namespace

TEST(equivalence_keyframe_plus_forward_replay_equals_full_replay) {
	runCase(1, false, 40, 4096, 2, 200);
	runCase(2, true, 25, 9, 3, 220);
	runCase(3, true, 90, 5, 2, 300);
	runCase(4, false, 15, 33, 3, 150);
	runCase(5, true, 60, 4096, 1, 500);
}

TEST(equivalence_holds_when_the_file_was_recovered_and_continued) {
	// Session 0 is cut by a crash (a torn chunk at the end), the file is recovered and continued with a
	// second session that starts from its own fresh snapshot (the level was reloaded in the editor).
	Rng rng(77), rng2(78);
	sim::ScriptOptions o; o.sessions = 1; o.eventsPerSession = 200; o.keyframeEvery = 30; o.cosmetic = true;
	const sim::Script a = sim::makeScript(rng, o);
	const sim::Script b = sim::makeScript(rng2, o);
	auto st = writeScript(a, {}, /*close=*/false);
	st->data.insert(st->data.end(), 77, Byte{0x33});  // junk where the next chunk was being written
	OpenReport rep;
	auto w = Writer::openForAppend(std::make_unique<MemoryFile>(st), {}, &rep);
	REQUIRE_OK(w);
	CHECK(rep.recovered);
	CHECK_EQ(rep.discardedBytes, 77u);
	playScript(**w, b);
	CHECK_OK((*w)->close());

	MemoryFile mf(st);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	CHECK_OK(r->verify());
	const Loaded L = load(*r);
	REQUIRE_EQ(L.events.size(), a.eventCount + b.eventCount);
	REQUIRE_EQ(L.keyframes.size(), a.keyframes + b.keyframes);
	const auto after = fullReplay(L, /*continuous=*/false);
	checkSeeks(*r, L, after, 2, 99);
	// each session's final state is what its script's editor ended with
	CHECK(exactlyEqual(after[static_cast<std::size_t>(a.eventCount)], a.finalState.toSnapshot()));
	CHECK(exactlyEqual(after.back(), b.finalState.toSnapshot()));
}
