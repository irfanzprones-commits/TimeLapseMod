// Phase 2 tests: the production replay State and the object / settings diff (src/core/gdtl/state.*).
// The independent reference implementation in tests/format/sim.hpp (ref::State) is the oracle.
#include <cmath>
#include "core/gdtl/state.hpp"
#include "gen.hpp"
#include "harness.hpp"
#include "sim.hpp"

using namespace ltl;
using namespace ltl::gdtl;

namespace {

ObjectRecord rec(ObjectId rid, std::uint32_t key, float x, float y) {
	ObjectRecord r;
	r.rid = rid;
	r.key = key;
	r.x = x;
	r.y = y;
	return r;
}

// Turns a delta into the events the recorder's pipeline writes and applies them to `before`.
ObjectRecord applyDelta(const ObjectRecord& before, const ObjectRecord& after, const ObjectDelta& d) {
	State st;
	st.objects[before.rid] = before;
	if (d.transformCols != 0) {
		ObjectsTransformed ev;
		ev.columns = d.transformCols;
		ev.objects.push_back(after);
		st.apply(Event{0, 0, ev});
	}
	if (d.propertyCols != 0 || !d.props.empty()) {
		ObjectsPropertyChanged ev;
		ev.columns = d.propertyCols | (d.props.empty() ? 0u : col::kProps);
		ObjectRecord r = after;
		r.props = d.props;
		ev.objects.push_back(r);
		st.apply(Event{0, 0, ev});
	}
	return st.objects.at(before.rid);
}

} // namespace

TEST(state_diff_reports_each_column) {
	const ObjectRecord base = rec(1, 10, 15, 45);
	auto changed = [&](auto mutate) { ObjectRecord r = base; mutate(r); return diffObjects(base, r); };
	CHECK_EQ(changed([](ObjectRecord& r) { r.x = 16; }).transformCols, col::kX);
	CHECK_EQ(changed([](ObjectRecord& r) { r.y = 16; }).transformCols, col::kY);
	CHECK_EQ(changed([](ObjectRecord& r) { r.rotation = 90; }).transformCols, col::kRotation);
	CHECK_EQ(changed([](ObjectRecord& r) { r.scaleX = 2; }).transformCols, col::kScaleX);
	CHECK_EQ(changed([](ObjectRecord& r) { r.scaleY = 2; }).transformCols, col::kScaleY);
	CHECK_EQ(changed([](ObjectRecord& r) { r.flags = obj_flag::kFlipX; }).transformCols, col::kFlags);
	CHECK_EQ(changed([](ObjectRecord& r) { r.key = 11; }).propertyCols, col::kKey);
	CHECK_EQ(changed([](ObjectRecord& r) { r.zLayer = 2; }).propertyCols, col::kZLayer);
	CHECK_EQ(changed([](ObjectRecord& r) { r.zOrder = 2; }).propertyCols, col::kZOrder);
	CHECK_EQ(changed([](ObjectRecord& r) { r.colorBase = 2; }).propertyCols, col::kColorBase);
	CHECK_EQ(changed([](ObjectRecord& r) { r.colorDetail = 2; }).propertyCols, col::kColorDetail);
	CHECK(!diffObjects(base, base).any());
}

TEST(state_diff_compares_float_bits) {
	ObjectRecord a = rec(1, 1, 0.0f, 0.0f), b = a;
	b.x = -0.0f;  // equal as numbers, different as bits: the replay must reproduce the editor exactly
	CHECK_EQ(diffObjects(a, b).transformCols, col::kX);
	a.x = b.x = std::numeric_limits<float>::quiet_NaN();
	CHECK(!diffObjects(a, b).any());  // the same NaN pattern is "no change"
}

TEST(state_diff_props_add_change_remove) {
	ObjectRecord a = rec(1, 1, 0, 0), b = a;
	a.props = {Prop{10, std::int64_t{1}}, Prop{20, std::string("x")}, Prop{30, std::int64_t{5}}};
	b.props = {Prop{10, std::int64_t{2}}, Prop{30, std::int64_t{5}}, Prop{40, std::vector<std::int64_t>{1, 2}}};
	const ObjectDelta d = diffObjects(a, b);
	REQUIRE_EQ(d.props.size(), 3u);
	CHECK_EQ(d.props[0].key, 10u);
	CHECK(std::get<std::int64_t>(d.props[0].value) == 2);  // changed
	CHECK_EQ(d.props[1].key, 20u);
	CHECK(d.props[1].value.index() == 0);                    // removed
	CHECK_EQ(d.props[2].key, 40u);                           // added
	CHECK_EQ(d.transformCols | d.propertyCols, 0u);
	CHECK(exactlyEqual(applyDelta(a, b, d), b));
}

TEST(state_normalize_props) {
	std::vector<Prop> p = {Prop{5, std::int64_t{1}}, Prop{2, std::int64_t{2}}, Prop{5, std::int64_t{3}}, Prop{9, std::monostate{}}};
	CHECK(!propsAreNormalized(p));
	normalizeProps(p);
	REQUIRE_EQ(p.size(), 2u);
	CHECK_EQ(p[0].key, 2u);
	CHECK_EQ(p[1].key, 5u);
	CHECK_EQ(std::get<std::int64_t>(p[1].value), std::int64_t{3});  // the last duplicate wins
	CHECK(propsAreNormalized(p));
	std::vector<Prop> empty;
	normalizeProps(empty);
	CHECK(empty.empty());
}

