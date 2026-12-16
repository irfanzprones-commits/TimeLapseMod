// Phase 4 tests: the shape of a recording over time (src/core/replay/timeline.*): sessions end to end, bookmarks, gaps, density.
#include "scaffold.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace ltl::replay;

namespace {

EventPayload edit() {
	ObjectsDeleted d;
	d.ids = {1};
	return d;
}

struct Feed {
	TimelineBuilder b;
	void session(std::uint32_t ordinal = 0) { b.beginSession(ordinal, 1'700'000'000'000 + ordinal, 0); }
	void at(TimeMs t, EventPayload p = edit()) { b.event(t, p); }
};

} // namespace

TEST(only_events_that_change_the_level_or_are_the_users_own_act_count_as_activity) {
	const std::vector<std::pair<EventPayload, bool>> cases = {
		{SessionStart{}, false},
		{SessionEnd{}, false},
		{RecordingPaused{}, false},
		{RecordingResumed{}, false},
		{Bookmark{"x"}, false},
		{UndoApplied{1}, false},
		{RedoApplied{1}, false},
		{UnknownEvent{}, false},
		{ObjectsCreated{}, true},
		{ObjectsDeleted{}, true},
		{ObjectsTransformed{}, true},
		{ObjectsPropertyChanged{}, true},
		{LevelSettingsChanged{}, true},
		{CameraMoved{}, true},
		{SelectionChanged{}, true},
		{CursorMoved{}, true},
		{MouseClick{}, true},
		{LayerChanged{}, true},
	};
	CHECK_EQ(cases.size(), std::variant_size_v<EventPayload>);  // a new event type has to be classified here too
	for (const auto& [payload, expected] : cases) CHECK_EQ(isActivity(payload), expected);
}

TEST(sessions_lie_end_to_end_and_last_until_their_last_time) {
	Feed f;
	f.session(0);
	f.at(0, SessionStart{});
	f.at(1000);
	f.b.keyframeTime(4000);  // a keyframe after the last event extends the session
	f.b.endSession(true, 0);
	f.session(1);
	f.at(0, SessionStart{});
	f.at(2500);
	f.b.endSession(false, 0);
	const Timeline tl = f.b.view();
	REQUIRE_EQ(tl.sessions.size(), 2);
	CHECK_EQ(tl.sessions[0].rtStart, 0);
	CHECK_EQ(tl.sessions[0].duration, 4000);
	CHECK_EQ(tl.sessions[0].rtEnd(), 4000);
	CHECK_EQ(tl.sessions[1].rtStart, 4000);
	CHECK_EQ(tl.sessions[1].duration, 2500);
	CHECK_EQ(tl.total(), 6500);
	CHECK(tl.sessions[0].complete);
	CHECK(!tl.sessions[1].complete);
	CHECK_EQ(tl.sessions[0].events, 2);
	CHECK_EQ(tl.sessions[1].events, 2);
}

TEST(a_session_end_event_marks_the_session_complete_and_keeps_its_reason) {
	Feed f;
	f.session(0);
	f.at(0, SessionStart{1'700'000'123'000, 420, 2091, "0.1", 7, 0});
	f.at(500, SessionEnd{1'700'000'200'000, SessionEndReason::GameClosed});
	f.b.endSession(true, 0);  // closing the builder must not erase the reason the event gave
	const Timeline tl = f.b.view();
	REQUIRE_EQ(tl.sessions.size(), 1);
	CHECK(tl.sessions[0].complete);
	CHECK_EQ(tl.sessions[0].endReason, static_cast<std::uint32_t>(SessionEndReason::GameClosed));
	CHECK_EQ(tl.sessions[0].wallStartUnixMs, 1'700'000'123'000);  // taken from the SessionStart event
	CHECK_EQ(tl.sessions[0].recordingFlags, 7);
}

