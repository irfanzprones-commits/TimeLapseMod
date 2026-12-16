#include "core/view/synthetic.hpp"

#include <algorithm>
#include <vector>
#include "core/gdtl/model.hpp"
#include "core/gdtl/state.hpp"
#include "core/gdtl/writer.hpp"

namespace ltl::view::synthetic {

namespace {

// A small deterministic generator (SplitMix64): the same seed gives the same recording on every compiler.
class Rng {
public:
	explicit Rng(std::uint64_t seed) : s_(seed) {}
	std::uint64_t next() {
		std::uint64_t z = (s_ += 0x9E3779B97F4A7C15ull);
		z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
		z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
		return z ^ (z >> 31);
	}
	std::uint64_t below(std::uint64_t n) { return n == 0 ? 0 : next() % n; }
	std::int64_t range(std::int64_t lo, std::int64_t hi) { return lo + static_cast<std::int64_t>(below(static_cast<std::uint64_t>(hi - lo + 1))); }
	bool chance(double p) { return static_cast<double>(next() >> 11) / 9007199254740992.0 < p; }

private:
	std::uint64_t s_;
};

gdtl::ObjectRecord makeObject(Rng& rng, gdtl::ObjectId rid, float x, float y) {
	static const std::uint32_t common[] = {1, 1, 1, 1, 8, 8, 9, 35, 36, 83, 1, 1, 7, 6};
	gdtl::ObjectRecord o;
	o.rid = rid;
	o.key = rng.chance(0.93) ? common[rng.below(sizeof(common) / sizeof(common[0]))] : 1 + static_cast<std::uint32_t>(rng.below(2200));
	o.x = x;
	o.y = y;
	if (rng.chance(0.08)) o.rotation = 90.0f * static_cast<float>(rng.below(4));
	if (rng.chance(0.02)) o.flags = gdtl::obj_flag::kFlipX;
	if (rng.chance(0.05)) o.zOrder = static_cast<std::int32_t>(rng.range(-5, 5));
	if (rng.chance(0.06)) o.colorBase = static_cast<std::uint32_t>(rng.range(1, 30));
	return o;
}

} // namespace

Result<Made> generate(const Spec& sp) {
	Rng rng(sp.seed);
	Made out;
	out.file = std::make_shared<gdtl::MemoryFileState>();

	gdtl::HeaderInfo header;
	header.gdVersion = 2091;
	header.createdUnixMs = 1'700'000'000'000ull + sp.seed;
	for (auto& b : header.id) b = static_cast<ltl::Byte>(rng.next());
	for (auto& b : header.fingerprint) b = static_cast<ltl::Byte>(rng.next());
	header.id[6] = static_cast<ltl::Byte>((header.id[6] & 0x0F) | 0x40);  // a UUID v4
	header.id[8] = static_cast<ltl::Byte>((header.id[8] & 0x3F) | 0x80);
	header.tags.setString(gdtl::meta_tag::kLevelName, "Synthetic level (" + std::to_string(sp.objects) + " objects)");
	header.tags.setString(gdtl::meta_tag::kModVersion, "synthetic");
	header.tags.setString(gdtl::meta_tag::kPlatform, "windows");

	LTL_ASSIGN(auto writer, gdtl::Writer::create(std::make_unique<gdtl::MemoryFile>(out.file), header, {}));
	gdtl::Writer& w = *writer;

	gdtl::State st;
	st.settings = {{"kA13", "0"}, {"kS38", "1_40_2_125|2_0"}};
	std::vector<gdtl::ObjectId> rids;
	rids.reserve(sp.objects);
	float colX = 15.0f;
	const std::size_t rows = sp.rows == 0 ? 1 : sp.rows;
	for (std::size_t i = 0; i < sp.objects; ++i) {
		if (i % rows == 0) colX += rng.chance(0.15) ? 30.0f * static_cast<float>(1 + rng.below(6)) : 30.0f;
		gdtl::ObjectRecord o = makeObject(rng, static_cast<gdtl::ObjectId>(i + 1), colX, 15.0f + 30.0f * static_cast<float>(i % rows));
		st.objects[o.rid] = o;
		rids.push_back(o.rid);
	}
	st.nextRid = static_cast<gdtl::ObjectId>(sp.objects + 1);

	std::uint64_t actionId = 0;
	auto put = [&](gdtl::TimeMs t, gdtl::EventPayload p) -> Result<void> {
		gdtl::Event e{t, ++actionId, std::move(p)};
		LTL_TRY(w.appendEvent(e));
		st.apply(e);
		++out.events;
		return {};
	};
	auto keyframe = [&](gdtl::TimeMs t, gdtl::KeyframeReason r) -> Result<void> {
		LTL_TRY(w.appendKeyframe(t, r, st.toSnapshot()));
		++out.keyframes;
		return {};
	};

	gdtl::SessionStart ss;
	ss.wallClockUnixMs = 1'700'000'000'000 + static_cast<std::int64_t>(sp.seed);
	ss.utcOffsetMinutes = 0;
	ss.gdVersion = 2091;
	ss.modVersion = "synthetic";
	LTL_TRY(put(0, ss));
	LTL_TRY(keyframe(0, gdtl::KeyframeReason::SessionStart));

	gdtl::TimeMs t = 0;
	for (std::uint32_t i = 0; i < sp.events; ++i) {
		t += rng.chance(0.03) ? 3000 + rng.below(90000) : rng.below(900);
		auto roll = rng.below(10000);
		if (sp.selectAllAt != 0 && i + 1 == sp.selectAllAt) roll = 0;
		if (roll < 5500 && !rids.empty()) {  // move a few objects (now and then "select all and move")
			gdtl::ObjectsTransformed m;
			m.columns = gdtl::col::kX | gdtl::col::kY;
			const bool all = (sp.selectAllMoves && roll < 3) || (sp.selectAllAt != 0 && i + 1 == sp.selectAllAt);
			const std::size_t n = all ? rids.size() : 1 + rng.below(12);
			for (std::size_t k = 0; k < n; ++k) {
				gdtl::ObjectRecord r;
				r.rid = all ? rids[k] : rids[rng.below(rids.size())];
				if (!all && std::any_of(m.objects.begin(), m.objects.end(), [&](const gdtl::ObjectRecord& o) { return o.rid == r.rid; })) continue;
				const auto found = st.objects.find(r.rid);
				if (found == st.objects.end()) continue;
				r.x = found->second.x + 30.0f * static_cast<float>(rng.range(-4, 4));
				r.y = found->second.y + 30.0f * static_cast<float>(rng.range(-2, 2));
				m.objects.push_back(r);
			}
			if (!m.objects.empty()) LTL_TRY(put(t, std::move(m)));
		} else if (roll < 7500) {  // place or paste objects
			gdtl::ObjectsCreated c;
			const bool paste = sp.pastes && roll >= 7496;
			c.origin = paste ? gdtl::CreateOrigin::Pasted : gdtl::CreateOrigin::Placed;
			const std::size_t n = paste ? 200 + rng.below(1800) : 1 + rng.below(4);
			const float baseX = rids.empty() ? 15.0f : st.objects.at(rids[rng.below(rids.size())]).x;
			for (std::size_t k = 0; k < n; ++k) {
				gdtl::ObjectRecord r = makeObject(rng, st.nextRid + k, baseX + 30.0f * static_cast<float>(k / 7), 15.0f + 30.0f * static_cast<float>(k % 7));
				c.objects.push_back(r);
				rids.push_back(r.rid);
			}
			LTL_TRY(put(t, std::move(c)));
		} else if (roll < 9300 && rids.size() > 8) {  // delete a few
			gdtl::ObjectsDeleted d;
			for (auto n = 1 + rng.below(8); n > 0; --n) {
				const std::size_t ix = rng.below(rids.size());
				d.ids.push_back(rids[ix]);
				rids[ix] = rids.back();
				rids.pop_back();
			}
			LTL_TRY(put(t, std::move(d)));
		} else if (!rids.empty()) {  // recolour a few
			gdtl::ObjectsPropertyChanged p;
			p.columns = gdtl::col::kColorBase;
			for (auto n = 1 + rng.below(5); n > 0; --n) {
				gdtl::ObjectRecord r;
				r.rid = rids[rng.below(rids.size())];
				if (std::any_of(p.objects.begin(), p.objects.end(), [&](const gdtl::ObjectRecord& o) { return o.rid == r.rid; })) continue;
				r.colorBase = static_cast<std::uint32_t>(1 + rng.below(999));
				p.objects.push_back(r);
			}
			LTL_TRY(put(t, std::move(p)));
		}
		if (sp.keyframeEvery > 0 && (i + 1) % sp.keyframeEvery == 0) LTL_TRY(keyframe(t, gdtl::KeyframeReason::Interval));
	}
	LTL_TRY(keyframe(t + 5, gdtl::KeyframeReason::SessionEnd));
	LTL_TRY(put(t + 5, gdtl::SessionEnd{ss.wallClockUnixMs + static_cast<std::int64_t>(t), gdtl::SessionEndReason::SavedAndExited}));
	LTL_TRY(w.close());
	out.objectsAtEnd = st.objects.size();
	out.bytes = out.file->data.size();
	return out;
}

} // namespace ltl::view::synthetic
