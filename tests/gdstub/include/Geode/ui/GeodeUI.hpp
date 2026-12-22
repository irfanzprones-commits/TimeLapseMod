// Stand-in for Geode's loader/include/Geode/ui/GeodeUI.hpp (checked against v6.1.0): only what the glue uses, with the signatures of the real header.
#pragma once
#include "Geode/Geode.hpp"
#include "Geode/ui/Popup.hpp"

namespace geode {
// ui/GeodeUI.hpp:81 (opens the settings window of a mod, with Geode's theme off) and :91 (the same, choosing the theme; returns the popup)
void openSettingsPopup(Mod* mod);
Popup* openSettingsPopup(Mod* mod, bool disableGeodeTheme);
}
