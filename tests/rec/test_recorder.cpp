// Phase 2 tests: the recorder (hook scopes, registry, flush / defer / watch, idle, pause, resync) driven
// by the fake editor through the same nested hook scopes the GD glue opens, writing through the real
// pipeline and the real .gdtl writer into memory, then replayed with the real reader.
//
// The Phase 2 "done when" is checked by checkReplayMatchesEditor(): the recording replays to exactly the
// editor's final object list (bit-exact floats through the canonical save string) and level header, and
// every keyframe plus the events after it leads to the same state.
#include "fake_editor.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace fake;

namespace {

rec::RecorderConfig quietConfig() {
	rec::RecorderConfig rc;
	return rc;
}

ObjectRecord randomObject(Rng& r) {
	ObjectRecord o = makeObject(static_cast<std::uint32_t>(1 + r.below(60)), 15.0f + 30.0f * static_cast<float>(r.below(800)),
		15.0f + 30.0f * static_cast<float>(r.below(60)));
	if (r.chance(0.3)) o.rotation = static_cast<float>(r.range(-180, 180)) + static_cast<float>(r.below(1000)) / 1000.0f;
	if (r.chance(0.2)) o.scaleX = 0.5f + static_cast<float>(r.below(300)) / 100.0f;
	if (r.chance(0.2)) o.zOrder = r.range(-5, 5);
	if (r.chance(0.1)) o.flags = obj_flag::kFlipX;
	if (r.chance(0.2)) FakeEditor::setProp(o, 57, std::vector<std::int64_t>{r.range(1, 40), r.range(1, 40)});
	if (r.chance(0.1)) FakeEditor::setProp(o, 51, static_cast<std::int64_t>(r.range(1, 99)));
	return o;
}

template <class T>
std::optional<std::size_t> firstIndexOf(const std::vector<Event>& events) {
	for (std::size_t i = 0; i < events.size(); ++i)
		if (std::holds_alternative<T>(events[i].payload)) return i;
	return std::nullopt;
}

// ---------------------------------------------------------------------------------------------
// the randomized session generator
// ---------------------------------------------------------------------------------------------
struct SessionOptions {
	int actions = 150;
	bool silent = false;    // include actions that change the editor without any hook
	bool pauses = false;    // include manual pause / resume with edits in between
	bool overload = false;  // make the "writer queue" refuse edits now and then
};

Handle anyObject(Rig& rig, Rng& r) {
	if (rig.ed.order.empty()) return 0;
	return rig.ed.order[r.below(rig.ed.order.size())];
}

void randomSelection(Rig& rig, Rng& r) {
	std::vector<Handle> sel;
	const int n = r.range(1, 8);
	for (int i = 0; i < n; ++i) {
		const Handle h = anyObject(rig, r);
		if (h != 0 && std::find(sel.begin(), sel.end(), h) == sel.end()) sel.push_back(h);
	}
	rig.ed.select(std::move(sel));
}

void randomAction(Rig& rig, Rng& r, const SessionOptions& o) {
	FakeEditor& ed = rig.ed;
	const int k = r.range(0, 99);
	if (o.overload && r.chance(0.04)) rig.sink.refuseDroppable = r.range(1, 3);
	if (k < 18) {
		ed.placeOne(randomObject(r), r.chance(0.25));
	} else if (k < 24) {
		std::vector<ObjectRecord> recs;
		const bool dup = r.chance(0.3) && !ed.selection.empty();
		if (dup) {
			for (Handle h : ed.selection) recs.push_back(ed.state(h));
		} else {
			for (int i = 0, n = r.range(2, 8); i < n; ++i) recs.push_back(randomObject(r));
		}
		ed.paste(recs, static_cast<float>(r.range(-300, 300)), static_cast<float>(r.range(-90, 90)), dup);
	} else if (k < 36) {
		randomSelection(rig, r);
	} else if (k < 39) {
		ed.deselectAll();
	} else if (k < 49) {
		const bool settle = r.chance(0.7);
		ed.drag(static_cast<float>(r.range(-200, 200)) * 0.37f, static_cast<float>(r.range(-60, 60)) * 0.53f, r.range(3, 20), 16, settle);
		if (!settle) ed.advance(static_cast<std::uint64_t>(r.range(5, 200)));
	} else if (k < 53) {
		ed.rotateGesture(static_cast<float>(r.range(-90, 90)) * 0.7f, r.range(2, 8), r.chance(0.7));
	} else if (k < 56) {
		ed.scaleGesture(1.0f + static_cast<float>(r.range(1, 20)) / 100.0f, r.range(2, 6), r.chance(0.7));
	} else if (k < 59) {
		ed.flip(r.chance(0.5));
	} else if (k < 61) {
		ed.alignY();
	} else if (k < 67) {
		ed.deleteSelected();
	} else if (k < 73) {
		if (ed.selection.empty()) randomSelection(rig, r);
		static const Hook openers[] = {Hook::UiEditObject, Hook::UiEditGroup, Hook::UiEditColor, Hook::UiEditHSV, Hook::UiEditObjectSpecial, Hook::UiEditObject2};
		ed.openPopup(openers[r.below(6)]);
		if (r.chance(0.5)) ed.advance(static_cast<std::uint64_t>(r.range(0, 400)));
		if (r.chance(0.5)) ed.popupSetGroups({r.range(1, 30), r.range(1, 30)}, static_cast<std::uint64_t>(r.range(1, 1600)));
		else ed.popupSetZ(r.range(-10, 10), static_cast<std::uint64_t>(r.range(1, 1600)));
	} else if (k < 76) {
		ed.pasteColor(static_cast<std::uint32_t>(r.range(1, 999)));
	} else if (k < 79) {
		ed.changeSetting("kS" + std::to_string(r.range(30, 40)), std::to_string(r.range(0, 255)) + "_" + std::to_string(r.range(0, 255)));
	} else if (k < 84) {
		ed.undo(r.chance(0.5));
	} else if (k < 87) {
		ed.redo(r.chance(0.5));
	} else if (k < 89) {
		ed.save();
	} else if (k < 91) {
		ed.advance(static_cast<std::uint64_t>(r.range(130'000, 400'000)));  // idle
	} else if (k < 95) {
		ed.advance(static_cast<std::uint64_t>(r.range(1, 600)));
	} else if (k < 96) {
		ed.playtest(static_cast<std::uint64_t>(r.range(100, 5000)));
	} else if (k < 97) {
		if (o.pauses) {
			rig.recorder->pause(PauseReason::Manual);
			ed.placeOne(randomObject(r));
			if (!ed.selection.empty()) ed.deleteSelected();
			if (const Handle h = anyObject(rig, r)) ed.silentMove(h, 30.0f, 0.0f);
			ed.advance(static_cast<std::uint64_t>(r.range(10, 3000)));
			rig.recorder->resume();
		}
	} else if (o.silent) {
		switch (r.below(6)) {
			case 0: if (const Handle h = anyObject(rig, r)) ed.silentMove(h, static_cast<float>(r.range(-90, 90)) * 0.31f, static_cast<float>(r.range(-30, 30)) * 0.17f); break;
			case 1: if (const Handle h = anyObject(rig, r)) ed.silentDelete(h); break;
			case 2: ed.silentCreate(randomObject(r)); break;
			case 3: ed.silentSetting("kA" + std::to_string(r.range(1, 9)), std::to_string(r.range(0, 9))); break;
			case 4: if (const Handle h = anyObject(rig, r)) { ObjectRecord x = ed.state(h); x.zOrder = r.range(-20, 20); ed.silentSet(h, x); } break;
			default: {  // a silent delete immediately followed by a silent create: the allocator hands out the same address
				if (const Handle h = anyObject(rig, r)) {
					ed.silentDelete(h);
					ed.silentCreate(randomObject(r));
				}
			}
		}
	} else {
		ed.advance(static_cast<std::uint64_t>(r.range(1, 100)));
	}
}

struct SessionResult {
	Replay replay;
	rec::RecorderStats rstats;
	rec::PipelineCounters pstats;
};

SessionResult runRandomSession(std::uint64_t seed, const SessionOptions& o) {
	Rng r(seed * 7919 + 13);
	rec::PipelineConfig pc;
	pc.keyframeEveryEvents = 25;  // many keyframes: every one is checked for seek exactness
	Rig rig(pc, quietConfig());
	rig.fill(r.range(0, 120), seed);
	REQUIRE(rig.recorder->beginSession());
	for (int i = 0; i < o.actions; ++i) randomAction(rig, r, o);
	rig.ed.advance(3000);  // let every timer fire
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	SessionResult out;
	out.replay = checkReplayMatchesEditor(rig, ("(seed " + std::to_string(seed) + ")").c_str());
	out.rstats = rig.recorder->stats();
	out.pstats = rig.pipeline->counters();
	CHECK_EQ(rig.ed.readsWhileLocked, 0u);
	CHECK_EQ(rig.ed.readsWhilePaused, 0u);
	CHECK(!out.rstats.stopped);
	CHECK(!out.pstats.failed);
	return out;
}

} // namespace

