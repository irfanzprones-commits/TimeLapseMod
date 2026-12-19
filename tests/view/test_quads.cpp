#include <cmath>
#include "core/view/quads.hpp"
#include "view_rig.hpp"

using namespace ltl;
using namespace ltl::view;

namespace {
ProtoPart part(Role role, std::uint16_t texture = 0) {
	ProtoPart p;
	p.pos = {{{-15, 15}, {-15, -15}, {15, 15}, {15, -15}}};
	p.role = role;
	p.texture = texture;
	return p;
}
ObjectVisual visual(std::uint64_t rid, std::int32_t zOrder = 0) {
	ObjectVisual v;
	v.rid = rid;
	v.x = 100;
	v.y = 50;
	v.look.base = Paint{{255, 0, 0}, 255, false, true};
	v.look.detail = Paint{{0, 255, 0}, 128, false, true};
	v.look.glow = Paint{{0, 0, 255}, 255, true, true};
	v.look.zOrder = zOrder;
	return v;
}
bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }
} // namespace

TEST(each_part_takes_the_colour_and_opacity_of_its_role) {
	ObjectProto proto;
	ProtoPart fixed = part(Role::Fixed);
	fixed.own = {0, 0, 0};
	proto.parts = {part(Role::Glow), part(Role::Base), fixed, part(Role::Detail)};
	QuadStore store;
	store.set(1, visual(1), proto);
	CHECK(store.rebuild());
	CHECK(store.quads().size() == 4);
	CHECK(store.quads()[0].tl.b == 255 && store.runs()[0].additive);  // the glow draws first, additively
	CHECK(store.quads()[1].tl.r == 255 && store.quads()[1].tl.g == 0);
	CHECK(store.quads()[2].tl.r == 0 && store.quads()[2].tl.a == 255);  // a black child stays black
	CHECK(store.quads()[3].tl.g == 128 && store.quads()[3].tl.a == 128);  // premultiplied
}

TEST(objects_sort_by_z_order_and_a_changed_or_erased_object_leaves_nothing_behind) {
	ObjectProto proto;
	proto.parts = {part(Role::Base)};
	QuadStore store;
	store.set(1, visual(1, 5), proto);
	store.set(2, visual(2, -5), proto);
	store.rebuild();
	CHECK(store.quads().size() == 2);
	CHECK(store.runs().size() == 1);
	ObjectVisual moved = visual(1, -10);
	moved.x = 300;
	store.set(1, moved, proto);
	CHECK(store.rebuild());
	CHECK(store.quads().size() == 2);
	CHECK(near(store.quads()[0].tl.x, 285));
	store.erase(1);
	store.rebuild();
	CHECK(store.quads().size() == 1);
	CHECK(!store.rebuild());
}

TEST(rotation_is_clockwise_and_a_flip_mirrors_the_whole_object) {
	ObjectProto proto;
	proto.parts = {part(Role::Base)};
	ObjectVisual v = visual(1);
	v.look.rotationX = v.look.rotationY = 90;
	QuadStore store;
	store.set(1, v, proto);
	store.rebuild();
	CHECK(near(store.quads()[0].tl.x, 115) && near(store.quads()[0].tl.y, 65));  // top left turns to top right
	v.look.rotationX = v.look.rotationY = 0;
	v.flipX = true;
	store.set(1, v, proto);
	store.rebuild();
	CHECK(near(store.quads()[0].tl.x, 115));
}

TEST(the_grid_gets_coarser_when_blocks_get_tiny_and_the_ground_stays_below_its_height) {
	std::vector<RenderQuad> near1, far1, ground;
	appendGrid(Rect{0, 0, 300, 300}, 1.0, near1);
	appendGrid(Rect{0, 0, 300, 300}, 0.05, far1);
	CHECK(near1.size() == 22);
	CHECK(far1.size() < near1.size());
	appendGround(Rect{0, -100, 256, 200}, 128, {1, 2, 3}, ground);
	CHECK(!ground.empty());
	for (const RenderQuad& q : ground) CHECK(q.tl.y <= static_cast<float>(kGroundY) + 0.01f);
	ground.clear();
	appendGround(Rect{0, 100, 256, 300}, 128, {1, 2, 3}, ground);
	CHECK(ground.empty());
}
