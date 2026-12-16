// Phase 4 tests: the change feed (src/core/replay/changes.*): the net effect of what the engine did since the consumer looked.
#include <algorithm>
#include "scaffold.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace ltl::replay;

namespace {

ObjectRecord mk(ObjectId rid, float x = 0.0f) {
	ObjectRecord r;
	r.rid = rid;
	r.key = 1;
	r.x = x;
	return r;
}

Event ev(EventPayload p) { return Event{0, 0, std::move(p)}; }

Event placed(std::vector<ObjectId> ids, CreateOrigin origin = CreateOrigin::Placed) {
	ObjectsCreated c;
	c.origin = origin;
	for (ObjectId id : ids) c.objects.push_back(mk(id));
	return ev(std::move(c));
}
Event deleted(std::vector<ObjectId> ids) {
	ObjectsDeleted d;
	d.ids = std::move(ids);
	return ev(std::move(d));
}
Event moved(std::vector<ObjectId> ids, float x, std::uint32_t columns = col::kX) {
	ObjectsTransformed t;
	t.columns = columns;
	for (ObjectId id : ids) t.objects.push_back(mk(id, x));
	return ev(std::move(t));
}
Event recolored(std::vector<ObjectId> ids, std::uint32_t colour) {
	ObjectsPropertyChanged p;
	p.columns = col::kColorBase;
	for (ObjectId id : ids) {
		ObjectRecord r = mk(id);
		r.colorBase = colour;
		p.objects.push_back(r);
	}
	return ev(std::move(p));
}

// A state and the change set that follows everything applied to it.
struct Feed {
	State st;
	ChangeSet cs;
	void apply(const Event& e) {
		cs.noteEvent(st, e);
		st.apply(e);
	}
	std::uint8_t flagsOf(ObjectId rid) const {
		for (const ObjectChange& c : cs.changed)
			if (c.rid == rid) return c.flags;
		return 0xFF;  // not in the list
	}
	bool removedHas(ObjectId rid) const {
		return std::any_of(cs.removed.begin(), cs.removed.end(), [&](const ObjectRecord& r) { return r.rid == rid; });
	}
};

std::map<ObjectId, std::uint8_t> flagMap(const ChangeSet& cs) {
	std::map<ObjectId, std::uint8_t> m;
	for (const ObjectChange& c : cs.changed) m[c.rid] = c.flags;
	return m;
}
std::vector<ObjectId> removedIds(const ChangeSet& cs) {
	std::vector<ObjectId> v;
	for (const ObjectRecord& r : cs.removed) v.push_back(r.rid);
	std::sort(v.begin(), v.end());
	return v;
}

} // namespace

TEST(a_new_change_set_is_empty) {
	ChangeSet cs;
	CHECK(cs.empty());
	CHECK(!cs.rebuild && !cs.settingsChanged && !cs.cameraChanged && !cs.selectionChanged);
	CHECK_EQ(cs.eventsApplied, 0);
}

TEST(created_objects_are_listed_with_where_they_came_from) {
	Feed f;
	f.apply(placed({1}));
	f.apply(placed({2}, CreateOrigin::Pasted));
	f.apply(placed({3, 4}, CreateOrigin::Duplicated));
	CHECK_EQ(f.flagsOf(1), change::Created);
	CHECK_EQ(f.flagsOf(2), change::Created | change::Pasted);
	CHECK_EQ(f.flagsOf(3), change::Created | change::Duplicated);
	CHECK_EQ(f.flagsOf(4), change::Created | change::Duplicated);
	CHECK(f.cs.removed.empty());
	CHECK(!f.cs.empty());
	CHECK_EQ(f.cs.eventsApplied, 3);
}

