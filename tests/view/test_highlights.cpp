// Phase 5 tests: change highlights (src/core/view/highlights.*).
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include "harness.hpp"
#include "rng.hpp"
#include "core/view/highlights.hpp"
#include "core/view/metrics.hpp"

using namespace ltl::view;
namespace rp = ltl::replay;
using ltl::gdtl::ObjectId;
using ltl::gdtl::ObjectRecord;

namespace {

ObjectRecord rec(ObjectId rid, float x, float y) {
	ObjectRecord r;
	r.rid = rid;
	r.key = 1;
	r.x = x;
	r.y = y;
	return r;
}

struct Hl {
	HighlightConfig cfg;
	HighlightTracker tr;
	BlockMetrics metrics;
	ltl::gdtl::State st;
	rp::ChangeSet cs;
	Rect relevant{-1000, -1000, 1000, 1000};
	Vec2 centre{0, 0};
	double now = 5000.0;
	std::vector<HighlightQuad> quads;

	explicit Hl(HighlightConfig c = {}) : cfg(c), tr(c) {}

	void add(const ObjectRecord& r, std::uint8_t flags) {
		st.objects[r.rid] = r;
		cs.changed.push_back(rp::ObjectChange{r.rid, flags});
	}
	void remove(const ObjectRecord& r) { cs.removed.push_back(r); }
	void note() {
		tr.note(cs, st, metrics, now, relevant, centre);
		cs.clear();
	}
	const std::vector<HighlightQuad>& emit(double zoom = 1.0) {
		tr.emit(now, zoom, quads);
		return quads;
	}
};

bool near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) <= eps; }

} // namespace

TEST(every_kind_of_change_has_its_own_colour) {
	const HighlightKind kinds[] = {HighlightKind::Created, HighlightKind::Pasted, HighlightKind::Duplicated, HighlightKind::Modified, HighlightKind::Removed};
	for (std::size_t i = 0; i < 5; ++i)
		for (std::size_t j = i + 1; j < 5; ++j) CHECK(!(highlightColor(kinds[i]) == highlightColor(kinds[j])));
	// green, blue, violet, amber, red: the dominant channel says it
	CHECK(highlightColor(HighlightKind::Created).g > highlightColor(HighlightKind::Created).r);
	CHECK(highlightColor(HighlightKind::Pasted).b > highlightColor(HighlightKind::Pasted).r);
	CHECK(highlightColor(HighlightKind::Removed).r > 200 && highlightColor(HighlightKind::Removed).g < 120);
	CHECK(highlightColor(HighlightKind::Modified).r > 200 && highlightColor(HighlightKind::Modified).g > 150);
}

TEST(the_kind_of_the_change_picks_the_colour) {
	Hl h;
	h.add(rec(1, 0, 0), rp::change::Created);
	h.add(rec(2, 100, 0), rp::change::Created | rp::change::Pasted);
	h.add(rec(3, 200, 0), rp::change::Created | rp::change::Duplicated);
	h.add(rec(4, 300, 0), rp::change::Transformed);
	h.add(rec(5, 400, 0), rp::change::PropsChanged);
	h.remove(rec(6, 500, 0));
	h.note();
	const auto& q = h.emit();
	REQUIRE_EQ(q.size(), 6u);
	auto colourAt = [&](float x) {
		for (const HighlightQuad& hq : q)
			if (hq.x == x) return hq.color;
		return Rgb{1, 2, 3};
	};
	CHECK(colourAt(0) == highlightColor(HighlightKind::Created));
	CHECK(colourAt(100) == highlightColor(HighlightKind::Pasted));
	CHECK(colourAt(200) == highlightColor(HighlightKind::Duplicated));
	CHECK(colourAt(300) == highlightColor(HighlightKind::Modified));
	CHECK(colourAt(400) == highlightColor(HighlightKind::Modified));
	CHECK(colourAt(500) == highlightColor(HighlightKind::Removed));  // a ghost where the object was
}

