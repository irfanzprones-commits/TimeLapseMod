#include "core/view/look.hpp"
#include "view_rig.hpp"

using namespace ltl;
using namespace ltl::view;

namespace {
gdtl::ObjectRecord block() {
	gdtl::ObjectRecord r;
	r.rid = 1;
	r.key = 1;
	return r;
}
} // namespace

TEST(a_channel_keeps_its_opacity_blending_and_copied_shifted_colour) {
	ColorTable t;
	t.load({{"kS38", "1_255_2_0_3_0_6_2_7_0.5_5_1|9_2_10_120a1a1a0a0_6_3_17_1"}});
	CHECK(t.channel(2).alpha == 128);
	CHECK(t.channel(2).blending);
	CHECK(t.resolve(3) == (Rgb{0, 255, 0}));  // red turned 120 degrees
	CHECK(t.channel(3).alpha == 128);
}

TEST(player_colours_come_from_who_is_watching) {
	ColorTable t;
	ColorEnvironment env;
	env.player1 = {10, 20, 30};
	t.load({{"kS38", "4_1_6_7"}}, env);
	CHECK(t.resolve(7) == (Rgb{10, 20, 30}));
	CHECK(t.resolve(1005) == (Rgb{10, 20, 30}));
}

TEST(channel_zero_means_the_types_own_default_channel) {
	ColorTable t;
	const Look monster = lookOf(block(), t, ObjectTraits{1010, 1007});
	CHECK(monster.base.tint && monster.base.color == (Rgb{0, 0, 0}));
	CHECK(monster.detail.color == t.resolve(1007));
	const Look unknown = lookOf(block(), t, ObjectTraits{});
	CHECK(!unknown.base.tint);  // the part keeps the colour the game gave it
}

TEST(per_object_hsv_glow_switch_warp_and_text_are_read_from_the_properties) {
	ColorTable t;
	t.load({{"kS38", "1_255_2_0_3_0_6_4"}});
	gdtl::ObjectRecord r = block();
	r.colorBase = 4;
	r.rotation = 10;
	r.props = {{41, std::int64_t{1}}, {43, std::string("-120a1a1a0a0")}, {96, std::int64_t{1}}, {132, std::string("30")}};
	const Look look = lookOf(r, t, ObjectTraits{});
	CHECK(look.base.color == (Rgb{0, 0, 255}));
	CHECK(look.glow.alpha == 0);
	CHECK(look.rotationX == 10.0f && look.rotationY == 30.0f);
	gdtl::ObjectRecord text = block();
	text.key = kTextObjectKey;
	text.props = {{31, std::string("SGVsbG8=")}};
	const Look words = lookOf(text, t, ObjectTraits{});
	CHECK(words.text && *words.text == "Hello");
}

TEST(the_level_header_picks_the_art_and_nonsense_falls_back) {
	const LevelArt art = levelArt({{"kA6", "13"}, {"kA7", "999"}, {"kA18", "4"}});
	CHECK(art.background == 13);
	CHECK(art.ground == 1);
	CHECK(art.font == 4);
}