// =============================================================================================
// the "done when": scripted sessions replay to exactly the editor's final object list
// =============================================================================================

TEST(rec_basic_session_replays_to_editor_state) {
	Rig rig;
	rig.fill(30);
	REQUIRE(rig.recorder->beginSession());
	const Handle a = rig.ed.placeOne(makeObject(1, 105, 15));
	rig.ed.advance(50);
	const Handle b = rig.ed.placeOne(makeObject(2, 135, 15), true);
	rig.ed.select({a, b});
	rig.ed.drag(60, 30);
	rig.ed.deleteSelected();
	rig.ed.advance(10);
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	CHECK_EQ(countEvents<ObjectsCreated>(rp.events), 2u);      // a; then b together with its extra
	CHECK_EQ(countEvents<ObjectsTransformed>(rp.events), 1u);  // the whole drag is one event
	CHECK_EQ(countEvents<ObjectsDeleted>(rp.events), 1u);
	CHECK_EQ(rig.recorder->stats().thoroughFound, 0u);         // the hooks caught everything themselves
	CHECK_EQ(rig.pipeline->counters().thoroughChanges, 0u);
}

TEST(rec_session_start_and_end_frame_the_file) {
	Rig rig;
	rig.fill(5);
	REQUIRE(rig.recorder->beginSession());
	rig.recorder->endSession(SessionEndReason::ExitedWithoutSaving);
	const Replay rp = checkReplayMatchesEditor(rig);
	REQUIRE(rp.events.size() >= 2);
	CHECK(std::holds_alternative<SessionStart>(rp.events.front().payload));
	const auto* end = std::get_if<SessionEnd>(&rp.events.back().payload);
	REQUIRE(end != nullptr);
	CHECK(end->reason == SessionEndReason::ExitedWithoutSaving);
	const auto* start = std::get_if<SessionStart>(&rp.events.front().payload);
	CHECK_EQ(start->gdVersion, 2091u);
	REQUIRE(rp.keyframes.size() == 2);  // SessionStart and SessionEnd
	CHECK(rp.keyframes.front().reason == KeyframeReason::SessionStart);
	CHECK(rp.keyframes.back().reason == KeyframeReason::SessionEnd);
	CHECK_EQ(rp.keyframes.front().snapshot.objects.size(), 5u);
}

