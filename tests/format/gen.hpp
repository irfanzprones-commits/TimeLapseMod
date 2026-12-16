// Random data generators for the format tests. They deliberately cover the awkward float classes:
// grid-aligned values, short decimals, arbitrary floats, random bit patterns (NaN, inf, denormals)
// and the special values (-0.0, FLT_MAX, ...), because the coordinate codec must be exact for all.
#pragma once
#include <bit>
#include <cfloat>
#include <limits>
#include <string>
#include <vector>
#include "core/gdtl/model.hpp"
#include "rng.hpp"

namespace gen {
using namespace ltl::gdtl;

inline float floatOfKind(Rng& r, int kind) {
	switch (kind) {
		case 0: return 15.0f + 30.0f * static_cast<float>(r.below(4000));                 // grid aligned
		case 1: return static_cast<float>(r.range(-3000000, 3000000)) / 1000.0f;            // up to 3 decimals
		case 2: return static_cast<float>(r.range(-100000, 100000)) + static_cast<float>(r.u32() >> 8) / 16777216.0f;  // arbitrary
		case 3: return std::bit_cast<float>(r.u32());                                       // any bit pattern
		default: {
			static const float specials[] = {0.0f, -0.0f, 1.0f, -1.0f, 0.001f, 0.0005f, FLT_MAX, -FLT_MAX, FLT_MIN, FLT_TRUE_MIN,
				std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(),
				8999999999999.0f, 9000000000000.0f, 1e13f, 123456.789f, 0.1f, 0.2f, 0.3f};
			return specials[r.below(sizeof(specials) / sizeof(specials[0]))];
		}
	}
}

inline PropValue propValue(Rng& r) {
	switch (r.below(5)) {
		case 0: return std::monostate{};
		case 1: return static_cast<std::int64_t>(static_cast<std::int64_t>(r.next()) >> r.below(60));
		case 2: return floatOfKind(r, static_cast<int>(r.below(5)));
		case 3: { std::string s; for (auto n = r.below(20); n > 0; --n) s.push_back(static_cast<char>(r.below(256))); return s; }
		default: { std::vector<std::int64_t> v; for (auto n = r.below(8); n > 0; --n) v.push_back(r.range(-50, 5000)); return v; }
	}
}

inline std::vector<Prop> props(Rng& r, std::size_t maxCount, bool allowRemoved) {
	std::vector<Prop> out;
	std::uint32_t key = 1 + static_cast<std::uint32_t>(r.below(10));
	for (auto n = r.below(maxCount + 1); n > 0; --n) {
		PropValue v = propValue(r);
		if (!allowRemoved && v.index() == 0) v = std::int64_t{1};
		out.push_back(Prop{key, std::move(v)});
		key += 1 + static_cast<std::uint32_t>(r.below(60));
	}
	return out;
}

// `style`: 0 = typical level objects (mostly defaults, grid positions), 1 = everything random.
inline ObjectRecord object(Rng& r, ObjectId rid, int style = 0) {
	ObjectRecord o;
	o.rid = rid;
	o.key = 1 + static_cast<std::uint32_t>(r.below(2200));
	if (style == 0) {
		o.x = floatOfKind(r, r.chance(0.9) ? 0 : 1);
		o.y = floatOfKind(r, r.chance(0.9) ? 0 : 1) / 8.0f;
		if (r.chance(0.12)) o.rotation = static_cast<float>(15 * r.range(0, 23));
		if (r.chance(0.05)) { o.scaleX = 0.5f + static_cast<float>(r.below(8)) * 0.25f; o.scaleY = o.scaleX; }
		if (r.chance(0.1)) o.flags = static_cast<std::uint32_t>(r.below(4));
		if (r.chance(0.2)) o.zLayer = r.range(-3, 5);
		if (r.chance(0.2)) o.zOrder = r.range(-20, 20);
		if (r.chance(0.3)) o.colorBase = static_cast<std::uint32_t>(r.range(1, 999));
		if (r.chance(0.1)) o.colorDetail = static_cast<std::uint32_t>(r.range(1, 999));
		o.props = props(r, r.chance(0.3) ? 4 : 0, false);
	} else {
		o.x = floatOfKind(r, static_cast<int>(r.below(5)));
		o.y = floatOfKind(r, static_cast<int>(r.below(5)));
		o.rotation = floatOfKind(r, static_cast<int>(r.below(5)));
		o.scaleX = floatOfKind(r, static_cast<int>(r.below(5)));
		o.scaleY = floatOfKind(r, static_cast<int>(r.below(5)));
		o.flags = r.u32();
		o.zLayer = static_cast<std::int32_t>(r.u32());
		o.zOrder = static_cast<std::int32_t>(r.u32());
		o.colorBase = r.u32();
		o.colorDetail = r.u32();
		o.key = r.u32();
		o.props = props(r, 5, true);
	}
	return o;
}

inline std::vector<ObjectRecord> objects(Rng& r, std::size_t n, int style = 0, ObjectId firstRid = 1) {
	std::vector<ObjectRecord> v;
	v.reserve(n);
	ObjectId rid = firstRid;
	for (std::size_t i = 0; i < n; ++i) {
		rid += (style == 0 || r.chance(0.8)) ? 1 : r.below(1000);
		v.push_back(object(r, rid, style));
	}
	return v;
}

// Objects the way a level is actually built: left to right in columns, a handful of object types
// dominating, mostly default rotation/scale/z, a few grouped or recoloured objects.
inline std::vector<ObjectRecord> levelLike(Rng& r, std::size_t n) {
	static const std::uint32_t common[] = {1, 1, 1, 1, 8, 8, 9, 35, 36, 83, 1, 1, 7, 6};
	std::vector<ObjectRecord> v;
	v.reserve(n);
	float colX = 15.0f;
	for (std::size_t i = 0; i < n; ++i) {
		ObjectRecord o;
		o.rid = i + 1;
		o.key = r.chance(0.93) ? common[r.below(sizeof(common) / sizeof(common[0]))] : 1 + static_cast<std::uint32_t>(r.below(2200));
		if (i % 7 == 0) colX += r.chance(0.15) ? 30.0f * static_cast<float>(1 + r.below(6)) : 30.0f;
		o.x = colX;
		o.y = 15.0f + 30.0f * static_cast<float>(i % 7);
		if (r.chance(0.08)) o.rotation = 90.0f * static_cast<float>(r.below(4));
		if (r.chance(0.02)) o.flags = 1;
		if (r.chance(0.05)) o.zOrder = r.range(-5, 5);
		if (r.chance(0.06)) o.colorBase = static_cast<std::uint32_t>(r.range(1, 30));
		if (r.chance(0.07)) o.props.push_back(Prop{57, std::vector<std::int64_t>{r.range(1, 40), r.range(1, 40)}});
		v.push_back(std::move(o));
	}
	return v;
}

inline std::string text(Rng& r, std::size_t maxLen) {
	std::string s;
	for (auto n = r.below(maxLen + 1); n > 0; --n) s.push_back(static_cast<char>('a' + r.below(26)));
	return s;
}
} // namespace gen
