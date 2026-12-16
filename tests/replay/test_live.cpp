// Phase 4 tests: watching a recording while it is written (src/core/replay/live.*: LiveHub, LiveSession, openWithLive) and
// the engine on top of it. The recording is a script (see scaffold.hpp: the independent oracle), written through the real
// Writer by the Tee of live_rig.hpp, which feeds the hub in the order and with the hand-over the Pipeline uses.
#include "live_rig.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace ltl::replay;
using lv::Tee;
using lv::Viewer;

namespace {

std::shared_ptr<const Snapshot> snapOf(const sim::Step& s) { return std::make_shared<const Snapshot>(s.snapshot); }

// Steps [from, to) go to a hub the way the Pipeline hands them over (without a file).
void feed(const std::shared_ptr<LiveHub>& hub, const sim::Script& sc, std::size_t from, std::size_t to, std::uint32_t& nextOrdinal) {
	for (std::size_t i = from; i < to; ++i) {
		const sim::Step& s = sc.steps[i];
		if (s.isKeyframe) {
			hub->onKeyframe(s.t, s.reason, snapOf(s));
			continue;
		}
		if (std::holds_alternative<SessionStart>(s.event.payload)) hub->onSession(nextOrdinal++);
		hub->onEvent(s.event);
		if (std::holds_alternative<SessionEnd>(s.event.payload)) hub->onEnd(false);
	}
}

std::vector<Event> readAll(ISessionData& s, std::uint64_t first = 0) {
	std::vector<Event> out;
	const auto r = s.readEvents(first, UINT64_MAX, out);
	REQUIRE_OK(r);
	return out;
}

// What a seek relies on in the keyframes a session offers: sorted, every keyframe the recording wrote among them, and each one
// the level after exactly the events before it. `exp` is what the script says the session holds so far. "" = all well.
std::string keyframeDiff(ISessionData& s, const rp::ScriptSession& exp) {
	std::ostringstream os;
	if (s.eventCount() != exp.events.size()) {
		os << "the session holds " << s.eventCount() << " events but the recording wrote " << exp.events.size() << "; ";
		return os.str();
	}
	for (std::size_t i = 1; i < s.keyframeCount(); ++i) {
		const KeyframeInfo a = s.keyframe(i - 1);
		const KeyframeInfo b = s.keyframe(i);
		if (b.eventIndex < a.eventIndex || b.t < a.t) {
			os << "keyframe " << i << " (event " << b.eventIndex << ", t " << b.t << ") is out of order after (event " << a.eventIndex << ", t " << a.t << "); ";
			return os.str();
		}
	}
	for (const auto& k : exp.keyframes) {
		bool found = false;
		for (std::size_t i = 0; i < s.keyframeCount() && !found; ++i) {
			const KeyframeInfo info = s.keyframe(i);
			found = info.t == k.t && info.eventIndex == k.eventIndex;
		}
		if (!found) {
			os << "the keyframe at event " << k.eventIndex << " (t " << k.t << ") is not offered; ";
			return os.str();
		}
	}
	if (exp.keyframes.empty()) return os.str();
	ref::State st = ref::State::fromSnapshot(*exp.keyframes.front().snapshot);  // the session's start keyframe
	std::uint64_t at = exp.keyframes.front().eventIndex;
	for (std::size_t i = 0; i < s.keyframeCount(); ++i) {
		const KeyframeInfo info = s.keyframe(i);
		if (info.eventIndex > exp.events.size()) {
			os << "keyframe " << i << " lies beyond the events of the session; ";
			return os.str();
		}
		while (at < info.eventIndex) st.apply(exp.events[static_cast<std::size_t>(at++)]);
		const auto snap = s.loadKeyframe(i);
		if (!snap) {
			os << "keyframe " << i << " cannot be loaded; ";
			return os.str();
		}
		const std::string d = rp::stateDiff(ref::State::fromSnapshot(**snap), st);
		if (!d.empty()) {
			os << "keyframe " << i << " (event " << info.eventIndex << ") is not the level after the events before it: " << d;
			return os.str();
		}
	}
	return os.str();
}

// A head that lists keyframes beyond its own end (a session cut after `events` events whose keyframe list is still the whole one).
class CappedHead final : public ISessionData {
public:
	CappedHead(std::shared_ptr<ISessionData> whole, std::uint64_t events) : whole_(std::move(whole)), events_(events) {}
	SessionHeader header() const override { return whole_->header(); }
	std::uint64_t eventCount() const override { return (std::min)(events_, whole_->eventCount()); }
	TimeMs duration() const override { return whole_->duration(); }
	bool complete() const override { return false; }
	Result<void> readEvents(std::uint64_t first, std::uint64_t count, std::vector<Event>& out) override {
		const std::uint64_t end = rangeEnd(first, count, eventCount());
		return whole_->readEvents(first, end - first, out);
	}
	std::size_t keyframeCount() const override { return whole_->keyframeCount(); }
	KeyframeInfo keyframe(std::size_t i) const override { return whole_->keyframe(i); }
	Result<std::shared_ptr<const Snapshot>> loadKeyframe(std::size_t i) override { return whole_->loadKeyframe(i); }

private:
	std::shared_ptr<ISessionData> whole_;
	std::uint64_t events_;
};

} // namespace