TEST(rec_events_of_one_action_share_an_action_id) {
	Rig rig;
	rig.fill(10);
	REQUIRE(rig.recorder->beginSession());
	// create two objects, move one, then undo both in a single undo step: the undo writes a marker plus
	// the resulting deletions and transform as ONE action
	const Handle a = rig.ed.placeOne(makeObject(1, 105, 15));
	rig.ed.select({a});
	rig.ed.drag(30, 0);
	rig.ed.undo(true);  // undoes the drag: marker + transform
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	const auto undoIdx = firstIndexOf<UndoApplied>(rp.events);
	REQUIRE(undoIdx.has_value());
	const Event& marker = rp.events[*undoIdx];
	CHECK(marker.action != 0);
	REQUIRE(*undoIdx + 1 < rp.events.size());
	CHECK(std::holds_alternative<ObjectsTransformed>(rp.events[*undoIdx + 1].payload));
	CHECK_EQ(rp.events[*undoIdx + 1].action, marker.action);
}

TEST(rec_paste_and_duplicate_record_their_origin) {
	Rig rig;
	rig.fill(10);
	REQUIRE(rig.recorder->beginSession());
	std::vector<ObjectRecord> recs = {makeObject(3, 15, 15), makeObject(4, 45, 15), makeObject(5, 75, 15)};
	rig.ed.paste(recs, 300, 30);
	rig.ed.paste(recs, 600, 30, true);
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	std::vector<CreateOrigin> origins;
	for (const Event& e : rp.events)
		if (const auto* c = std::get_if<ObjectsCreated>(&e.payload)) origins.push_back(c->origin);
	REQUIRE(origins.size() == 2);
	CHECK(origins[0] == CreateOrigin::Pasted);
	CHECK(origins[1] == CreateOrigin::Duplicated);
}

// =============================================================================================
// gestures, grouping and ordering
// =============================================================================================

TEST(rec_drag_gesture_is_read_once_after_it_settles) {
	Rig rig;
	rig.fill(200);
	REQUIRE(rig.recorder->beginSession());
	std::vector<Handle> sel(rig.ed.order.begin(), rig.ed.order.begin() + 100);
	rig.ed.select(sel);
	const std::uint64_t readsAtStart = rig.recorder->stats().objectsRead;
	rig.ed.drag(300, 90, 60);  // 60 frames x 100 objects = 6000 hook calls
	const std::uint64_t readsForDrag = rig.recorder->stats().objectsRead - readsAtStart;
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	const rec::RecorderStats& s = rig.recorder->stats();
	CHECK_EQ(s.deferredScopes, 6000u);
	CHECK_EQ(s.timerFlushes, 1u);
	CHECK_EQ(countEvents<ObjectsTransformed>(rp.events), 1u);
	CHECK_EQ(readsForDrag, 100u);  // each selected object is read once for the whole drag, not once per hook call
}

TEST(rec_a_different_action_writes_the_pending_gesture_first) {
	Rig rig;
	rig.fill(10);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.select({rig.ed.order[0], rig.ed.order[1]});
	rig.ed.drag(90, 0, 4, 16, /*settle=*/false);  // the timer has not fired yet ...
	rig.ed.deleteSelected();                      // ... when the objects are deleted
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	const auto moved = firstIndexOf<ObjectsTransformed>(rp.events);
	const auto deleted = firstIndexOf<ObjectsDeleted>(rp.events);
	REQUIRE(moved.has_value());
	REQUIRE(deleted.has_value());
	CHECK(*moved < *deleted);  // the move is in the log before the delete, as it happened
	CHECK_EQ(rig.recorder->stats().entryFlushes, 1u);
}

TEST(rec_selection_change_writes_the_pending_gesture_first) {
	Rig rig;
	rig.fill(10);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.select({rig.ed.order[0]});
	rig.ed.drag(90, 0, 4, 16, false);
	rig.ed.deselectAll();  // EditorUI::deselectAll runs before the timer fires: it must not lose the move
	rig.ed.advance(1000);
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	CHECK_EQ(countEvents<ObjectsTransformed>(rp.events), 1u);
	CHECK_EQ(rig.recorder->stats().boundaryFlushes, 1u);
	CHECK_EQ(rig.recorder->stats().thoroughFound, 0u);
}

TEST(rec_bulk_creation_is_merged_not_flushed_per_object) {
	Rig rig;
	rig.fill(5);
	REQUIRE(rig.recorder->beginSession());
	for (int i = 0; i < 1000; ++i) rig.ed.apiCreate(makeObject(1, 15.0f + 30.0f * static_cast<float>(i), 15));  // no outer scope, no time passes
	rig.ed.advance(500);
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	const rec::RecorderStats& s = rig.recorder->stats();
	CHECK(s.burstDeferred > 900u);
	CHECK(s.flushes < 40u);  // 1000 creations did not cause ~1000 reads
	CHECK_EQ(s.thoroughFound, 0u);
	CHECK_EQ(rig.ed.order.size(), 1005u);
}

