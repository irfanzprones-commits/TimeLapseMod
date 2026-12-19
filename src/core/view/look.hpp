// Pure logic: how one recorded object looks - the colour, opacity and blending of each of its parts, its layer and its warp.
// No GD headers. What depends on the object TYPE (its default channels and layer) comes from the glue as ObjectTraits.
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include "core/gdtl/model.hpp"
#include "core/view/colors.hpp"

namespace ltl::view {

struct ObjectTraits {
	std::uint32_t defaultBase = 0;    // the channel an object has when its record says 0 ("default")
	std::uint32_t defaultDetail = 0;
	std::int32_t defaultZLayer = 0;
	std::int32_t defaultZOrder = 0;
	bool glowIsLbg = false;           // the glow takes the light background colour instead of the base colour
	bool glowKeepsColor = false;      // the glow keeps the colour of its texture
	float glowOpacity = 1.0f;
};

struct Paint {
	Rgb color;
	std::uint8_t alpha = 255;
	bool blend = false;
	bool tint = false;  // false: the part keeps the colour the game gave it
	bool operator==(const Paint&) const = default;
};

struct Look {
	Paint base, detail, glow;
	float rotationX = 0, rotationY = 0;  // degrees, clockwise; different only for warped objects
	std::int32_t zLayer = 3, zOrder = 0;
	std::shared_ptr<const std::string> text;  // text objects only

	bool operator==(const Look& o) const {
		const bool sameText = (!text && !o.text) || (text && o.text && *text == *o.text);
		return base == o.base && detail == o.detail && glow == o.glow && rotationX == o.rotationX && rotationY == o.rotationY &&
		       zLayer == o.zLayer && zOrder == o.zOrder && sameText;
	}
};

inline constexpr std::uint32_t kTextObjectKey = 914;

Look lookOf(const gdtl::ObjectRecord& rec, const ColorTable& colors, const ObjectTraits& traits);

// Base64 as the game writes level text (URL-safe alphabet; the standard one is accepted too). Stops at the first bad byte.
std::string decodeBase64(std::string_view in);

// Which background, ground, ground line and font the level header asks for (1-based; font 0 is the default font).
struct LevelArt {
	int background = 1, ground = 1, line = 1, font = 0;
	bool operator==(const LevelArt&) const = default;
};
LevelArt levelArt(const std::map<std::string, std::string>& levelSettings);

} // namespace ltl::view
