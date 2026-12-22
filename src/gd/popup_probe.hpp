// A question the viewer glue asks the game: is a popup open? (src/gd/popup_probe.cpp)
#pragma once

namespace ltl::gd {

// True while the running scene holds a visible popup of the game (an FLAlertLayer: the game's own dialogs, the level settings, a trigger's
// setup, Geode's popups and this mod's own export and settings windows). A popup owns the keyboard and the mouse: the viewer takes
// neither a key, nor a click, nor the wheel while one is open. (A popup can only be closed with Escape if the fullscreen viewer does not
// swallow the key first, and a click on a popup's button must not land on the viewer's panel underneath it.)
// Cheap: looks at the scene's direct children only, and changes nothing.
bool gamePopupOpen() noexcept;

} // namespace ltl::gd