TEST(rec_selection_reads_are_never_merged_into_a_bulk_read) {
	Rig rig;
	rig.fill(20);
	REQUIRE(rig.recorder->beginSession());
	for (int i = 0; i < 30; ++i) rig.ed.placeOne(makeObject(1, 15.0f + 30.0f * static_cast<float>(i), 15));  // a burst: no time passes
	rig.ed.select({rig.ed.order[0], rig.ed.order[1]});
	rig.ed.pasteColor(438);  // reads the selection ...
	rig.ed.paste({makeObject(2, 15, 15)}, 100, 0);  // ... which this paste replaces a moment later
	rig.ed.advance(1000);
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	checkReplayMatchesEditor(rig);
	CHECK_EQ(rig.recorder->stats().thoroughFound, 0u);
	CHECK(rig.recorder->stats().burstDeferred > 0u);
}

TEST(rec_delete_many_is_one_event) {
	Rig rig;
	rig.fill(300);
	REQUIRE(rig.recorder->beginSession());
	std::vector<Handle> sel(rig.ed.order.begin(), rig.ed.order.begin() + 250);
	rig.ed.select(sel);
	rig.ed.deleteSelected();
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	REQUIRE_EQ(countEvents<ObjectsDeleted>(rp.events), 1u);
	for (const Event& e : rp.events)
		if (const auto* d = std::get_if<ObjectsDeleted>(&e.payload)) CHECK_EQ(d->ids.size(), 250u);
	CHECK_EQ(rig.ed.order.size(), 50u);
}

// =============================================================================================
// the membership scan (the one read whose cost grows with the level) runs only when it can find something
// =============================================================================================

TEST(rec_membership_scan_is_skipped_when_the_hooks_accounted_for_every_object) {
	Rig rig;
	rig.fill(300);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.select({rig.ed.order[3], rig.ed.order[4], rig.ed.order[5]});
	rig.ed.deleteSelected();  // every deletion reaches noteDeleting
	rig.ed.advance(20);
	std::vector<ObjectRecord> recs;
	for (int i = 0; i < 12; ++i) recs.push_back(makeObject(static_cast<std::uint32_t>(1 + i), 15.0f + 30.0f * static_cast<float>(i), 600.0f));
	rig.ed.paste(recs, 90.0f, 0.0f);  // every creation reaches noteTouched
	rig.ed.advance(20);
	rig.ed.paste(recs, 0.0f, 30.0f, true);  // a duplicate
	rig.ed.advance(20);
	rig.ed.placeOne(makeObject(5, 15, 15));
	rig.ed.advance(1000);
	const rec::RecorderStats before = rig.recorder->stats();
	CHECK_EQ(before.membershipScans, 0u);  // the editor's list was never walked
	CHECK(before.membershipSkipped >= 3u);
	CHECK_EQ(before.thoroughFound, 0u);
	rig.recorder->endSession(SessionEndReason::SavedAndExited);  // the final pass still reads everything once ...
	const Replay rp = checkReplayMatchesEditor(rig);
	CHECK_EQ(rig.recorder->stats().thoroughFound, 0u);  // ... and finds nothing the actions had not already written
	CHECK_EQ(rig.ed.order.size(), 300u - 3u + 12u + 12u + 1u);
	CHECK_EQ(countEvents<ObjectsDeleted>(rp.events), 1u);
}

TEST(rec_membership_scan_still_runs_when_the_counts_differ) {
	Rig rig;
	rig.fill(100);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.select({rig.ed.order[10]});
	{
		auto s = rig.ed.scope(Hook::UiOnDeleteSelected);
		rig.ed.apiRemove(rig.ed.order[10]);                 // reported
		rig.ed.silentCreate(makeObject(9, 999, 999));       // not reported: the editor now has one more object than the registry
	}
	rig.ed.advance(20);
	const rec::RecorderStats& s = rig.recorder->stats();
	CHECK_EQ(s.membershipScans, 1u);
	CHECK_EQ(s.membershipNew, 1u);
	CHECK_EQ(s.membershipSkipped, 0u);
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	checkReplayMatchesEditor(rig);
	CHECK_EQ(rig.recorder->stats().thoroughFound, 0u);  // the scan of the action itself found it, not the final pass
}

// The documented limit of the count check: an unreported creation and an unreported deletion inside ONE
// action cancel out in the count. The log is then eventually consistent: the pass before the editor's save
// (or the end of the session) repairs it, and the repair is counted.
TEST(rec_a_hidden_creation_and_a_hidden_deletion_in_one_action_wait_for_the_thorough_pass) {
	Rig rig;
	rig.fill(50);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.select({rig.ed.order[2]});
	{
		auto s = rig.ed.scope(Hook::UiOnDeleteSelected);
		rig.ed.apiRemove(rig.ed.order[2]);
		rig.ed.silentDelete(rig.ed.order[7]);
		rig.ed.silentCreate(makeObject(9, 999, 999));
		rig.ed.silentCreate(makeObject(8, 888, 888));
		rig.ed.silentDelete(rig.ed.order[8]);
	}
	rig.ed.advance(20);
	CHECK_EQ(rig.recorder->stats().membershipScans, 0u);  // a count cannot tell
	rig.ed.save();                                        // the thorough pass runs before the editor saves
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	CHECK(rig.recorder->stats().thoroughFound >= 4u);
	const Keyframe* saved = nullptr;
	for (const Keyframe& kf : rp.keyframes)
		if (kf.reason == KeyframeReason::EditorSave) saved = &kf;
	REQUIRE(saved != nullptr);
	CHECK(canonicalObjects(State::fromSnapshot(saved->snapshot)) == rig.ed.canonicalObjects());  // exact at the save point
}

