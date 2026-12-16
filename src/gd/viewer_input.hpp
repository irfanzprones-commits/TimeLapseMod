// Phase 6: the game's input, forwarded to the viewer (src/gd/viewer_controller). Geode's own events are the only entry points; no game
// function is hooked for it.
#pragma once

namespace ltl::gd {

// Registers the listeners (mouse buttons, the wheel, the key blocker of the fullscreen viewer, and one per keybind setting of the
// viewer). Once, from $on_mod(Loaded). Every listener does nothing (and returns "not taken") while there is no open viewer, so
// outside the editor the cost is one pointer test per event.
void installViewerInput() noexcept;

} // namespace ltl::gd