// ---------------------------------------------------------------------------------------------
// the hub on its own
// ---------------------------------------------------------------------------------------------

TEST(a_hub_ignores_everything_until_it_is_attached_and_knows_a_session) {
	const sim::Script sc = rp::scriptOf(31, 1, 30, 10);
	auto hub = std::make_shared<LiveHub>();
	std::uint32_t ord = 0;
	feed(hub, sc, 0, sc.steps.size(), ord);  // never attached
	auto live = hub->session();
	LiveHub::Status st = hub->status();
	CHECK(!st.attached);
	CHECK(!st.sessionKnown);
	CHECK(!st.ended);
	CHECK_EQ(st.eventCount, 0);
	CHECK_EQ(live->eventCount(), 0);
	CHECK_EQ(live->keyframeCount(), 0);
	CHECK(!live->complete());

	hub->onAttach({});  // attached, but nothing is being recorded: a session that was not announced is not taken in
	for (const sim::Step& s : sc.steps) {
		if (s.isKeyframe) hub->onKeyframe(s.t, s.reason, snapOf(s));
		else hub->onEvent(s.event);
	}
	st = hub->status();
	CHECK(st.attached);
	CHECK(!st.sessionKnown);
	CHECK_EQ(st.eventCount, 0);
	CHECK_EQ(live->keyframeCount(), 0);

	hub->onSession(4);  // now it is announced
	hub->onEvent(sc.steps[0].event);
	st = hub->status();
	CHECK(st.sessionKnown);
	CHECK_EQ(st.ordinal, 4);
	CHECK_EQ(st.eventCount, 1);
	CHECK_EQ(live->header().ordinal, 4);
}

TEST(a_hub_attached_before_a_session_holds_all_of_it) {
	for (std::uint64_t seed = 1; seed <= 6; ++seed) {
		const sim::Script sc = rp::scriptOf(seed, 1, 60, 8 + static_cast<std::uint32_t>(seed), seed % 2 == 0, seed % 3 == 0);
		const auto expect = rp::sessionsOf(sc);
		Tee tee(sc);
		auto hub = tee.attach();  // nothing is being recorded yet
		CHECK(hub->status().attached);
		CHECK(!hub->status().sessionKnown);
		tee.playUnit();  // the session begins
		LiveHub::Status st = hub->status();
		CHECK(st.sessionKnown);
		CHECK_EQ(st.ordinal, 0);
		CHECK_EQ(st.baseEvents, 0);
		CHECK_EQ(st.eventCount, 1);
		CHECK(!st.ended);
		tee.playTo(tee.units());
		st = hub->status();
		CHECK(st.ended);
		CHECK(!st.failed);
		CHECK(!st.restarted);
		CHECK(!st.overflowed);
		CHECK_EQ(st.baseEvents, 0);
		CHECK_EQ(st.eventCount, expect[0].events.size());
		auto live = hub->session();
		CHECK(live->complete());
		CHECK_EQ(live->header().ordinal, 0);
		const auto& start = std::get<SessionStart>(expect[0].events[0].payload);
		CHECK_EQ(live->header().wallStartUnixMs, start.wallClockUnixMs);
		CHECK_EQ(live->header().recordingFlags, start.recordingFlags);
		CHECK_EQ(live->duration(), rp::Oracle(sc).total());
		const auto all = readAll(*live);
		REQUIRE_EQ(all.size(), expect[0].events.size());
		for (std::size_t i = 0; i < all.size(); ++i) CHECK(exactlyEqual(all[i], expect[0].events[i]));
		REQUIRE_EQ(live->keyframeCount(), expect[0].keyframes.size());
		for (std::size_t i = 0; i < live->keyframeCount(); ++i) {
			const KeyframeInfo k = live->keyframe(i);
			CHECK_EQ(k.t, expect[0].keyframes[i].t);
			CHECK_EQ(k.eventIndex, expect[0].keyframes[i].eventIndex);
			CHECK(k.reasonKnown);
			CHECK(k.reason == expect[0].keyframes[i].reason);
			auto snap = live->loadKeyframe(i);
			REQUIRE_OK(snap);
			CHECK_EQ(rp::stateDiff(State::fromSnapshot(**snap), ref::State::fromSnapshot(*expect[0].keyframes[i].snapshot)), "");
		}
		CHECK(!live->loadKeyframe(live->keyframeCount()));
	}
}