// =============================================================================================
// property edits made in popups (no hookable function runs while they happen)
// =============================================================================================

TEST(rec_popup_edit_is_found_by_the_watch_poll) {
	Rig rig;
	rig.fill(10);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.select({rig.ed.order[0], rig.ed.order[1]});
	rig.ed.openPopup(Hook::UiEditGroup);
	rig.ed.advance(300);                              // the settle read finds nothing yet
	const std::uint64_t editedAt = rig.clock.steadyMs();
	rig.ed.popupSetGroups({5, 6}, 1500);              // edited with no hook; nothing else happens
	const std::uint64_t checkedAt = rig.clock.steadyMs();
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	const auto idx = firstIndexOf<ObjectsPropertyChanged>(rp.events);
	REQUIRE(idx.has_value());
	const std::uint64_t sessionZero = 1000;  // ManualClock starts at 1000 ms and the session began at once
	const std::uint64_t eventT = rp.events[*idx].t;
	CHECK(eventT + sessionZero >= editedAt);        // after the edit ...
	CHECK(eventT + sessionZero <= checkedAt);       // ... and found by a poll, long before the session ended
	CHECK(rig.recorder->stats().watchPolls >= 1u);
	CHECK_EQ(rig.recorder->stats().thoroughFound, 0u);
}

TEST(rec_popup_edit_is_found_when_the_selection_changes) {
	Rig rig;
	rig.fill(10);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.select({rig.ed.order[0]});
	rig.ed.openPopup(Hook::UiEditObject);
	rig.ed.advance(300);
	rig.ed.popupSetZ(7, 20);  // edited ... and the user clicks something else before any poll
	rig.ed.select({rig.ed.order[3]});
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	CHECK_EQ(countEvents<ObjectsPropertyChanged>(rp.events), 1u);
	CHECK_EQ(rig.recorder->stats().thoroughFound, 0u);
}

TEST(rec_popup_edit_is_found_when_saving) {
	Rig rig;
	rig.fill(10);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.select({rig.ed.order[0]});
	rig.ed.openPopup(Hook::UiEditGroup);
	rig.ed.advance(300);
	rig.ed.popupSetGroups({9}, 20);
	rig.ed.save();
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	checkReplayMatchesEditor(rig);
	CHECK_EQ(rig.recorder->stats().thoroughFound, 0u);
}

TEST(rec_property_buttons_and_level_settings) {
	Rig rig;
	rig.fill(10);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.select({rig.ed.order[0], rig.ed.order[1], rig.ed.order[2]});
	rig.ed.pasteColor(15);
	rig.ed.flip(true);
	rig.ed.alignY();
	rig.ed.changeSetting("kS38", "7_8_9");
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	CHECK(countEvents<ObjectsPropertyChanged>(rp.events) >= 1u);
	CHECK(countEvents<ObjectsTransformed>(rp.events) >= 2u);
	CHECK_EQ(countEvents<LevelSettingsChanged>(rp.events), 1u);
	CHECK_EQ(rig.recorder->stats().thoroughFound, 0u);
}

// =============================================================================================
// the safety net: changes the hooks never saw
// =============================================================================================

TEST(rec_unhooked_changes_are_repaired_by_the_thorough_pass) {
	Rig rig;
	rig.fill(40);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.silentMove(rig.ed.order[3], 45, -15);
	rig.ed.silentDelete(rig.ed.order[5]);
	rig.ed.silentDelete(rig.ed.order[6]);
	rig.ed.silentCreate(makeObject(9, 999, 999));  // takes the address of the object freed last
	rig.ed.silentSetting("kA9", "42");
	ObjectRecord z = rig.ed.state(rig.ed.order[10]);
	z.zOrder = 3;
	rig.ed.silentSet(rig.ed.order[10], z);
	rig.ed.save();  // the editor saves: the thorough pass runs first
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	CHECK(rig.recorder->stats().thoroughFound >= 5u);
	CHECK(rig.pipeline->counters().thoroughChanges >= 5u);
	// and the save keyframe is exact too
	const Keyframe* saved = nullptr;
	for (const Keyframe& kf : rp.keyframes)
		if (kf.reason == KeyframeReason::EditorSave) saved = &kf;
	REQUIRE(saved != nullptr);
	CHECK(canonicalObjects(State::fromSnapshot(saved->snapshot)) == rig.ed.canonicalObjects());
}

TEST(rec_address_reuse_is_not_mistaken_for_the_same_object) {
	Rig rig;
	rig.fill(3);
	REQUIRE(rig.recorder->beginSession());
	const Handle first = rig.ed.placeOne(makeObject(1, 100, 100));
	rig.ed.advance(10);
	rig.ed.select({first});
	rig.ed.deleteSelected();                                     // hooked delete
	const Handle second = rig.ed.placeOne(makeObject(2, 200, 200));  // the allocator reuses the address
	CHECK_EQ(first, second);
	rig.ed.advance(10);
	rig.ed.silentDelete(second);                                 // unhooked delete ...
	const Handle third = rig.ed.silentCreate(makeObject(3, 300, 300));  // ... and a new object at the same address
	CHECK_EQ(second, third);
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	checkReplayMatchesEditor(rig);
	CHECK_EQ(rig.ed.deadReads, 0u);
}