TEST(an_object_created_and_deleted_between_two_looks_never_shows) {
	Feed f;
	f.apply(placed({1, 2}));
	f.apply(deleted({1}));
	CHECK_EQ(f.flagsOf(1), 0xFF);
	CHECK(!f.removedHas(1));  // the consumer never had it
	CHECK_EQ(f.flagsOf(2), change::Created);
	f.apply(deleted({2}));
	CHECK(f.cs.changed.empty());
	CHECK(f.cs.removed.empty());
	CHECK_EQ(f.cs.eventsApplied, 3);
}

TEST(deleting_an_object_the_consumer_has_lists_it_with_its_last_record) {
	Feed f;
	f.apply(placed({1, 2}));
	f.cs.clear();  // the consumer looked
	f.apply(deleted({1}));
	CHECK(f.removedHas(1));
	CHECK(f.cs.changed.empty());
	CHECK_EQ(f.cs.removed.size(), 1);
	CHECK_EQ(f.cs.removed[0].rid, 1);
	f.apply(deleted({1}));  // deleting what is already gone changes nothing
	CHECK_EQ(f.cs.removed.size(), 1);
	f.apply(deleted({999}));
	CHECK_EQ(f.cs.removed.size(), 1);
}

TEST(a_modified_object_says_what_kind_of_change_it_got) {
	Feed f;
	f.apply(placed({1, 2, 3}));
	f.cs.clear();
	f.apply(moved({1}, 5.0f, col::kX | col::kY));
	f.apply(recolored({2}, 7));
	f.apply(moved({3}, 9.0f, col::kRotation));
	f.apply(recolored({3}, 8));
	CHECK_EQ(f.flagsOf(1), change::Transformed);
	CHECK_EQ(f.flagsOf(2), change::PropsChanged);
	CHECK_EQ(f.flagsOf(3), change::Transformed | change::PropsChanged);
	CHECK_EQ(f.cs.changed.size(), 3);  // one entry per object however many events
}

TEST(a_property_and_a_transform_in_one_event_set_both_flags) {
	Feed f;
	f.apply(placed({1}));
	f.cs.clear();
	ObjectsPropertyChanged p;
	p.columns = col::kKey | col::kX;  // (nonsense mix, but the flags must follow the columns)
	p.objects.push_back(mk(1, 4.0f));
	f.apply(ev(p));
	CHECK_EQ(f.flagsOf(1), change::Transformed | change::PropsChanged);
}

TEST(a_new_object_that_is_then_modified_stays_new) {
	Feed f;
	f.apply(placed({1}));
	f.apply(moved({1}, 5.0f));
	f.apply(recolored({1}, 3));
	CHECK_EQ(f.flagsOf(1), change::Created | change::Transformed | change::PropsChanged);
	CHECK_EQ(f.cs.changed.size(), 1);
}

TEST(a_modified_object_that_is_then_deleted_is_just_removed) {
	Feed f;
	f.apply(placed({1}));
	f.cs.clear();
	f.apply(moved({1}, 5.0f));
	f.apply(deleted({1}));
	CHECK_EQ(f.flagsOf(1), 0xFF);
	CHECK(f.removedHas(1));
}

TEST(changes_to_objects_that_do_not_exist_are_ignored) {
	Feed f;
	f.apply(moved({42}, 1.0f));
	f.apply(recolored({42}, 1));
	CHECK(f.cs.changed.empty());
	CHECK(f.cs.removed.empty());
}

TEST(creating_over_an_existing_object_replaces_it) {
	Feed f;
	f.apply(placed({1}));
	f.cs.clear();
	f.apply(placed({1}));
	CHECK(f.removedHas(1));  // the consumer drops the old one first ...
	CHECK_EQ(f.flagsOf(1), change::Created);  // ... then adds the new one
	// then it is deleted: the consumer had the old one, so it is a removal and nothing else
	f.apply(deleted({1}));
	CHECK(f.removedHas(1));
	CHECK_EQ(f.cs.removed.size(), 1);
	CHECK_EQ(f.flagsOf(1), 0xFF);
}