TEST(a_hub_attached_in_the_middle_holds_the_state_at_that_point_and_what_follows) {
	const sim::Script sc = rp::scriptOf(32, 1, 70, 12, true, true);
	const auto expect = rp::sessionsOf(sc);
	const std::size_t units = Tee(sc).units();
	for (std::size_t a = 0; a <= units; ++a) {
		Tee tee(sc);
		tee.playTo(a);
		const std::size_t stepsAtAttach = tee.stepsPlayed();
		const bool open = tee.sessionOpen();
		const std::uint64_t base = tee.sessionEvents();
		const std::uint64_t t0 = tee.lastT();
		auto hub = tee.attach();
		LiveHub::Status st = hub->status();
		CHECK(st.attached);
		CHECK_EQ(st.sessionKnown, open);
		if (open) {
			CHECK_EQ(st.ordinal, 0);
			CHECK_EQ(st.baseEvents, base);
			CHECK_EQ(st.eventCount, base);
			CHECK_EQ(st.duration, t0);
		}
		tee.playTo(units);
		st = hub->status();
		const bool knows = open || a == 0;  // idle before the session (it will be announced) or after its end (never)
		CHECK_EQ(st.sessionKnown, knows);
		if (!knows) {
			CHECK_EQ(st.eventCount, 0);
			CHECK_EQ(hub->session()->keyframeCount(), 0);
			continue;
		}
		const std::uint64_t from = open ? base : 0;
		CHECK_EQ(st.baseEvents, from);
		CHECK_EQ(st.eventCount, expect[0].events.size());
		CHECK(st.ended);
		auto live = hub->session();
		CHECK(live->complete());
		// the events from the attach on, exactly; the ones before it are the file's
		const auto got = readAll(*live, from);
		REQUIRE_EQ(got.size(), expect[0].events.size() - from);
		for (std::size_t i = 0; i < got.size(); ++i) CHECK(exactlyEqual(got[i], expect[0].events[from + i]));
		std::vector<Event> none;
		if (from > 0) CHECK(!live->readEvents(from - 1, 1, none));
		// the keyframes: the one the attach made (the level as it was), then the script's, in order
		struct Want { TimeMs t; std::uint64_t index; KeyframeReason reason; ref::State state; };
		std::vector<Want> want;
		if (open) want.push_back({t0, base, KeyframeReason::Manual, rp::Oracle(sc, stepsAtAttach).stateAt(UINT64_MAX)});
		std::uint64_t idx = from;
		for (std::size_t i = stepsAtAttach; i < sc.steps.size(); ++i) {
			const sim::Step& s = sc.steps[i];
			if (!s.isKeyframe) {
				++idx;
				continue;
			}
			want.push_back({s.t, idx, s.reason, ref::State::fromSnapshot(s.snapshot)});
		}
		REQUIRE_EQ(live->keyframeCount(), want.size());
		for (std::size_t i = 0; i < want.size(); ++i) {
			const KeyframeInfo k = live->keyframe(i);
			CHECK_EQ(k.t, want[i].t);
			CHECK_EQ(k.eventIndex, want[i].index);
			CHECK(k.reasonKnown);
			CHECK(k.reason == want[i].reason);
			auto snap = live->loadKeyframe(i);
			REQUIRE_OK(snap);
			CHECK_EQ(rp::stateDiff(State::fromSnapshot(**snap), want[i].state), "");
		}
		CHECK_EQ(live->duration(), rp::Oracle(sc).total());
	}
}

TEST(a_second_session_while_attached_finishes_the_hub) {
	const sim::Script sc = rp::scriptOf(33, 3, 40, 10);
	const auto expect = rp::sessionsOf(sc);
	Tee tee(sc);
	// attach in the middle of the first session
	std::size_t a = 0;
	while (tee.played() < tee.units() && tee.sessionEvents() < 15) tee.playUnit(), ++a;
	REQUIRE(tee.sessionOpen());
	auto hub = tee.attach();
	tee.playTo(tee.units());
	const LiveHub::Status st = hub->status();
	CHECK(st.restarted);
	CHECK(st.ended);
	CHECK(!st.failed);
	CHECK_EQ(st.ordinal, 0);
	CHECK_EQ(st.eventCount, expect[0].events.size());  // nothing of the second session was taken in
	auto live = hub->session();
	CHECK(live->complete());                            // the first session did end before the second began
	const auto got = readAll(*live, st.baseEvents);
	REQUIRE_EQ(got.size(), expect[0].events.size() - st.baseEvents);
	for (std::size_t i = 0; i < got.size(); ++i) CHECK(exactlyEqual(got[i], expect[0].events[st.baseEvents + i]));
}

TEST(a_hub_is_finished_when_the_recording_fails_or_when_it_is_let_go) {
	const sim::Script sc = rp::scriptOf(34, 1, 50, 10);
	{  // the recording failed
		Tee tee(sc);
		tee.playTo(10);
		auto hub = tee.attach();
		tee.playTo(20);
		const std::uint64_t had = hub->status().eventCount;
		hub->onEnd(true);
		LiveHub::Status st = hub->status();
		CHECK(st.ended);
		CHECK(st.failed);
		tee.playTo(tee.units());
		CHECK_EQ(hub->status().eventCount, had);  // nothing is taken in any more
		CHECK(!hub->session()->complete());      // the session did not end: it stopped
	}
	{  // the viewer was detached
		Tee tee(sc);
		tee.playTo(10);
		auto hub = tee.attach();
		tee.playTo(20);
		const std::uint64_t had = hub->status().eventCount;
		tee.detach();
		LiveHub::Status st = hub->status();
		CHECK(st.ended);
		CHECK(!st.failed);
		tee.playTo(tee.units());
		CHECK_EQ(hub->status().eventCount, had);
	}
	{  // replaced by another viewer: the old one is told, the new one is fed
		Tee tee(sc);
		tee.playTo(10);
		auto first = tee.attach();
		tee.playTo(20);
		auto second = tee.attach();
		CHECK(first->status().ended);
		CHECK(!second->status().ended);
		tee.playTo(tee.units());
		CHECK(second->status().ended);
		CHECK(second->session()->complete());
		CHECK(first->status().eventCount < second->status().eventCount);
	}
}