TEST(rec_undo_and_redo_through_hooked_and_silent_internals) {
	for (int hooked = 0; hooked < 2; ++hooked) {
		Rig rig;
		rig.fill(10);
		REQUIRE(rig.recorder->beginSession());
		const Handle a = rig.ed.placeOne(makeObject(1, 100, 100));
		rig.ed.select({a, rig.ed.order[0]});
		rig.ed.drag(60, 60);
		rig.ed.deleteSelected();
		rig.ed.undo(hooked != 0);  // brings the objects back
		rig.ed.undo(hooked != 0);  // undoes the drag
		rig.ed.undo(hooked != 0);  // removes the placed object
		rig.ed.redo(hooked != 0);
		rig.ed.redo(hooked != 0);
		rig.recorder->endSession(SessionEndReason::SavedAndExited);
		const Replay rp = checkReplayMatchesEditor(rig, hooked ? "(hooked internals)" : "(silent internals)");
		CHECK_EQ(countEvents<UndoApplied>(rp.events), 3u);
		CHECK_EQ(countEvents<RedoApplied>(rp.events), 2u);
		CHECK_EQ(rig.recorder->stats().thoroughFound, 0u);  // undo/redo are read at the undo, not repaired later
	}
}

// =============================================================================================
// idle, pause, playtest, save
// =============================================================================================

