// Pure logic: how big an object type is. No GD headers.
// The view needs a size for every object to decide what is on screen and how much of a cell it covers. GD knows the real
// size of each object's sprite; the glue supplies that through this interface. Where it does not know, an object is one block.
#pragma once
#include <cstdint>
#include "core/view/geometry.hpp"
#include "core/view/look.hpp"

namespace ltl::view {

class IObjectMetrics {
public:
	virtual ~IObjectMetrics() = default;
	// The natural size of the object type `key` in level units (before the object's own scale and rotation).
	virtual Size naturalSize(std::uint32_t key) const = 0;
	// The default colour channels, layer and glow behaviour of the type. Without the game: none.
	virtual ObjectTraits traits(std::uint32_t) const { return {}; }
};

// Every object is one block (30 x 30 units).
class BlockMetrics final : public IObjectMetrics {
public:
	Size naturalSize(std::uint32_t) const override { return {30.0, 30.0}; }
	ObjectTraits traits(std::uint32_t) const override { return {1004, 1004}; }  // a block follows the "Obj" channel
};

} // namespace ltl::view