TEST(a_quiet_stretch_of_half_a_second_or_more_is_a_gap) {
	Feed f;
	f.session();
	f.at(0, SessionStart{});
	f.at(100);
	f.at(599);   // 499 ms after the last edit: not a gap
	f.at(1099);  // exactly 500 ms: a gap
	f.at(1100);
	f.at(1700);  // 600 ms
	f.b.endSession(true, 0);
	const Timeline tl = f.b.view();
	// from the start of the session to the first edit: 100 ms, no gap
	const std::vector<Gap> expect = {{599, 1099}, {1100, 1700}};
	CHECK(tl.gaps == expect);
}

TEST(the_time_before_the_first_edit_and_after_the_last_one_are_gaps_when_long_enough) {
	Feed f;
	f.session();
	f.at(0, SessionStart{});
	f.at(4000);
	f.at(4200);
	f.b.keyframeTime(9000);
	f.b.endSession(true, 0);
	const Timeline tl = f.b.view();
	const std::vector<Gap> expect = {{0, 4000}, {4200, 9000}};
	CHECK(tl.gaps == expect);
}

TEST(markers_do_not_break_a_gap_but_bookmarks_are_listed) {
	Feed f;
	f.session();
	f.at(0, SessionStart{});
	f.at(100);
	f.at(1500, Bookmark{"here"});
	f.at(2500, RecordingPaused{});
	f.at(3000, UndoApplied{1});
	f.at(8000, RecordingResumed{});
	f.at(8100);
	f.b.endSession(true, 0);
	const Timeline tl = f.b.view();
	const std::vector<Gap> expect = {{100, 8100}};  // pause, undo and bookmark are not activity
	CHECK(tl.gaps == expect);
	REQUIRE_EQ(tl.bookmarks.size(), 1);
	CHECK_EQ(tl.bookmarks[0].rt, 1500);
	CHECK_EQ(tl.bookmarks[0].label, "here");
	CHECK_EQ(tl.bookmarks[0].session, 0);
	CHECK_EQ(tl.activityEvents, 2);
}

TEST(bookmarks_of_later_sessions_are_on_the_recording_timeline) {
	Feed f;
	f.session(0);
	f.at(0, SessionStart{});
	f.at(2000, Bookmark{"a"});
	f.b.endSession(true, 0);
	f.session(1);
	f.at(0, SessionStart{});
	f.at(700, Bookmark{"b"});
	f.b.endSession(true, 0);
	const Timeline tl = f.b.view();
	REQUIRE_EQ(tl.bookmarks.size(), 2);
	CHECK_EQ(tl.bookmarks[0].rt, 2000);
	CHECK_EQ(tl.bookmarks[1].rt, 2700);
	CHECK_EQ(tl.bookmarks[1].session, 1);
}

TEST(a_gap_never_crosses_a_session_boundary) {
	Feed f;
	f.session(0);
	f.at(0, SessionStart{});
	f.at(1000);
	f.b.keyframeTime(10000);
	f.b.endSession(true, 0);
	f.session(1);
	f.at(0, SessionStart{});
	f.at(9000);
	f.b.endSession(true, 0);
	const Timeline tl = f.b.view();
	// the quiet start of the first session, its quiet end, and the quiet start of the second one: the last two touch at the
	// boundary but they are two gaps, not one that spans it
	const std::vector<Gap> expect = {{0, 1000}, {1000, 10000}, {10000, 19000}};
	CHECK(tl.gaps == expect);
}

TEST(the_density_counts_activity_per_half_second_of_recording_time) {
	Feed f;
	f.session(0);
	f.at(0, SessionStart{});
	for (int i = 0; i < 5; ++i) f.at(100 + static_cast<TimeMs>(i));    // bin 0
	f.at(499);                                                          // bin 0
	f.at(500);                                                          // bin 1
	f.at(1750, Bookmark{"x"});                                          // not activity
	f.at(2600);                                                         // bin 5
	f.b.endSession(true, 0);
	f.session(1);
	f.at(0, SessionStart{});
	f.at(100);                                                          // rt 2700: bin 5 again
	f.b.endSession(true, 0);
	const Timeline tl = f.b.view();
	REQUIRE(tl.density.size() >= 6);
	CHECK_EQ(tl.density[0], 6);
	CHECK_EQ(tl.density[1], 1);
	CHECK_EQ(tl.density[2], 0);
	CHECK_EQ(tl.density[5], 2);
	std::uint64_t sum = 0;
	for (const auto d : tl.density) sum += d;
	CHECK_EQ(sum, tl.activityEvents);
	CHECK_EQ(tl.activityEvents, 9);
}