TEST(deleting_and_creating_the_same_id_again_is_a_removal_and_a_creation) {
	Feed f;
	f.apply(placed({1}));
	f.cs.clear();
	f.apply(deleted({1}));
	f.apply(placed({1}));
	CHECK(f.removedHas(1));
	CHECK_EQ(f.flagsOf(1), change::Created);
	rp::Mirror m;
	m.objects[1] = mk(1);  // what the consumer had at its last look
	CHECK_EQ(m.apply(f.cs, f.st), "");
}

TEST(level_camera_and_selection_changes_set_their_flags) {
	Feed f;
	LevelSettingsChanged s;
	s.changes.push_back(SettingEntry{"kA13", "1", false});
	f.apply(ev(s));
	CHECK(f.cs.settingsChanged && !f.cs.cameraChanged && !f.cs.selectionChanged);
	f.apply(ev(CameraMoved{1, 2, 3}));
	CHECK(f.cs.cameraChanged && !f.cs.selectionChanged);
	f.apply(ev(SelectionChanged{{1}}));
	CHECK(f.cs.selectionChanged);
	CHECK(f.cs.changed.empty());
	CHECK(!f.cs.empty());
}

TEST(events_that_do_not_change_the_state_are_counted_but_leave_the_set_empty) {
	Feed f;
	f.apply(ev(Bookmark{"x"}));
	f.apply(ev(CursorMoved{1, 2}));
	f.apply(ev(UndoApplied{1}));
	CHECK(f.cs.empty());
	CHECK_EQ(f.cs.eventsApplied, 3);
	f.cs.clear();
	CHECK_EQ(f.cs.eventsApplied, 0);
}

TEST(clear_forgets_everything_including_the_lookup_tables) {
	Feed f;
	f.apply(placed({1, 2}));
	f.cs.clear();
	CHECK(f.cs.empty());
	f.apply(deleted({1}));  // must be a removal now, not "created and deleted"
	CHECK(f.removedHas(1));
	f.cs.clear();
	f.apply(deleted({2}));
	CHECK(f.removedHas(2));
	CHECK_EQ(f.cs.removed.size(), 1);
}

// ---------------------------------------------------------------------------------------------
// merging (a seek's difference folded into what was already pending)
// ---------------------------------------------------------------------------------------------

TEST(merging_keeps_the_net_effect) {
	Feed a;
	a.apply(placed({1, 2}));
	a.cs.clear();
	a.apply(placed({3}));       // new since the last look
	a.apply(moved({1}, 1.0f));  // modified
	a.apply(deleted({2}));      // removed
	// then more happened:
	ChangeSet later;
	later.removed.push_back(mk(3));          // 3 is deleted again: created-and-deleted between the looks
	later.changed.push_back(ObjectChange{1, change::PropsChanged});
	later.changed.push_back(ObjectChange{4, change::Created | change::Pasted});
	later.settingsChanged = true;
	later.eventsApplied = 5;
	a.cs.merge(later);
	CHECK_EQ(a.flagsOf(3), 0xFF);
	CHECK(!a.removedHas(3));
	CHECK_EQ(a.flagsOf(1), change::Transformed | change::PropsChanged);
	CHECK_EQ(a.flagsOf(4), change::Created | change::Pasted);
	CHECK(a.removedHas(2));
	CHECK(a.cs.settingsChanged);
	CHECK_EQ(a.cs.eventsApplied, 3 + 5);
}

TEST(merging_a_rebuild_makes_the_whole_thing_a_rebuild) {
	ChangeSet a;
	a.changed.push_back(ObjectChange{1, change::Created});
	ChangeSet b;
	b.rebuild = true;
	b.cameraChanged = true;
	a.merge(b);
	CHECK(a.rebuild);
	CHECK(a.cameraChanged);
	// once a rebuild is pending, a later delta does not matter (and must not break anything)
	ChangeSet c;
	c.removed.push_back(mk(1));
	a.merge(c);
	CHECK(a.rebuild);
}