TEST(a_hub_stops_at_its_memory_bound_and_says_so) {
	const sim::Script sc = rp::scriptOf(35, 1, 120, 15, false, true);
	const auto expect = rp::sessionsOf(sc);
	std::uint64_t whole = 0;
	{
		Tee tee(sc);
		auto hub = tee.attach();
		tee.playTo(tee.units());
		whole = hub->status().approxBytes;
		CHECK(!hub->status().overflowed);
		CHECK_EQ(hub->status().eventCount, expect[0].events.size());
		CHECK(whole > 1000);
	}
	for (const std::uint64_t bound : {std::uint64_t{50}, whole / 10, whole / 3, whole / 2, whole - 1, whole, whole * 2}) {
		Tee tee(sc);
		auto hub = tee.attach(bound);
		tee.playTo(tee.units());
		const LiveHub::Status st = hub->status();
		CHECK(st.approxBytes <= bound);  // what it keeps never goes beyond the bound
		CHECK_EQ(st.overflowed, bound < whole);
		auto live = hub->session();
		// what it kept is the start of the recording, nothing else
		const auto got = readAll(*live);
		REQUIRE(got.size() <= expect[0].events.size());
		for (std::size_t i = 0; i < got.size(); ++i) CHECK(exactlyEqual(got[i], expect[0].events[i]));
		REQUIRE(live->keyframeCount() <= expect[0].keyframes.size());
		for (std::size_t i = 0; i < live->keyframeCount(); ++i) CHECK_EQ(live->keyframe(i).eventIndex, expect[0].keyframes[i].eventIndex);
		if (!st.overflowed) {
			CHECK_EQ(got.size(), expect[0].events.size());
			CHECK(live->complete());
		} else {
			CHECK(got.size() < expect[0].events.size());
		}
		// and it stays put: later calls change nothing
		if (st.overflowed) {
			const std::uint64_t n = st.eventCount;
			hub->onEvent(expect[0].events.back());
			hub->onKeyframe(0, KeyframeReason::Manual, snapOf(sc.steps[1]));
			CHECK_EQ(hub->status().eventCount, n);
			CHECK_EQ(hub->status().approxBytes, st.approxBytes);
		}
	}
}

TEST(attaching_a_hub_again_starts_it_afresh) {
	const sim::Script sc = rp::scriptOf(36, 1, 50, 10);
	Tee tee(sc);
	tee.playTo(12);
	auto hub = tee.attach(400);  // so small that it overflows
	tee.playTo(30);
	REQUIRE(hub->status().overflowed);
	const std::size_t at = tee.played();
	tee.attachHub(hub);  // the same hub, attached again (the previous feed is ended first, the attach clears that)
	const LiveHub::Status st = hub->status();
	CHECK(st.attached);
	CHECK(st.sessionKnown);
	CHECK(!st.ended);
	CHECK(!st.overflowed);
	CHECK(!st.restarted);
	CHECK_EQ(st.baseEvents, tee.sessionEvents());
	CHECK_EQ(st.eventCount, tee.sessionEvents());
	CHECK_EQ(hub->session()->keyframeCount(), 1);  // the level as it is now
	(void)at;
}

TEST(a_range_of_everything_does_not_wrap_around) {
	const sim::Script sc = rp::scriptOf(37, 2, 40, 10);
	const auto expect = rp::sessionsOf(sc);
	rp::Recorded rec = rp::record(sc);
	auto sessions = openFileSessions(rec.reader);
	REQUIRE_OK(sessions);
	for (std::size_t s = 0; s < 2; ++s) {
		for (const std::uint64_t first : {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{7}, std::uint64_t{39}}) {
			const auto got = readAll(*(*sessions)[s], first);
			REQUIRE_EQ(got.size(), expect[s].events.size() - first);
			for (std::size_t i = 0; i < got.size(); ++i) CHECK(exactlyEqual(got[i], expect[s].events[first + i]));
		}
		std::vector<Event> none;
		CHECK_OK((*sessions)[s]->readEvents(expect[s].events.size(), UINT64_MAX, none));
		CHECK_OK((*sessions)[s]->readEvents(UINT64_MAX, UINT64_MAX, none));
		CHECK(none.empty());
	}
	// and the same for the live and the joined kinds
	Tee tee(sc);
	tee.playTo(15);
	auto hub = tee.attach();
	tee.playTo(tee.units());
	auto live = hub->session();
	const std::uint64_t base = hub->status().baseEvents;
	for (const std::uint64_t first : {base, base + 1, base + 5}) {
		const auto got = readAll(*live, first);
		REQUIRE_EQ(got.size(), expect[0].events.size() - first);
	}
	std::vector<Event> none;
	CHECK_OK(live->readEvents(UINT64_MAX, UINT64_MAX, none));
	CHECK(none.empty());
}

