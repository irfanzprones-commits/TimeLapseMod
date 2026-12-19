// Phase 7: the mod's settings as Geode has them. Reads them through Geode's setting objects (what mod.json declares), hands them to
// the pure settings code (src/core/settings) and notes when one is changed, so that what was derived from them can be made again.
//
// Main thread only. Never throws: when Geode cannot be asked, or a value is not usable, the defaults of settings.def are what comes
// back (the pure code sanitizes every value, and the problem goes to the log once).
#pragma once
#include <cstdint>
#include <string_view>

#include "core/settings/settings.hpp"

namespace ltl::gd {

// Starts noting changes of the mod's settings (once; call it when the mod has loaded). A change made before this is noticed only by
// a reader that asks again from scratch; there is none: every reader asks settings().
void installSettingsWatch() noexcept;

// The settings now, sanitized: every value in range, every choice a valid one. Read from Geode again after a change, not on every call.
ltl::settings::Settings settings() noexcept;

// Writes one setting of this mod (a number: a bool is 0 / 1, a choice is the index of the choice), as the settings screen would.
// A key that is not a setting is ignored. The change is noted like any other.
void writeSetting(std::string_view key, double value) noexcept;

// Counts the changes noted so far (any setting of this mod, the keybinds too). A holder of something derived from the settings keeps the
// number it last used and looks again (settings()) when this one is another.
std::uint32_t settingsGeneration() noexcept;

} // namespace ltl::gd
