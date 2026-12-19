// Stand-in for <Geode/Geode.hpp>: everything the real one makes visible to the glue - the real Prelude (the
// `geode::prelude` using-directives), the real Enums.hpp, hand-written cocos2d / Geode pieces, and the class
// declarations generated from the 2.2091 Broma (build/gdstub/gen). Like the real header it includes
// modify/Modify.hpp but NOT the generated per-class modify headers: those must be included by the glue.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include <Geode/Prelude.hpp>  // real (overlay)
#include <Geode/Enums.hpp>    // real (overlay)
#include "cocos2d_stub.hpp"
#include "geode_stub.hpp"
#include <Geode/loader/ModEvent.hpp>
#include <Geode/modify/Modify.hpp>
#include <Geode/binding/gd_classes.hpp>  // generated

// utils/cocos.hpp:1487-1577 (geode::cocos::CCMenuItemExt::createSpriteExtra) and utils/file.hpp:294 (openFolder)
namespace asp::fs { class PathView { public: PathView(const std::string&); PathView(const char*); PathView(std::string_view); }; }
namespace geode::cocos {
struct CCMenuItemExt {
	static CCMenuItemSpriteExtra* createSpriteExtra(cocos2d::CCNode* normalSprite, std::function<void(CCMenuItemSpriteExtra*)> callback);
};
}
namespace geode::utils::file {
bool openFolder(asp::fs::PathView path);
}
