// Phase 2 tests: GD save-string <-> recording model conversion (src/core/rec/save_string.*).
#include <cmath>
#include <string>
#include "core/rec/save_string.hpp"
#include "gen.hpp"
#include "harness.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace ltl::rec;

namespace {

const Prop* findProp(const ObjectRecord& r, std::uint32_t key) {
	for (const Prop& p : r.props)
		if (p.key == key) return &p;
	return nullptr;
}

ObjectRecord mustParse(std::string_view s, ParseStats* st = nullptr) {
	auto r = parseObjectString(s, st);
	if (!r) {
		th::report(__FILE__, __LINE__, "parseObjectString failed: " + describe(r.error()) + " for: " + std::string(s));
		throw th::RequireFailed{};
	}
	return std::move(*r);
}

} // namespace

TEST(save_string_parses_the_first_class_columns) {
	ParseStats st;
	const ObjectRecord r = mustParse("1,1,2,495.5,3,-105,4,1,5,1,6,45,21,3,22,4,24,2,25,-3,32,1.5;", &st);
	CHECK_EQ(r.key, 1u);
	CHECK_EQ(r.x, 495.5f);
	CHECK_EQ(r.y, -105.0f);
	CHECK_EQ(r.rotation, 45.0f);
	CHECK_EQ(r.flags, obj_flag::kFlipX | obj_flag::kFlipY);
	CHECK_EQ(r.colorBase, 3u);
	CHECK_EQ(r.colorDetail, 4u);
	CHECK_EQ(r.zLayer, 2);
	CHECK_EQ(r.zOrder, -3);
	CHECK_EQ(r.scaleX, 1.5f);  // key 32 is the uniform scale
	CHECK_EQ(r.scaleY, 1.5f);
	CHECK(r.props.empty());
	CHECK_EQ(st.droppedPairs, 0u);
}

TEST(save_string_scale_keys_128_129_win_over_32) {
	ObjectRecord r = mustParse("1,10,2,0,3,0,32,2,128,3,129,4");
	CHECK_EQ(r.scaleX, 3.0f);
	CHECK_EQ(r.scaleY, 4.0f);
	r = mustParse("1,10,2,0,3,0,128,3");
	CHECK_EQ(r.scaleX, 3.0f);
	CHECK_EQ(r.scaleY, 1.0f);
	r = mustParse("1,10,2,0,3,0");
	CHECK_EQ(r.scaleX, 1.0f);
	CHECK_EQ(r.scaleY, 1.0f);
}

TEST(save_string_everything_else_becomes_a_typed_property) {
	const ObjectRecord r = mustParse("1,901,2,10,3,20,57,1.2.3,51,7,10,0.5,20,-1,31,YWJj,96,1,7,0.25,35,0.5000");
	const Prop* groups = findProp(r, 57);
	REQUIRE(groups != nullptr);
	REQUIRE(std::holds_alternative<std::vector<std::int64_t>>(groups->value));
	CHECK_EQ(std::get<std::vector<std::int64_t>>(groups->value).size(), 3u);
	const Prop* target = findProp(r, 51);
	REQUIRE(target != nullptr);
	REQUIRE(std::holds_alternative<std::int64_t>(target->value));
	CHECK_EQ(std::get<std::int64_t>(target->value), std::int64_t{7});
	const Prop* dur = findProp(r, 10);
	REQUIRE(dur != nullptr);
	REQUIRE(std::holds_alternative<std::string>(dur->value));  // floats stay verbatim text: lossless by construction
	CHECK_EQ(std::get<std::string>(dur->value), std::string("0.5"));
	const Prop* neg = findProp(r, 20);
	REQUIRE(neg != nullptr);
	CHECK_EQ(std::get<std::int64_t>(neg->value), std::int64_t{-1});
	const Prop* b64 = findProp(r, 31);
	REQUIRE(b64 != nullptr);
	CHECK_EQ(std::get<std::string>(b64->value), std::string("YWJj"));
	// "0.5000" is not canonical: it must not be turned into a number, or the text would change
	const Prop* odd = findProp(r, 35);
	REQUIRE(odd != nullptr);
	CHECK_EQ(std::get<std::string>(odd->value), std::string("0.5000"));
	for (std::size_t i = 1; i < r.props.size(); ++i) CHECK(r.props[i - 1].key < r.props[i].key);  // sorted, unique
}