TEST(a_highlight_fades_to_nothing_over_its_duration_in_real_time) {
	Hl h;
	h.add(rec(1, 10, 20), rp::change::Created);
	h.note();
	CHECK_EQ(h.emit().size(), 1u);
	CHECK(near(h.quads[0].alpha, h.cfg.peakAlpha));
	h.now += 350.0;  // half way: (1 - 0.5)^2 of the peak
	CHECK(near(h.emit()[0].alpha, h.cfg.peakAlpha * 0.25));
	h.now += 349.0;
	CHECK(h.emit()[0].alpha > 0.0f);
	h.now += 1.0;  // the duration is over
	CHECK(h.emit().empty());
	CHECK_EQ(h.tr.active(), 0u);
}

TEST(a_quad_covers_the_object_and_is_never_smaller_than_the_minimum_on_screen) {
	Hl h;
	ObjectRecord r = rec(1, 50, 60);
	r.scaleX = 2.0f;
	r.scaleY = 0.5f;
	r.rotation = 30.0f;
	h.add(r, rp::change::Created);
	h.note();
	const HighlightQuad a = h.emit(1.0)[0];
	CHECK(near(a.x, 50) && near(a.y, 60));
	CHECK(near(a.w, 62.0) && near(a.h, 17.0));  // 60 x 15, a little bigger so the outline shows
	CHECK(near(a.rotation, 30.0));
	const HighlightQuad b = h.emit(0.05)[0];  // zoomed far out: 4 points are 80 units
	CHECK(near(b.w, 80.0) && near(b.h, 80.0));
	const HighlightQuad c = h.emit(0.0)[0];  // an impossible zoom does not divide by zero
	CHECK(std::isfinite(c.w) && c.w >= 4.0f);
}

TEST(only_changes_near_the_view_are_kept) {
	Hl h;
	h.relevant = Rect{0, 0, 400, 300};
	h.add(rec(1, 200, 150), rp::change::Created);   // inside
	h.add(rec(2, 5000, 150), rp::change::Created);  // far away
	h.add(rec(3, 420, 150), rp::change::Created);   // just outside, but its box (30 wide) reaches in
	h.add(rec(4, 470, 150), rp::change::Created);   // a little farther
	h.note();
	std::set<float> xs;
	for (const HighlightQuad& q : h.emit()) xs.insert(q.x);
	CHECK(xs.count(200) == 1u && xs.count(420) == 1u);
	CHECK(xs.count(5000) == 0u && xs.count(470) == 0u);
}

TEST(an_object_noted_again_replaces_its_older_highlight_and_starts_the_fade_over) {
	Hl h;
	h.add(rec(1, 0, 0), rp::change::Created);
	h.note();
	h.now += 500.0;
	h.add(rec(1, 40, 0), rp::change::Transformed);  // moved while still lit
	h.note();
	CHECK_EQ(h.tr.active(), 1u);
	const auto& q = h.emit();
	REQUIRE_EQ(q.size(), 1u);
	CHECK(near(q[0].x, 40));
	CHECK(q[0].color == highlightColor(HighlightKind::Modified));
	CHECK(near(q[0].alpha, h.cfg.peakAlpha));  // the fade started again
}

TEST(when_more_arrive_at_once_than_fit_the_nearest_to_the_camera_are_kept) {
	HighlightConfig cfg;
	cfg.maxActive = 50;
	Hl h(cfg);
	h.relevant = Rect{-1e6, -1e6, 1e6, 1e6};
	for (ObjectId i = 1; i <= 800; ++i) h.add(rec(i, static_cast<float>(i) * 10.0f, 0), rp::change::Created);
	h.note();
	CHECK_EQ(h.tr.active(), 50u);
	float farthest = 0;
	for (const HighlightQuad& q : h.emit()) farthest = (std::max)(farthest, q.x);
	CHECK(farthest <= 500.0f);  // the 50 nearest to the origin are x = 10 .. 500
	// the next frame's arrivals push the oldest out
	h.now += 16.0;
	for (ObjectId i = 1000; i < 1010; ++i) h.add(rec(i, 0, 0), rp::change::Created);
	h.note();
	CHECK_EQ(h.tr.active(), 50u);
	std::size_t atOrigin = 0;
	for (const HighlightQuad& q : h.emit()) atOrigin += q.x == 0.0f ? 1u : 0u;
	CHECK_EQ(atOrigin, 10u);
}