// ---------------------------------------------------------------------------------------------
// joining the file and the hub
// ---------------------------------------------------------------------------------------------

TEST(without_a_hub_or_before_one_knows_a_session_only_the_file_is_opened) {
	const sim::Script sc = rp::scriptOf(51, 2, 40, 10);
	Tee tee(sc);
	tee.playTo(tee.units() / 2);
	tee.flush();
	auto reader = tee.reader();
	const std::size_t fileSessions = openFileSessions(reader)->size();

	const auto none = openWithLive(reader, nullptr);
	REQUIRE_OK(none);
	CHECK(!none->live);
	CHECK_EQ(none->sessions.size(), fileSessions);

	auto never = std::make_shared<LiveHub>();  // nobody attached it
	const auto a = openWithLive(reader, never);
	REQUIRE_OK(a);
	CHECK(!a->live);
	CHECK(!a->status.attached);
	CHECK_EQ(a->sessions.size(), fileSessions);

	Tee idle(sc);
	idle.playTo(idle.units());  // the recording is over: a hub attached now has no session to follow
	idle.close();
	auto late = idle.attach();
	const auto b = openWithLive(idle.reader(), late);
	REQUIRE_OK(b);
	CHECK(!b->live);
	CHECK(b->status.attached);
	CHECK(!b->status.sessionKnown);
	CHECK_EQ(b->sessions.size(), 2);

	CHECK(!openWithLive(nullptr, never));
}

TEST(a_file_read_before_the_attach_cannot_be_joined) {
	const sim::Script sc = rp::scriptOf(52, 1, 60, 12);
	Tee tee(sc);
	tee.playTo(8);
	tee.flush();
	auto early = tee.reader();  // the file as it was
	tee.playTo(14);
	auto hub = tee.attach();  // the attach flushes: the file moved on
	REQUIRE(hub->status().baseEvents > openFileSessions(early)->at(0)->eventCount());
	const auto bad = openWithLive(early, hub);
	REQUIRE(!bad);
	CHECK(bad.error().code == ErrorCode::InvalidState);
	const auto good = openWithLive(tee.reader(), hub);
	REQUIRE_OK(good);
	CHECK(good->live);
}

TEST(a_hub_that_is_further_on_than_the_file_cannot_be_joined) {
	const sim::Script sc = rp::scriptOf(53, 3, 30, 10);
	Tee tee(sc);
	const auto playUntil = [&](std::uint32_t session, std::uint64_t events) {
		while (!(tee.sessionOpen() && tee.sessionOrdinal() == session && tee.sessionEvents() >= events)) {
			REQUIRE(tee.played() < tee.units());
			tee.playUnit();
		}
	};
	playUntil(0, 20);
	tee.flush();
	auto early = tee.reader();  // the first session only
	REQUIRE_EQ(openFileSessions(early)->size(), 1);
	playUntil(1, 6);
	auto hub = tee.attach();  // the second session, with events in the file that the file read earlier does not have
	REQUIRE_EQ(hub->status().ordinal, 1);
	REQUIRE(hub->status().baseEvents > 0);
	const auto bad = openWithLive(early, hub);
	REQUIRE(!bad);
	CHECK(bad.error().code == ErrorCode::InvalidState);
	playUntil(2, 3);
	auto hub2 = tee.attach();  // two sessions further on
	const auto bad2 = openWithLive(early, hub2);
	REQUIRE(!bad2);
	CHECK(bad2.error().code == ErrorCode::InvalidState);
	CHECK_OK(openWithLive(tee.reader(), hub2));  // a file read after the attach is fine
}

TEST(a_session_the_file_does_not_hold_yet_comes_wholly_from_the_hub) {
	const sim::Script sc = rp::scriptOf(54, 3, 40, 10, true);
	Tee tee(sc);
	// play the first session to its end
	while (tee.played() < tee.units() && (tee.played() == 0 || tee.sessionOpen())) tee.playUnit();
	REQUIRE(!tee.sessionOpen());
	tee.flush();
	auto early = tee.reader();  // holds session 0 only
	REQUIRE_EQ(openFileSessions(early)->size(), 1);
	auto hub = tee.attach();  // idle: the next session will be announced
	tee.playUnit();           // the second session begins; the file read earlier does not know it
	tee.playUnit();
	tee.playUnit();
	REQUIRE(hub->status().sessionKnown);
	CHECK_EQ(hub->status().ordinal, 1);
	CHECK_EQ(hub->status().baseEvents, 0);
	auto opened = openWithLive(early, hub);
	REQUIRE_OK(opened);
	CHECK(opened->live);
	REQUIRE_EQ(opened->sessions.size(), 2);
	auto e = ReplayEngine::create(std::move(opened->sessions));
	REQUIRE_OK(e);
	Rng rng(5);
	CHECK_EQ(lv::checkAgainstOracle(**e, sc, tee.stepsPlayed(), rng, 40), "");
	// and it grows
	while (tee.played() < tee.units()) {
		tee.playUnit();
		if (!hub->status().ended) {
			REQUIRE_OK((*e)->refresh(true));
			CHECK_EQ(lv::checkAgainstOracle(**e, sc, tee.stepsPlayed(), rng, 10), "");
		}
		if (hub->status().restarted) break;
	}
}