// ---------------------------------------------------------------------------------------------
// random: windows of events, merged or not, always leave a consumer with the right state
// ---------------------------------------------------------------------------------------------

TEST(windows_of_random_events_merge_into_the_same_net_effect_as_one_big_window) {
	for (std::uint64_t seed = 1; seed <= 40; ++seed) {
		const sim::Script sc = rp::scriptOf(seed, 1, 150, 40, false, seed % 2 == 0, 20);
		std::vector<Event> events;
		for (const sim::Step& s : sc.steps)
			if (!s.isKeyframe) events.push_back(s.event);
		Rng r(seed);
		// the state the consumer starts with: part of the recording already played
		const std::size_t start = static_cast<std::size_t>(r.below(events.size() / 2));
		State st;
		for (std::size_t i = 0; i < start; ++i) st.apply(events[i]);
		rp::Mirror mirror;
		mirror.objects = st.objects;
		mirror.settings = st.settings;
		mirror.camera = st.camera;
		mirror.selection = st.selection;
		rp::Mirror mirror2 = mirror;

		// one big window ...
		State big = st;
		ChangeSet direct;
		for (std::size_t i = start; i < events.size(); ++i) {
			direct.noteEvent(big, events[i]);
			big.apply(events[i]);
		}
		// ... against the same events cut into windows of random size and merged one after another
		State small = st;
		ChangeSet merged, window;
		for (std::size_t i = start; i < events.size(); ++i) {
			window.noteEvent(small, events[i]);
			small.apply(events[i]);
			if (r.chance(0.15) || i + 1 == events.size()) {
				merged.merge(window);
				window.clear();
			}
		}
		CHECK_EQ(rp::stateDiff(big, small), "");
		CHECK_EQ(mirror.apply(direct, big), "");
		CHECK_EQ(mirror2.apply(merged, small), "");
		CHECK(flagMap(direct) == flagMap(merged));
		CHECK(removedIds(direct) == removedIds(merged));
		CHECK_EQ(direct.settingsChanged, merged.settingsChanged);
		CHECK_EQ(direct.cameraChanged, merged.cameraChanged);
		CHECK_EQ(direct.selectionChanged, merged.selectionChanged);
		CHECK_EQ(direct.eventsApplied, merged.eventsApplied);
	}
}

// ---------------------------------------------------------------------------------------------
// the difference between two states
// ---------------------------------------------------------------------------------------------

namespace {

State stateWith(std::size_t n, std::uint64_t seed = 1) {
	State st;
	Rng r(seed);
	for (ObjectId rid = 1; rid <= n; ++rid) st.objects[rid] = gen::object(r, rid, 0);
	st.nextRid = n + 1;
	return st;
}

} // namespace

TEST(the_difference_of_equal_states_is_empty) {
	const State a = stateWith(50);
	ChangeSet cs;
	diffStates(a, a, cs);
	CHECK(cs.empty());
	diffStates(State{}, State{}, cs);
	CHECK(cs.empty());
}

TEST(the_difference_lists_added_removed_and_changed_objects_with_their_kind_of_change) {
	State a = stateWith(10);
	State b = a;
	b.objects.erase(2);                          // removed
	b.objects[11] = mk(11);                     // added
	b.objects[3].x += 1.0f;                      // moved
	b.objects[4].colorBase += 1;                 // recoloured
	b.objects[5].zOrder += 1;                    // another z order: a property
	b.objects[6].rotation += 1.0f;               // rotated
	b.objects[6].colorDetail += 1;               // and recoloured
	b.settings["kA13"] = "9";
	b.camera = CameraState{1, 2, 3};
	b.selection = {1, 2};
	ChangeSet cs;
	diffStates(a, b, cs);
	CHECK(!cs.rebuild);
	CHECK(removedIds(cs) == std::vector<ObjectId>{2});
	const auto fm = flagMap(cs);
	CHECK_EQ(fm.size(), 5);
	CHECK_EQ(fm.at(11), change::Created);
	CHECK_EQ(fm.at(3), change::Transformed);
	CHECK_EQ(fm.at(4), change::PropsChanged);
	CHECK_EQ(fm.at(5), change::PropsChanged);
	CHECK_EQ(fm.at(6), change::Transformed | change::PropsChanged);
	CHECK(cs.settingsChanged && cs.cameraChanged && cs.selectionChanged);
	rp::Mirror m;
	m.objects = a.objects;
	m.settings = a.settings;
	m.camera = a.camera;
	m.selection = a.selection;
	CHECK_EQ(m.apply(cs, b), "");
}