TEST(the_density_saturates_instead_of_wrapping) {
	Feed f;
	f.session();
	f.at(0, SessionStart{});
	for (int i = 0; i < 70000; ++i) f.at(10);
	f.b.endSession(true, 0);
	const Timeline tl = f.b.view();
	REQUIRE(!tl.density.empty());
	CHECK_EQ(tl.density[0], 65535);
	CHECK_EQ(tl.activityEvents, 70000);
}

TEST(the_open_session_of_a_live_recording_shows_its_quiet_tail_as_a_provisional_gap) {
	Feed f;
	f.session();
	f.at(0, SessionStart{});
	f.at(100);
	f.b.keyframeTime(500);
	CHECK(f.b.view().gaps.empty());  // 400 ms since the last edit: too short
	f.b.keyframeTime(5000);
	const Timeline open = f.b.view();
	const std::vector<Gap> expect = {{100, 5000}};
	CHECK(open.gaps == expect);
	CHECK(f.b.view().gaps == expect);  // asking again changes nothing
	// more activity closes it for good
	f.at(5100);
	const std::vector<Gap> expect2 = {{100, 5100}};
	CHECK(f.b.view().gaps == expect2);
	f.b.endSession(false, 0);
	CHECK(f.b.view().gaps == expect2);
	// a long quiet start is a provisional gap too
	Feed g;
	g.session();
	g.at(0, SessionStart{});
	g.b.keyframeTime(2000);
	const std::vector<Gap> expect3 = {{0, 2000}};
	CHECK(g.b.view().gaps == expect3);
}

TEST(feeding_events_one_by_one_and_looking_every_time_gives_the_same_timeline) {
	const sim::Script sc = rp::scriptOf(71, 3, 120, 30, true, true);
	const auto build = [&](bool lookEveryTime) {
		TimelineBuilder b;
		std::uint32_t ordinal = 0;
		bool open = false;
		for (const sim::Step& s : sc.steps) {
			if (s.isKeyframe) {
				b.keyframeTime(s.t);
			} else {
				if (std::holds_alternative<SessionStart>(s.event.payload)) {
					if (open) b.endSession(true, 0);
					b.beginSession(ordinal++, 0, 0);
					open = true;
				}
				b.event(s.event.t, s.event.payload);
			}
			if (lookEveryTime) (void)b.view();
		}
		b.endSession(true, 0);
		return b.view();
	};
	const Timeline a = build(false), b = build(true);
	CHECK_EQ(a.total(), b.total());
	CHECK(a.gaps == b.gaps);
	CHECK(a.density == b.density);
	CHECK(a.bookmarks == b.bookmarks);
	CHECK_EQ(a.activityEvents, b.activityEvents);
}

TEST(the_session_of_a_time_is_the_later_one_at_a_boundary) {
	Feed f;
	f.session(0);
	f.at(0, SessionStart{});
	f.at(1000);
	f.b.endSession(true, 0);
	f.session(1);
	f.at(0, SessionStart{});
	f.at(500);
	f.b.endSession(true, 0);
	f.session(2);
	f.at(0, SessionStart{});
	f.b.endSession(true, 0);  // lasts no time
	const Timeline tl = f.b.view();
	CHECK_EQ(tl.total(), 1500);
	CHECK_EQ(tl.sessionAt(0), 0);
	CHECK_EQ(tl.sessionAt(999), 0);
	CHECK_EQ(tl.sessionAt(1000), 1);
	CHECK_EQ(tl.sessionAt(1499), 1);
	CHECK_EQ(tl.sessionAt(1500), 2);  // the empty last session starts where the previous one ends
	CHECK_EQ(tl.sessionAt(99999), 2);
	CHECK_EQ(Timeline{}.sessionAt(5), 0);
}