TEST(a_finished_live_session_opens_as_a_session_that_ended) {
	const sim::Script sc = rp::scriptOf(55, 2, 40, 10);
	Tee tee(sc);
	tee.playTo(12);
	REQUIRE(tee.sessionOpen());
	auto hub = tee.attach();
	while (tee.sessionOpen()) tee.playUnit();  // the first session ends; the second has not begun
	REQUIRE(hub->status().ended);
	REQUIRE(!hub->status().restarted);
	tee.flush();
	auto opened = openWithLive(tee.reader(), hub);
	REQUIRE_OK(opened);
	CHECK(!opened->live);
	CHECK(opened->status.ended);
	REQUIRE_EQ(opened->sessions.size(), 1);
	CHECK(opened->sessions[0]->complete());
	auto e = ReplayEngine::create(std::move(opened->sessions));
	REQUIRE_OK(e);
	Rng rng(6);
	CHECK_EQ(lv::checkAgainstOracle(**e, sc, tee.stepsPlayed(), rng, 40), "");
	CHECK((*e)->timeline().sessions.at(0).complete);
}

TEST(a_hub_that_saw_another_session_begin_says_so_and_still_opens) {
	const sim::Script sc = rp::scriptOf(56, 3, 30, 10);
	Tee tee(sc);
	tee.playTo(10);
	REQUIRE(tee.sessionOpen());
	auto hub = tee.attach();
	while (tee.played() < tee.units() && !hub->status().restarted) tee.playUnit();  // up to the start of the second session
	REQUIRE(hub->status().restarted);
	tee.playUnit();  // a little of the second session
	tee.flush();
	auto opened = openWithLive(tee.reader(), hub);
	REQUIRE_OK(opened);
	CHECK(opened->status.restarted);
	CHECK(!opened->live);
	CHECK(opened->attachAgain);  // the viewer is to attach again
	auto e = ReplayEngine::create(std::move(opened->sessions));
	REQUIRE_OK(e);
	Rng rng(7);
	CHECK_EQ(lv::checkAgainstOracle(**e, sc, tee.stepsPlayed(), rng, 40), "");
}

// ---------------------------------------------------------------------------------------------
// the engine on live data
// ---------------------------------------------------------------------------------------------

TEST(the_engine_waits_for_the_start_keyframe_of_a_live_session) {
	const sim::Script sc = rp::scriptOf(61, 1, 30, 10);
	auto hub = std::make_shared<LiveHub>();
	hub->onAttach({});
	hub->onSession(0);
	hub->onEvent(sc.steps[0].event);  // SessionStart; its keyframe is on its way
	auto made = ReplayEngine::create({hub->session()});
	REQUIRE_OK(made);
	ReplayEngine& e = **made;
	e.clock().setSpeed(4);
	e.clock().play();
	for (int i = 0; i < 20; ++i) REQUIRE_OK(e.tick(50));
	CHECK(e.state().objects.empty());
	CHECK_EQ(e.stats().eventsApplied, 0);  // it did not go past the start event without the keyframe that gives the level
	REQUIRE(sc.steps[1].isKeyframe);
	hub->onKeyframe(sc.steps[1].t, sc.steps[1].reason, snapOf(sc.steps[1]));
	// then everything else
	std::uint32_t ord = 1;
	feed(hub, sc, 2, sc.steps.size(), ord);
	REQUIRE_OK(e.refresh(true));
	Rng rng(8);
	CHECK_EQ(lv::checkAgainstOracle(e, sc, sc.steps.size(), rng, 60), "");
}