TEST(a_jump_in_the_recording_clears_the_highlights_and_lights_nothing) {
	Hl h;
	h.add(rec(1, 0, 0), rp::change::Created);
	h.note();
	CHECK_EQ(h.tr.active(), 1u);
	h.add(rec(2, 10, 0), rp::change::Created);
	h.cs.rebuild = true;
	h.note();
	CHECK_EQ(h.tr.active(), 0u);
	CHECK(h.emit().empty());
}

TEST(a_mass_transform_is_not_highlighted_but_a_mass_paste_is_sampled_over_its_whole_length) {
	HighlightConfig cfg;
	cfg.maxScan = 1000;
	cfg.maxActive = 5000;
	Hl h(cfg);
	h.relevant = Rect{-1e7, -1e7, 1e7, 1e7};
	for (ObjectId i = 1; i <= 20000; ++i) h.add(rec(i, static_cast<float>(i), 0), rp::change::Transformed);
	h.note();
	CHECK_EQ(h.tr.active(), 0u);  // select all, move: the picture is the highlight

	Hl p(cfg);
	p.relevant = Rect{-1e7, -1e7, 1e7, 1e7};
	for (ObjectId i = 1; i <= 20000; ++i) p.add(rec(i, static_cast<float>(i), 0), rp::change::Created | rp::change::Pasted);
	p.note();
	CHECK(p.tr.active() >= 900u && p.tr.active() <= 1000u);  // at most maxScan looked at
	float lo = 1e9f, hi = -1e9f;
	for (const HighlightQuad& q : p.emit()) {
		lo = (std::min)(lo, q.x);
		hi = (std::max)(hi, q.x);
	}
	CHECK(lo < 1000.0f && hi > 19000.0f);  // from the beginning to the end of the paste, not only its first thousand objects

	// and where the camera is looking at the END of the paste, that is what lights up
	Hl t(cfg);
	t.relevant = Rect{19000, -100, 20100, 100};
	for (ObjectId i = 1; i <= 20000; ++i) t.add(rec(i, static_cast<float>(i), 0), rp::change::Created);
	t.note();
	CHECK(t.tr.active() > 30u);
}

TEST(a_mass_delete_is_sampled_the_same_way) {
	HighlightConfig cfg;
	cfg.maxScan = 500;
	cfg.maxActive = 5000;
	Hl h(cfg);
	h.relevant = Rect{-1e7, -1e7, 1e7, 1e7};
	for (ObjectId i = 1; i <= 10000; ++i) h.remove(rec(i, static_cast<float>(i), 0));
	h.note();
	CHECK(h.tr.active() > 400u && h.tr.active() <= 500u);
	float hi = -1.0f;
	for (const HighlightQuad& q : h.emit()) hi = (std::max)(hi, q.x);
	CHECK(hi > 9000.0f);
}

TEST(a_disabled_tracker_does_nothing_and_disabling_clears_what_is_lit) {
	Hl h;
	h.add(rec(1, 0, 0), rp::change::Created);
	h.note();
	CHECK_EQ(h.tr.active(), 1u);
	HighlightConfig off = h.cfg;
	off.enabled = false;
	h.tr.setConfig(off);
	CHECK_EQ(h.tr.active(), 0u);
	h.add(rec(2, 0, 0), rp::change::Created);
	h.note();
	CHECK_EQ(h.tr.active(), 0u);
	CHECK(h.emit().empty());
}