TEST(rec_idle_gap_is_marked_when_activity_resumes) {
	Rig rig;
	rig.fill(5);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.placeOne(makeObject(1, 100, 100));
	rig.ed.advance(300'000);
	rig.ed.placeOne(makeObject(2, 130, 100));
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	const auto p = firstIndexOf<RecordingPaused>(rp.events);
	const auto r = firstIndexOf<RecordingResumed>(rp.events);
	REQUIRE(p.has_value());
	REQUIRE(r.has_value());
	CHECK(*p < *r);
	CHECK(std::get<RecordingPaused>(rp.events[*p].payload).reason == PauseReason::Idle);
	CHECK_EQ(rp.events[*r].t - rp.events[*p].t, 300'000u);
	CHECK_EQ(rig.recorder->stats().idleGaps, 1u);
	// the second creation is after the gap, the first before it
	std::vector<std::uint64_t> createdAt;
	for (const Event& e : rp.events)
		if (std::holds_alternative<ObjectsCreated>(e.payload)) createdAt.push_back(e.t);
	REQUIRE(createdAt.size() == 2);
	CHECK(createdAt[0] <= rp.events[*p].t);
	CHECK(createdAt[1] >= rp.events[*r].t);
}

TEST(rec_quiet_stretch_before_the_end_is_idle_too) {
	Rig rig;
	rig.fill(5);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.placeOne(makeObject(1, 100, 100));
	rig.ed.advance(500'000);
	rig.recorder->endSession(SessionEndReason::GameClosed);
	const Replay rp = checkReplayMatchesEditor(rig);
	const auto p = firstIndexOf<RecordingPaused>(rp.events);
	REQUIRE(p.has_value());
	CHECK(std::get<RecordingPaused>(rp.events[*p].payload).reason == PauseReason::Idle);
	CHECK(!firstIndexOf<RecordingResumed>(rp.events).has_value());
	CHECK(std::holds_alternative<SessionEnd>(rp.events.back().payload));
}

TEST(rec_manual_pause_catches_up_on_resume) {
	Rig rig;
	rig.fill(20);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.placeOne(makeObject(1, 100, 100));
	rig.recorder->pause(PauseReason::Manual);
	CHECK(rig.recorder->state() == rec::Recorder::State::Paused);
	const std::uint64_t readsBefore = rig.ed.reads;
	// edits while paused: hooks are inert, the game changes on
	rig.ed.placeOne(makeObject(2, 130, 100));
	rig.ed.select({rig.ed.order[0]});
	rig.ed.drag(60, 0);
	rig.ed.deleteSelected();
	rig.ed.advance(5000);
	CHECK_EQ(rig.ed.reads, readsBefore);  // nothing was read while paused
	rig.recorder->resume();
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	bool resumeKeyframe = false;
	for (const Keyframe& kf : rp.keyframes) resumeKeyframe |= kf.reason == KeyframeReason::Resume;
	CHECK(resumeKeyframe);
	CHECK_EQ(rig.ed.readsWhilePaused, 0u);
}

TEST(rec_playtest_pauses_recording_and_reads_nothing) {
	Rig rig;
	rig.fill(30);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.placeOne(makeObject(1, 100, 100));
	const std::uint64_t eventsBefore = rig.pipeline->counters().events;
	rig.ed.playtest(8000);
	CHECK_EQ(rig.ed.readsWhileLocked, 0u);
	rig.ed.placeOne(makeObject(2, 130, 100));
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	CHECK(rig.pipeline->counters().events > eventsBefore);
	std::size_t pauses = 0;
	for (const Event& e : rp.events)
		if (const auto* p = std::get_if<RecordingPaused>(&e.payload)) {
			++pauses;
			CHECK(p->reason == PauseReason::Playtest);
		}
	CHECK_EQ(pauses, 1u);
	CHECK_EQ(countEvents<ObjectsTransformed>(rp.events), 0u);  // the objects the game moved were put back: no phantom edits
}

TEST(rec_editor_save_writes_an_exact_keyframe_after_a_thorough_pass) {
	Rig rig;
	rig.fill(30);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.placeOne(makeObject(1, 100, 100));
	rig.ed.select({rig.ed.order[0]});
	rig.ed.drag(30, 30);
	rig.ed.save();
	const auto atSave = rig.ed.canonicalObjects();
	rig.ed.placeOne(makeObject(2, 130, 100));
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	const Keyframe* saved = nullptr;
	for (const Keyframe& kf : rp.keyframes)
		if (kf.reason == KeyframeReason::EditorSave) saved = &kf;
	REQUIRE(saved != nullptr);
	CHECK(canonicalObjects(State::fromSnapshot(saved->snapshot)) == atSave);
	CHECK_EQ(rig.recorder->stats().thoroughPasses, 2u);  // at the save and at the end
}

TEST(rec_bookmark_lands_after_the_edits_before_it) {
	Rig rig;
	rig.fill(5);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.select({rig.ed.order[0]});
	rig.ed.drag(90, 0, 4, 16, false);  // pending when the bookmark is placed
	rig.recorder->bookmark("before the boss");
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	const auto moved = firstIndexOf<ObjectsTransformed>(rp.events);
	const auto mark = firstIndexOf<Bookmark>(rp.events);
	REQUIRE(moved.has_value());
	REQUIRE(mark.has_value());
	CHECK(*moved < *mark);
	CHECK(std::get<Bookmark>(rp.events[*mark].payload).label == "before the boss");
}

// =============================================================================================
// failure containment: a problem in the recorder never reaches the editor
// =============================================================================================

TEST(rec_overloaded_writer_is_caught_up_by_a_resync) {
	Rig rig;
	rig.fill(30);
	REQUIRE(rig.recorder->beginSession());
	rig.sink.refuseDroppable = 3;  // the writer queue refuses the next three edits
	rig.ed.placeOne(makeObject(1, 100, 100));
	rig.ed.placeOne(makeObject(2, 130, 100));
	rig.ed.select({rig.ed.order[0]});
	rig.ed.deleteSelected();
	CHECK_EQ(rig.sink.refused, 3u);
	rig.ed.advance(2000);  // the recorder retries by itself
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	checkReplayMatchesEditor(rig);
	CHECK(rig.recorder->stats().resyncs >= 1u);
	CHECK_EQ(rig.recorder->stats().droppedMessages, 3u);
}

TEST(rec_writer_failure_stops_the_recorder_but_not_the_editor) {
	Rig rig;
	rig.fill(30);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.placeOne(makeObject(1, 100, 100));
	rig.file->writeBudget = 50;  // the disk "fills up" ...
	rig.ed.placeOne(makeObject(2, 130, 100));
	rig.recorder->endSession(SessionEndReason::SavedAndExited);  // ... the final flush cannot be written
	CHECK(rig.pipeline->failed());
	// the editor kept working throughout (the fake editor would have thrown on any misuse)
	CHECK_EQ(rig.ed.order.size(), 32u);
	CHECK(!rig.logLines.empty());
	// and a second session can start afterwards
	rig.file->writeBudget.reset();
}

TEST(rec_a_failing_writer_is_noticed_at_the_next_hook) {
	Rig rig;
	rig.fill(30);
	REQUIRE(rig.recorder->beginSession());
	rig.sink.unhealthy = true;  // the writer thread reports a failure
	auto s = rig.recorder->scope(Hook::UiMoveObject);
	CHECK(!s);
	CHECK(rig.recorder->state() == rec::Recorder::State::Stopped);
	CHECK(rig.recorder->stats().stopped);
	// from now on every hook is a no-op
	auto s2 = rig.recorder->scope(Hook::LayerCreateObject);
	CHECK(!s2);
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	CHECK(rig.recorder->state() == rec::Recorder::State::NoSession);
}

TEST(rec_exception_while_reading_the_editor_switches_recording_off) {
	Rig rig;
	rig.fill(30);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.throwOnRead = true;
	// the hook scope closes inside a noexcept path: nothing may escape (an escaping exception fails the test)
	rig.ed.placeOne(makeObject(1, 100, 100));
	CHECK(rig.recorder->state() == rec::Recorder::State::Stopped);
	CHECK_EQ(rig.recorder->stats().exceptions, 1u);
	rig.ed.throwOnRead = false;
	rig.ed.placeOne(makeObject(2, 130, 100));  // the editor goes on
	CHECK_EQ(rig.ed.order.size(), 32u);
	rig.recorder->endSession(SessionEndReason::GameClosed, false);
}

TEST(rec_beginning_twice_or_without_a_writer_is_harmless) {
	Rig rig;
	rig.fill(3);
	REQUIRE(rig.recorder->beginSession());
	CHECK(!rig.recorder->beginSession());  // already running
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	rig.recorder->endSession(SessionEndReason::SavedAndExited);  // twice: no effect
	Rig rig2;
	rig2.fill(3);
	rig2.sink.unhealthy = true;
	CHECK(!rig2.recorder->beginSession());
	CHECK(rig2.recorder->state() == rec::Recorder::State::Stopped);
}

TEST(rec_hooks_before_a_session_and_after_it_do_nothing) {
	Rig rig;
	rig.fill(3);
	{
		auto s = rig.recorder->scope(Hook::UiMoveObject);  // no session yet
		CHECK(!s);
	}
	rig.recorder->noteDeleting(0x100000);
	rig.recorder->noteTouched(0x100000);
	rig.recorder->beforeSave();
	rig.recorder->poll();
	REQUIRE(rig.recorder->beginSession());
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	{
		auto s = rig.recorder->scope(Hook::UiMoveObject);  // session over
		CHECK(!s);
	}
	checkReplayMatchesEditor(rig);
}

TEST(rec_session_ending_inside_a_hook_scope_is_safe) {
	Rig rig;
	rig.fill(5);
	REQUIRE(rig.recorder->beginSession());
	{
		auto s = rig.recorder->scope(Hook::UiOnDeleteAll);
		rig.recorder->endSession(SessionEndReason::ExitedWithoutSaving);  // the editor closes while the hook is still on the stack
	}  // the scope's destructor must not touch the ended session
	rig.ed.advance(1000);
	CHECK(rig.recorder->state() == rec::Recorder::State::NoSession);
	checkReplayMatchesEditor(rig);
}

TEST(rec_second_session_in_the_same_recorder) {
	Rig rig;
	rig.fill(5);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.placeOne(makeObject(1, 100, 100));
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const std::uint64_t dead0 = rig.ed.deadReads;
	// a fresh file for the second session
	rig.file = std::make_shared<MemoryFileState>();
	auto st = rig.file;
	rig.pipeline = std::make_unique<rec::Pipeline>(
		rec::PipelineConfig{}, [st](const ltl::rec::SessionParams&) -> Result<std::unique_ptr<Writer>> { return Writer::create(std::make_unique<MemoryFile>(st), fu::testHeader(2)); },
		rig.clock);
	rig.sink.pipeline = rig.pipeline.get();
	REQUIRE(rig.recorder->beginSession());
	rig.ed.placeOne(makeObject(2, 130, 100));
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	CHECK_EQ(rp.keyframes.front().snapshot.objects.size(), 6u);  // the second session starts from all six objects
	CHECK_EQ(rig.ed.deadReads, dead0);
}

// =============================================================================================
// keyframes
// =============================================================================================

TEST(rec_keyframes_follow_the_schedule_and_every_one_is_a_valid_seek_point) {
	rec::PipelineConfig pc;
	pc.keyframeEveryEvents = 10;
	Rig rig(pc);
	rig.fill(20);
	REQUIRE(rig.recorder->beginSession());
	Rng r(5);
	for (int i = 0; i < 60; ++i) {
		rig.ed.placeOne(randomObject(r));
		if (i % 7 == 0) {
			rig.ed.select({rig.ed.order.back()});
			rig.ed.drag(30, 0);
		}
	}
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);  // checks every keyframe
	std::size_t byCount = 0;
	for (const Keyframe& kf : rp.keyframes) byCount += kf.reason == KeyframeReason::EventCount;
	CHECK(byCount >= 5u);
}

TEST(rec_keyframes_by_active_time_skip_idle_and_pauses) {
	rec::PipelineConfig pc;
	pc.keyframeEveryEvents = 0;
	pc.keyframeEveryActiveMs = 60'000;
	Rig rig(pc);
	rig.fill(5);
	REQUIRE(rig.recorder->beginSession());
	rig.ed.placeOne(makeObject(1, 100, 100));
	rig.ed.advance(500'000);  // idle: 500 s of wall time but no active time
	rig.ed.placeOne(makeObject(2, 130, 100));
	rig.recorder->endSession(SessionEndReason::SavedAndExited);
	const Replay rp = checkReplayMatchesEditor(rig);
	std::size_t interval = 0;
	for (const Keyframe& kf : rp.keyframes) interval += kf.reason == KeyframeReason::Interval;
	CHECK_EQ(interval, 0u);  // 500 s passed, but the editor was idle for 498 of them
}

// =============================================================================================
// randomized sessions
// =============================================================================================

TEST(rec_random_sessions_hooked_actions_only) {
	std::uint64_t found = 0;
	for (std::uint64_t seed = 1; seed <= 150; ++seed) {
		const SessionResult res = runRandomSession(seed, SessionOptions{});
		found += res.rstats.thoroughFound;
		CHECK_EQ(res.pstats.thoroughChanges, 0u);  // nothing was left for the repair pass
		if (th::failures() != 0) {
			std::printf("    (seed %llu)\n", static_cast<unsigned long long>(seed));
			break;
		}
	}
	CHECK_EQ(found, 0u);
}

TEST(rec_random_sessions_with_actions_the_hooks_never_see) {
	std::uint64_t found = 0;
	for (std::uint64_t seed = 1; seed <= 150; ++seed) {
		SessionOptions o;
		o.silent = true;
		const SessionResult res = runRandomSession(seed, o);
		found += res.rstats.thoroughFound;
		if (th::failures() != 0) {
			std::printf("    (seed %llu)\n", static_cast<unsigned long long>(seed));
			break;
		}
	}
	CHECK(found > 0u);  // the fallback really was needed, and it repaired everything
}

TEST(rec_random_sessions_with_overload_and_manual_pauses) {
	for (std::uint64_t seed = 1; seed <= 100; ++seed) {
		SessionOptions o;
		o.silent = seed % 2 == 0;
		o.pauses = true;
		o.overload = true;
		runRandomSession(seed + 1000, o);
		if (th::failures() != 0) {
			std::printf("    (seed %llu)\n", static_cast<unsigned long long>(seed + 1000));
			break;
		}
	}
}