TEST(a_viewer_that_joins_at_any_point_sees_what_a_full_replay_shows) {
	struct Case {
		std::uint64_t seed;
		std::uint32_t sessions, events, keyframeEvery;
		bool external, cosmetic;
		std::size_t chunk, stride;
		std::vector<std::size_t> gaps;  // units played between the attach and the opening of the file
	};
	const Case cases[] = {
		{71, 2, 20, 6, true, false, 4096, 1, {0, 1, 4}},   // every point of a small recording
		{72, 3, 16, 5, false, true, 5, 1, {0, 2}},         // ... with chunks of five events
		{73, 2, 70, 16, true, true, 64, 7, {0, 1, 4}},
		{74, 3, 120, 25, false, false, 4096, 29, {0, 3}},  // some points of a longer one
		{75, 2, 90, 1000, false, true, 4096, 13, {0, 1}},  // keyframes only at the start and the end
	};
	Rng rng(9);
	std::uint64_t combos = 0;
	for (const Case& c : cases) {
		const sim::Script sc = rp::scriptOf(c.seed, c.sessions, c.events, c.keyframeEvery, c.external, c.cosmetic);
		WriterOptions wo;
		wo.maxEventsPerChunk = c.chunk;
		const std::size_t units = Tee(sc, wo).units();
		for (std::size_t a = 0; a <= units; a += c.stride * rp::thin()) {
			for (const std::size_t gap : c.gaps) {
				Tee tee(sc, wo);
				tee.playTo(a);
				Viewer vw(tee);
				vw.hub = tee.attach();
				tee.playTo((std::min)(a + gap, units));
				vw.open();
				++combos;
				REQUIRE_EQ(lv::checkAgainstOracle(*vw.engine, sc, tee.stepsPlayed(), rng, 3), "");
				while (tee.played() < units) {
					tee.playUnit();
					vw.follow();
					if ((tee.played() + a) % 7 == 0) REQUIRE_EQ(lv::checkAgainstOracle(*vw.engine, sc, tee.stepsPlayed(), rng, 3), "");
				}
				vw.follow();
				REQUIRE_EQ(lv::checkAgainstOracle(*vw.engine, sc, tee.stepsPlayed(), rng, 30), "");
				// the same recording opened from the finished file: the same timeline
				tee.close();
				auto fresh = ReplayEngine::createFromFile(tee.reader());
				REQUIRE_OK(fresh);
				CHECK_EQ(lv::timelineDiff(vw.engine->timeline(), (*fresh)->timeline()), "");
			}
		}
	}
	CHECK(combos > 100 / rp::thin());
}

TEST(a_viewer_follows_a_recording_that_stops_without_ending_to_the_same_place_as_the_file) {
	const sim::Script base = rp::scriptOf(81, 2, 50, 12, true, true);
	Rng rng(10);
	for (const std::size_t cut : {std::size_t{5}, std::size_t{9}, std::size_t{23}}) {
		const sim::Script sc = rp::truncated(base, base.steps.size() - cut);
		Tee tee(sc);
		Viewer vw(tee);
		tee.playTo(tee.units() / 3);
		vw.start();
		while (tee.played() < tee.units()) {
			tee.playUnit();
			vw.follow();
		}
		vw.follow();
		REQUIRE_EQ(lv::checkAgainstOracle(*vw.engine, sc, tee.stepsPlayed(), rng, 40), "");
		CHECK(!vw.engine->timeline().sessions.back().complete);
		tee.flush();  // a crash leaves the file the way it is: everything flushed, no index
		auto fresh = ReplayEngine::createFromFile(tee.reader());
		REQUIRE_OK(fresh);
		CHECK_EQ(lv::timelineDiff(vw.engine->timeline(), (*fresh)->timeline()), "");
	}
}

TEST(a_viewer_whose_hub_overflows_attaches_again_and_still_sees_everything) {
	const sim::Script sc = rp::scriptOf(82, 2, 100, 20, false, true);
	std::uint64_t whole = 0;
	{
		Tee tee(sc);
		auto hub = tee.attach();
		tee.playTo(tee.units());
		whole = hub->status().approxBytes;
	}
	Rng rng(11);
	std::uint64_t again = 0;
	for (const std::uint64_t bound : {whole, whole / 2, whole / 4, whole / 12}) {
		Tee tee(sc);
		Viewer vw(tee, {}, bound);
		vw.start();
		while (tee.played() < tee.units()) {
			tee.playUnit();
			vw.follow();
			if (tee.played() % 9 == 0) REQUIRE_EQ(lv::checkAgainstOracle(*vw.engine, sc, tee.stepsPlayed(), rng, 6), "");
		}
		vw.follow();
		REQUIRE_EQ(lv::checkAgainstOracle(*vw.engine, sc, tee.stepsPlayed(), rng, 40), "");
		if (bound < whole) CHECK(vw.reattaches >= 1);
		again += vw.reattaches;
	}
	CHECK(again >= 4);
}

TEST(playing_along_with_a_growing_recording_shows_the_states_of_a_full_replay) {
	const sim::Script sc = rp::scriptOf(83, 3, 60, 15, true, true);
	Rng rng(12);
	for (const std::size_t startAt : {std::size_t{0}, std::size_t{20}, std::size_t{70}}) {
		Tee tee(sc);
		Viewer vw(tee);
		tee.playTo(startAt);
		vw.start();
		vw.engine->clock().setSpeed(8);
		vw.engine->clock().play();
		std::uint64_t checks = 0;
		while (tee.played() < tee.units()) {
			tee.playUnit();
			ReplayEngine* before = vw.engine.get();
			vw.follow();
			if (vw.engine.get() != before) vw.engine->clock().setSpeed(8);  // attached again: a new engine starts at the beginning
			if (!vw.engine->clock().playing() && !vw.engine->clock().atEnd()) vw.engine->clock().play();
			const rp::Oracle o(sc, tee.stepsPlayed());
			for (int f = 0; f < 12; ++f) {
				REQUIRE_OK(vw.engine->tick(20));
				if (f % 4 == 3) {
					const std::uint64_t rt = vw.engine->position().recording;
					CHECK_EQ(rp::stateDiff(vw.engine->state(), o.stateAt(rt)), "");
					++checks;
				}
			}
		}
		CHECK(checks > 20);
	}
}