TEST(save_string_non_canonical_integers_stay_text) {
	const ObjectRecord r = mustParse("1,1,2,0,3,0,40,007,41,+5,42,-0,43,5 ,44,0,45,-12");
	CHECK(std::holds_alternative<std::string>(findProp(r, 40)->value));
	CHECK(std::holds_alternative<std::string>(findProp(r, 41)->value));
	CHECK(std::holds_alternative<std::string>(findProp(r, 42)->value));
	CHECK(std::holds_alternative<std::string>(findProp(r, 43)->value));
	CHECK(std::holds_alternative<std::int64_t>(findProp(r, 44)->value));
	CHECK(std::holds_alternative<std::int64_t>(findProp(r, 45)->value));
}

TEST(save_string_group_list_that_is_not_canonical_stays_text) {
	const ObjectRecord r = mustParse("1,1,2,0,3,0,57,1.02.3");
	REQUIRE(findProp(r, 57) != nullptr);
	CHECK(std::holds_alternative<std::string>(findProp(r, 57)->value));
	const ObjectRecord one = mustParse("1,1,2,0,3,0,57,12");
	REQUIRE(std::holds_alternative<std::vector<std::int64_t>>(findProp(one, 57)->value));
	CHECK_EQ(std::get<std::vector<std::int64_t>>(findProp(one, 57)->value).size(), 1u);
}

TEST(save_string_duplicate_keys_last_one_wins) {
	const ObjectRecord r = mustParse("1,1,2,5,2,7,3,0,51,1,51,2");
	CHECK_EQ(r.x, 7.0f);
	CHECK_EQ(std::get<std::int64_t>(findProp(r, 51)->value), std::int64_t{2});
	CHECK_EQ(r.props.size(), 1u);
}

TEST(save_string_malformed_pairs_are_counted_not_fatal) {
	ParseStats st;
	const ObjectRecord r = mustParse("1,1,2,abc,3,4,zz,5,51", &st);  // bad x, bad key "zz", dangling key 51
	CHECK_EQ(r.x, 0.0f);
	CHECK_EQ(r.y, 4.0f);
	CHECK_EQ(st.droppedPairs, 3u);
}

TEST(save_string_needs_an_object_id) {
	CHECK_ERR(parseObjectString(""), ErrorCode::InvalidArgument);
	CHECK_ERR(parseObjectString(";"), ErrorCode::InvalidArgument);
	CHECK_ERR(parseObjectString("2,1,3,4"), ErrorCode::Corrupt);
	CHECK_ERR(parseObjectString("1,x,2,1"), ErrorCode::Corrupt);
}

TEST(save_string_trailing_separators_and_whitespace_are_ignored) {
	const ObjectRecord a = mustParse("1,5,2,1,3,2");
	const ObjectRecord b = mustParse("  1,5,2,1,3,2;\n");
	const ObjectRecord c = mustParse("1,5,2,1,3,2,");
	CHECK(exactlyEqual(a, b));
	CHECK(exactlyEqual(a, c));
}

TEST(save_string_float_bits_survive_parse_and_format) {
	for (const char* text : {"-0", "0.1", "1e-5", "123456.789", "3.4028235e38", "1.17549435e-38", "0.30000001"}) {
		const std::string s = std::string("1,1,2,") + text + ",3,0";
		const ObjectRecord a = mustParse(s);
		const ObjectRecord b = mustParse(formatObjectString(a));
		CHECK(exactlyEqual(a, b));
	}
	const ObjectRecord negZero = mustParse("1,1,2,-0,3,0");
	CHECK(std::signbit(negZero.x));
}

TEST(save_string_format_is_stable_for_default_columns) {
	ObjectRecord r;
	r.key = 1;
	r.x = 15;
	r.y = 45;
	CHECK_EQ(formatObjectString(r), std::string("1,1,2,15,3,45"));
	r.scaleX = 2;
	r.flags = obj_flag::kFlipY;
	r.props.push_back(Prop{57, std::vector<std::int64_t>{1, 2}});
	r.props.push_back(Prop{80, std::string("abc")});
	CHECK_EQ(formatObjectString(r), std::string("1,1,2,15,3,45,5,1,57,1.2,80,abc,128,2"));
}