TEST(state_diff_then_apply_reproduces_the_new_record) {
	Rng rng(0xD1FF);
	for (int iter = 0; iter < 3000; ++iter) {
		ObjectRecord a = gen::object(rng, 7, rng.chance(0.3) ? 1 : 0);
		ObjectRecord b = a;
		normalizeProps(a.props);
		b.props = a.props;
		const auto edits = 1 + rng.below(4);
		for (std::uint64_t e = 0; e < edits; ++e) {
			switch (rng.below(10)) {
				case 0: b.x = gen::floatOfKind(rng, static_cast<int>(rng.below(5))); break;
				case 1: b.y = gen::floatOfKind(rng, static_cast<int>(rng.below(5))); break;
				case 2: b.rotation = gen::floatOfKind(rng, static_cast<int>(rng.below(5))); break;
				case 3: b.scaleX = gen::floatOfKind(rng, 1); b.scaleY = gen::floatOfKind(rng, 1); break;
				case 4: b.flags ^= 3; break;
				case 5: b.zLayer = rng.range(-3, 5); b.zOrder = rng.range(-9, 9); break;
				case 6: b.colorBase = static_cast<std::uint32_t>(rng.range(0, 999)); break;
				case 7: b.key = 1 + static_cast<std::uint32_t>(rng.below(2200)); break;
				case 8: { std::vector<Prop> add = gen::props(rng, 3, true); for (Prop& p : add) b.props.push_back(std::move(p)); normalizeProps(b.props); break; }
				default: if (!b.props.empty()) b.props.erase(b.props.begin() + static_cast<std::ptrdiff_t>(rng.below(b.props.size()))); break;
			}
		}
		const ObjectDelta d = diffObjects(a, b);
		const ObjectRecord got = applyDelta(a, b, d);
		if (!exactlyEqual(got, b)) { th::report(__FILE__, __LINE__, "diff+apply did not reproduce the record, iteration " + std::to_string(iter)); return; }
		if (!d.any() && !exactlyEqual(a, b)) { th::report(__FILE__, __LINE__, "empty delta for different records, iteration " + std::to_string(iter)); return; }
	}
}

TEST(state_diff_settings) {
	std::map<std::string, std::string> before = {{"kA1", "1"}, {"kA2", "2"}, {"kA4", "4"}};
	std::vector<SettingEntry> after = {{"kA2", "2", false}, {"kA3", "3", false}, {"kA4", "44", false}};
	const auto d = diffSettings(before, after);
	REQUIRE_EQ(d.size(), 3u);
	CHECK_EQ(d[0].key, std::string("kA1"));
	CHECK(d[0].removed);
	CHECK_EQ(d[1].key, std::string("kA3"));
	CHECK_EQ(d[1].value, std::string("3"));
	CHECK(!d[1].removed);
	CHECK_EQ(d[2].key, std::string("kA4"));
	CHECK_EQ(d[2].value, std::string("44"));
	CHECK(diffSettings({}, {}).empty());
	CHECK(diffSettings(before, {{"kA1", "1", false}, {"kA2", "2", false}, {"kA4", "4", false}}).empty());
}

TEST(state_snapshot_round_trip) {
	Rng rng(77);
	State st;
	st.nextRid = 500;
	st.settings = {{"kA13", "0"}, {"kS38", "x"}};
	st.camera = CameraState{1, 2, 0.5f};
	st.selection = {3, 4};
	for (ObjectId id = 1; id <= 60; ++id) st.objects[id * 3] = gen::object(rng, id * 3, 0);
	const Snapshot snap = st.toSnapshot();
	const State back = State::fromSnapshot(snap);
	CHECK(exactlyEqual(back.toSnapshot(), snap));
	CHECK_EQ(back.nextRid, 500u);
	// objects come out sorted by rid (the object table stores rid deltas)
	for (std::size_t i = 1; i < snap.objects.size(); ++i) CHECK(snap.objects[i - 1].rid < snap.objects[i].rid);
}

TEST(state_from_snapshot_keeps_next_rid_above_every_object) {
	Snapshot s;
	s.nextRid = 3;
	s.objects.push_back(rec(10, 1, 0, 0));
	CHECK_EQ(State::fromSnapshot(s).nextRid, 11u);
}

TEST(state_matches_the_reference_model_on_scripted_sessions) {
	for (std::uint64_t seed = 1; seed <= 12; ++seed) {
		Rng rng(seed * 7919);
		sim::ScriptOptions o;
		o.sessions = 2;
		o.eventsPerSession = 160;
		o.cosmetic = (seed % 2) == 0;
		const sim::Script sc = sim::makeScript(rng, o);
		State prod;
		ref::State oracle;
		oracle.settings = {{"kA13", "0"}, {"kS38", "1_40_2_125|2_0"}, {"kA6", "0"}};
		prod.settings = oracle.settings;
		for (const sim::Step& s : sc.steps) {
			if (s.isKeyframe) {
				// at every keyframe the snapshot (built from the reference) equals the production state
				if (!exactlyEqual(prod.toSnapshot(), s.snapshot)) { th::report(__FILE__, __LINE__, "state != keyframe snapshot, seed " + std::to_string(seed)); return; }
				if (!exactlyEqual(State::fromSnapshot(s.snapshot).toSnapshot(), s.snapshot)) { th::report(__FILE__, __LINE__, "fromSnapshot not faithful, seed " + std::to_string(seed)); return; }
				continue;
			}
			prod.apply(s.event);
			oracle.apply(s.event);
		}
		CHECK(exactlyEqual(prod.toSnapshot(), oracle.toSnapshot()));
		CHECK(exactlyEqual(prod.toSnapshot(), sc.finalState.toSnapshot()));
	}
}
