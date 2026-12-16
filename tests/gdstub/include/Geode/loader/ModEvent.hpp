// Stand-in for loader/ModEvent.hpp: the enum is copied, `$on_mod(type)` defines the body as a function that is
// never registered (there is no loader here) - what is checked is that the enumerator exists and the body compiles.
#pragma once
#include <Geode/modify/Modify.hpp>

namespace geode {
enum class ModEventType {
	Loaded,
	DataLoaded,
	DataSaved,
};
} // namespace geode

#define $on_mod(type) \
	[[maybe_unused]] static constexpr auto GEODE_CONCAT(ltlStubModEvent, __LINE__) = ::geode::ModEventType::type; \
	[[maybe_unused]] static void GEODE_CONCAT(ltlStubOnMod, __LINE__)()