TEST(save_string_random_objects_reach_a_fixed_point) {
	Rng rng(0xC0FFEE);
	for (int iter = 0; iter < 400; ++iter) {
		std::string s = "1," + std::to_string(1 + rng.below(2200));
		auto addKey = [&](std::uint32_t key, const std::string& v) { s += "," + std::to_string(key) + "," + v; };
		auto floatText = [&] {
			switch (rng.below(4)) {
				case 0: return std::to_string(rng.range(-9000, 9000)) + "." + std::to_string(rng.below(1000));
				case 1: return std::to_string(15 + 30 * rng.below(3000));
				case 2: return std::to_string(rng.range(-5, 5)) + "e" + std::to_string(rng.range(-6, 6));
				default: return std::string("-0");
			}
		};
		addKey(2, floatText());
		addKey(3, floatText());
		if (rng.chance(0.3)) addKey(6, floatText());
		if (rng.chance(0.2)) addKey(4, "1");
		if (rng.chance(0.2)) addKey(32, floatText());
		if (rng.chance(0.2)) addKey(128, floatText());
		if (rng.chance(0.2)) addKey(129, floatText());
		if (rng.chance(0.3)) addKey(24, std::to_string(rng.range(-3, 5)));
		if (rng.chance(0.3)) addKey(25, std::to_string(rng.range(-30, 30)));
		if (rng.chance(0.3)) addKey(21, std::to_string(rng.range(0, 999)));
		if (rng.chance(0.4)) addKey(57, std::to_string(rng.range(1, 999)) + "." + std::to_string(rng.range(1, 999)));
		for (auto n = rng.below(6); n > 0; --n) {
			const auto key = static_cast<std::uint32_t>(7 + rng.below(200));
			if (isColumnKey(key) || key == 57) continue;
			switch (rng.below(3)) {
				case 0: addKey(key, std::to_string(rng.range(-100000, 100000))); break;
				case 1: addKey(key, floatText()); break;
				default: addKey(key, "QUJD" + std::to_string(rng.below(100))); break;
			}
		}
		const ObjectRecord a = mustParse(s);
		const std::string formatted = formatObjectString(a);
		const ObjectRecord b = mustParse(formatted);
		if (!exactlyEqual(a, b)) {
			th::report(__FILE__, __LINE__, "no fixed point for: " + s + "  ->  " + formatted);
			return;
		}
		CHECK_EQ(formatObjectString(b), formatted);
	}
}

TEST(save_string_settings_round_trip_and_sorting) {
	const auto e = parseSettingsString("kA13,0.5,kA15,0,kS38,1_40_2_125|2_0,kA6,1;");
	REQUIRE_EQ(e.size(), 4u);
	CHECK_EQ(e[0].key, std::string("kA13"));
	CHECK_EQ(e[3].key, std::string("kS38"));
	CHECK_EQ(e[3].value, std::string("1_40_2_125|2_0"));
	for (const SettingEntry& s : e) CHECK(!s.removed);
	const std::string back = formatSettingsString(e);
	const auto again = parseSettingsString(back);
	REQUIRE_EQ(again.size(), e.size());
	for (std::size_t i = 0; i < e.size(); ++i) {
		CHECK_EQ(again[i].key, e[i].key);
		CHECK_EQ(again[i].value, e[i].value);
	}
}

TEST(save_string_settings_edge_cases) {
	CHECK(parseSettingsString("").empty());
	CHECK(parseSettingsString(";").empty());
	const auto dup = parseSettingsString("kA1,1,kA1,2");
	REQUIRE_EQ(dup.size(), 1u);
	CHECK_EQ(dup[0].value, std::string("2"));  // later duplicates win
	const auto empty = parseSettingsString("kA1,,kA2,x");
	REQUIRE_EQ(empty.size(), 2u);
	CHECK_EQ(empty[0].value, std::string(""));
	const auto dangling = parseSettingsString("kA1,1,kA2");
	REQUIRE_EQ(dangling.size(), 2u);
	CHECK_EQ(dangling[1].value, std::string(""));
}