TEST(lowering_the_limit_drops_the_oldest) {
	Hl h;
	for (ObjectId i = 1; i <= 10; ++i) {
		h.add(rec(i, static_cast<float>(i), 0), rp::change::Created);
		h.note();
		h.now += 1.0;
	}
	HighlightConfig c = h.cfg;
	c.maxActive = 3;
	h.tr.setConfig(c);
	CHECK_EQ(h.tr.active(), 3u);
	std::set<float> xs;
	for (const HighlightQuad& q : h.emit()) xs.insert(q.x);
	CHECK(xs == (std::set<float>{8, 9, 10}));
}

TEST(impossible_objects_and_missing_records_are_ignored) {
	Hl h;
	const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
	h.add(rec(1, nan, 0), rp::change::Created);
	h.add(rec(2, 0, inf), rp::change::Created);
	ObjectRecord r = rec(3, 0, 0);
	r.scaleX = nan;
	h.add(r, rp::change::Created);
	h.cs.changed.push_back(rp::ObjectChange{99, rp::change::Created});  // changed, but not in the state (deleted later)
	h.remove(rec(4, nan, 0));
	h.add(rec(5, 7, 7), rp::change::Created);
	h.note();
	CHECK_EQ(h.tr.active(), 1u);
	CHECK(near(h.emit()[0].x, 7));
}

TEST(a_huge_object_does_not_make_an_endless_quad) {
	Hl h;
	ObjectRecord r = rec(1, 0, 0);
	r.scaleX = 1e30f;
	h.add(r, rp::change::Created);
	h.note();
	const auto& q = h.emit();
	REQUIRE_EQ(q.size(), 1u);
	CHECK(std::isfinite(q[0].w) && q[0].w <= 1.0e7f + 3.0f);
}

TEST(the_work_per_frame_and_the_list_stay_bounded_whatever_the_edits) {
	for (int seed = 1; seed <= 20; ++seed) {
		Rng rng(static_cast<std::uint64_t>(seed) * 31337);
		HighlightConfig cfg;
		cfg.maxActive = static_cast<std::size_t>(rng.range(1, 200));
		cfg.maxScan = static_cast<std::size_t>(rng.range(1, 3000));
		cfg.durationMs = 200.0 + static_cast<double>(rng.below(1000));
		Hl h(cfg);
		bool bad = false;
		ObjectId next = 1;
		for (int frame = 0; frame < 120 && !bad; ++frame) {
			h.relevant = Rect::around(Vec2{static_cast<double>(rng.below(4000)), 0}, 400, 300);
			h.centre = h.relevant.center();
			const auto n = rng.chance(0.1) ? 5000 + rng.below(20000) : rng.below(60);
			for (std::uint64_t i = 0; i < n; ++i) {
				const std::uint8_t flags = rng.chance(0.4) ? static_cast<std::uint8_t>(rp::change::Created | (rng.chance(0.3) ? rp::change::Pasted : 0)) : rp::change::Transformed;
				if (rng.chance(0.1) && !h.st.objects.empty()) h.remove(h.st.objects.begin()->second);
				h.add(rec(next++, static_cast<float>(rng.below(4000)), static_cast<float>(rng.below(300))), flags);
			}
			if (rng.chance(0.05)) h.cs.rebuild = true;
			h.note();
			h.now += static_cast<double>(rng.below(100));
			for (const HighlightQuad& q : h.emit(0.02 + static_cast<double>(rng.below(1000)) / 500.0)) {
				if (!(q.alpha >= 0.0f && q.alpha <= static_cast<float>(cfg.peakAlpha) + 1e-6f && std::isfinite(q.x) && std::isfinite(q.w) && q.w > 0.0f)) bad = true;
			}
			if (h.tr.active() > cfg.maxActive) bad = true;
			h.st.objects.clear();  // the records of the earlier frames are not needed any more
		}
		CHECK(!bad);
	}
}