TEST(the_change_feed_stays_consistent_while_a_live_recording_grows) {
	const sim::Script sc = rp::scriptOf(84, 3, 50, 12, true);
	Tee tee(sc);
	Viewer vw(tee);
	tee.playTo(6);
	vw.start();
	rp::Mirror mirror;
	const ReplayEngine* seen = nullptr;
	std::uint64_t deltas = 0;
	while (tee.played() < tee.units()) {
		tee.playUnit();
		vw.follow();
		REQUIRE_OK(vw.engine->seekRecording(vw.engine->timeline().total()));
		const ChangeSet cs = vw.engine->takeChanges();
		if (vw.engine.get() != seen) {  // a new engine: the viewer starts from its state
			seen = vw.engine.get();
			mirror = rp::Mirror{};
			CHECK_EQ(mirror.apply([&] { ChangeSet r; r.rebuild = true; return r; }(), vw.engine->state()), "");
			continue;
		}
		CHECK_EQ(mirror.apply(cs, vw.engine->state()), "");
		deltas += mirror.deltas;
		mirror.deltas = 0;
	}
	CHECK(deltas > 20);
}

// ---------------------------------------------------------------------------------------------
// joining the flushed start of a session to its live continuation
// ---------------------------------------------------------------------------------------------

TEST(a_joined_session_offers_every_keyframe_in_order_and_each_is_the_level_after_its_events) {
	const sim::Script sc = rp::scriptOf(85, 2, 90, 11, true, true);
	const std::size_t units = Tee(sc).units();
	std::uint64_t checked = 0, refreshes = 0, grew = 0;
	for (std::size_t a = 0; a < units; a += 7 * rp::thin()) {
		for (const std::size_t gap : {std::size_t{0}, std::size_t{9}}) {
			Tee tee(sc);
			tee.playTo(a);
			auto hub = tee.attach();
			tee.playTo((std::min)(a + gap, units));
			auto opened = openWithLive(tee.reader(), hub);
			REQUIRE_OK(opened);
			if (!opened->live) continue;  // between two sessions: nothing is being recorded
			ISessionData& s = *opened->sessions.back();
			const std::uint32_t ordinal = opened->status.ordinal;
			s.refresh();
			std::size_t keyframesChecked = SIZE_MAX;
			for (;;) {
				// the whole check loads every keyframe: when the list changed (and now and then, and at the end)
				if (s.keyframeCount() != keyframesChecked || tee.played() % 4 == 0 || tee.played() >= units) {
					const auto exp = rp::sessionsOf(sc, tee.stepsPlayed());
					REQUIRE(ordinal < exp.size());
					CHECK_EQ(keyframeDiff(s, exp[ordinal]), "");
					keyframesChecked = s.keyframeCount();
					++checked;
				}
				if (tee.played() >= units) break;
				const std::uint64_t before = s.eventCount();
				tee.playUnit();
				const bool said = s.refresh();
				CHECK_EQ(said, s.eventCount() != before);  // refresh() says whether the session grew
				++refreshes;
				if (said) ++grew;
			}
		}
	}
	CHECK(checked > 100 / rp::thin());
	CHECK(refreshes > 100 / rp::thin());
	CHECK(grew > 50 / rp::thin());
}

TEST(a_joined_session_does_not_offer_the_keyframes_its_head_lists_beyond_its_own_end) {
	const sim::Script sc = rp::scriptOf(86, 1, 120, 10);
	Tee tee(sc);
	tee.playTo(40);
	auto hub = tee.attach();
	const std::uint64_t base = tee.sessionEvents();
	REQUIRE(base > 10);
	tee.playTo(tee.units());
	tee.close();
	auto whole = FileSession::open(tee.reader(), 0);  // the whole file: its keyframes reach far beyond the attach point
	REQUIRE_OK(whole);
	std::size_t beyond = 0;
	for (std::size_t i = 0; i < (*whole)->keyframeCount(); ++i)
		if ((*whole)->keyframe(i).eventIndex > base) ++beyond;
	REQUIRE(beyond > 3);
	JoinedSession joined(std::make_shared<CappedHead>(*whole, base), hub->session());
	CHECK_EQ(joined.eventCount(), (*whole)->eventCount());
	// the hub holds those keyframes: each is offered once, from the live part, and the list stays in order
	for (std::size_t i = 1; i < joined.keyframeCount(); ++i) {
		const KeyframeInfo a = joined.keyframe(i - 1);
		const KeyframeInfo b = joined.keyframe(i);
		CHECK(a.eventIndex <= b.eventIndex);
		CHECK(a.t <= b.t);
		if (b.eventIndex > base) CHECK(a.eventIndex != b.eventIndex || a.t != b.t);  // (a session's last Interval keyframe and its end keyframe share an event index, not a time)
	}
	CHECK_EQ(keyframeDiff(joined, rp::sessionsOf(sc, tee.stepsPlayed())[0]), "");
}
