// Stand-in for loader/GameEvent.hpp (v6.0.0): the enum is copied; see ModEvent.hpp for the macro.
#pragma once
#include <Geode/modify/Modify.hpp>

namespace geode {
enum class GameEventType {
	Loaded,
	Exiting,
	ModsLoaded,
	TexturesUnloaded,
	TexturesLoaded,
};
} // namespace geode

#define $on_game(type) \
	[[maybe_unused]] static constexpr auto GEODE_CONCAT(ltlStubGameEvent, __LINE__) = ::geode::GameEventType::type; \
	[[maybe_unused]] static void GEODE_CONCAT(ltlStubOnGame, __LINE__)()