TEST(a_session_that_was_never_ended_is_closed_by_the_next_one) {
	Feed f;
	f.session(0);
	f.at(0, SessionStart{});
	f.at(300);
	f.session(1);  // the first was never ended (a cut-off file)
	f.at(0, SessionStart{});
	f.b.endSession(true, 0);
	const Timeline tl = f.b.view();
	REQUIRE_EQ(tl.sessions.size(), 2);
	CHECK(!tl.sessions[0].complete);
	CHECK_EQ(tl.sessions[1].rtStart, 300);
}

TEST(events_outside_a_session_are_ignored) {
	TimelineBuilder b;
	b.event(5, edit());
	b.keyframeTime(5);
	b.endSession(true, 0);
	const Timeline tl = b.view();
	CHECK(tl.sessions.empty());
	CHECK_EQ(tl.total(), 0);
	CHECK_EQ(tl.activityEvents, 0);
}

// ---------------------------------------------------------------------------------------------
// the timeline of a real recording against the script that made it
// ---------------------------------------------------------------------------------------------

TEST(the_timeline_of_a_recording_matches_what_the_script_says) {
	for (std::uint64_t seed = 1; seed <= 20; ++seed) {
		rp::Recorded rec = rp::record(rp::scriptOf(seed, static_cast<std::uint32_t>(1 + seed % 4), 150, 30, seed % 2 == 0, seed % 3 == 0), {}, seed % 5 != 0);
		const rp::Oracle o(rec.script);
		auto e = rp::engineOf(rec);
		const Timeline& tl = e->timeline();
		CHECK_EQ(tl.total(), o.total());
		REQUIRE_EQ(tl.sessions.size(), o.sessionStarts().size());

		// expected, from the script alone: per session the activity times, the bookmarks, and the gaps between them
		std::vector<Gap> gaps;
		std::vector<Mark> marks;
		std::vector<std::uint16_t> density;
		std::uint64_t activity = 0;
		std::vector<std::uint64_t> eventsPer(o.sessionStarts().size(), 0);
		std::size_t session = 0;
		bool seenStart = false;
		std::vector<std::uint64_t> durations(o.sessionStarts().size(), 0);
		std::vector<std::vector<std::uint64_t>> times(o.sessionStarts().size());
		for (const auto& item : o.items()) {
			const sim::Step& s = *item.step;
			if (!s.isKeyframe && std::holds_alternative<SessionStart>(s.event.payload)) {
				if (seenStart) ++session;
				seenStart = true;
			}
			const std::uint64_t t = item.rt - o.sessionStarts()[session];
			durations[session] = (std::max)(durations[session], t);
			if (s.isKeyframe) continue;
			++eventsPer[session];
			if (const auto* bm = std::get_if<Bookmark>(&s.event.payload)) marks.push_back(Mark{item.rt, static_cast<std::uint32_t>(session), bm->label});
			if (isActivity(s.event.payload)) {
				times[session].push_back(t);
				++activity;
				const std::size_t bin = static_cast<std::size_t>(item.rt / kBinMs);
				if (density.size() <= bin) density.resize(bin + 1, 0);
				++density[bin];
			}
		}
		for (std::size_t i = 0; i < times.size(); ++i) {
			std::vector<std::uint64_t> pts = {0};
			pts.insert(pts.end(), times[i].begin(), times[i].end());
			pts.push_back(durations[i]);
			for (std::size_t k = 1; k < pts.size(); ++k)
				if (pts[k] >= pts[k - 1] + kMinGapMs) gaps.push_back(Gap{o.sessionStarts()[i] + pts[k - 1], o.sessionStarts()[i] + pts[k]});
			CHECK_EQ(tl.sessions[i].rtStart, o.sessionStarts()[i]);
			CHECK_EQ(tl.sessions[i].duration, durations[i]);
			CHECK_EQ(tl.sessions[i].events, eventsPer[i]);
			CHECK_EQ(tl.sessions[i].ordinal, i);
		}
		CHECK(tl.gaps == gaps);
		CHECK(tl.bookmarks == marks);
		CHECK(tl.density == density);
		CHECK_EQ(tl.activityEvents, activity);
	}
}