TEST(a_change_that_only_floating_point_bits_show_is_still_a_change) {
	State a = stateWith(3);
	a.objects[2].x = 0.0f;
	State b = a;
	b.objects[2].x = -0.0f;  // equal as numbers, not as bits: the replay must reproduce the editor exactly
	ChangeSet cs;
	diffStates(a, b, cs);
	CHECK_EQ(cs.changed.size(), 1);
	CHECK_EQ(cs.changed[0].flags, change::Transformed);
}

TEST(a_property_list_change_counts_as_a_property_change) {
	State a = stateWith(3);
	State b = a;
	b.objects[2].props.push_back(Prop{999, std::int64_t{5}});
	normalizeProps(b.objects[2].props);
	ChangeSet cs;
	diffStates(a, b, cs);
	REQUIRE_EQ(cs.changed.size(), 1);
	CHECK_EQ(cs.changed[0].flags, change::PropsChanged);
}

TEST(a_big_difference_is_a_rebuild) {
	const State big = stateWith(3000);
	ChangeSet cs;
	diffStates(big, State{}, cs);  // everything removed
	CHECK(cs.rebuild);
	diffStates(State{}, big, cs);  // everything added
	CHECK(cs.rebuild);
	// the limit is half of the objects, but at least 1024 changes
	State fewer = big;
	for (ObjectId rid = 1; rid <= 1400; ++rid) fewer.objects.erase(rid);
	diffStates(big, fewer, cs);
	CHECK(!cs.rebuild);  // 1400 <= 1500
	for (ObjectId rid = 1401; rid <= 1600; ++rid) fewer.objects.erase(rid);
	diffStates(big, fewer, cs);
	CHECK(cs.rebuild);   // 1600 > 1500
	const State small = stateWith(600);
	diffStates(small, State{}, cs);
	CHECK(!cs.rebuild);  // 600 changes: below the 1024 floor, a delta is cheaper than a rebuild
	CHECK_EQ(cs.removed.size(), 600);
}

TEST(the_difference_between_any_two_moments_of_a_recording_updates_a_mirror_exactly) {
	for (std::uint64_t seed = 1; seed <= 25; ++seed) {
		rp::Recorded rec = rp::record(rp::scriptOf(seed, 2, 120, 25, seed % 2 == 0, seed % 3 == 0, 20));
		const rp::Oracle o(rec.script);
		Rng r(seed);
		for (int i = 0; i < 30; ++i) {
			const std::uint64_t ta = r.below(o.total() + 1), tb = r.below(o.total() + 1);
			const State a = State::fromSnapshot(o.stateAt(ta).toSnapshot());
			const State b = State::fromSnapshot(o.stateAt(tb).toSnapshot());
			ChangeSet cs;
			diffStates(a, b, cs);
			rp::Mirror m;
			m.objects = a.objects;
			m.settings = a.settings;
			m.camera = a.camera;
			m.selection = a.selection;
			CHECK_EQ(m.apply(cs, b), "");
			if (ta == tb) CHECK(cs.empty());
			// and back again
			ChangeSet back;
			diffStates(b, a, back);
			CHECK_EQ(m.apply(back, a), "");
		}
	}
}
