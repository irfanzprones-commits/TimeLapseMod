#include "gd/viewer_input.hpp"

#include <Geode/Geode.hpp>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <iterator>

#include "core/ui/hotkeys.hpp"
#include "gd/popup_probe.hpp"
#include "gd/viewer_controller.hpp"

using namespace geode::prelude;

namespace ltl::gd {

namespace {

// ---- mouse ------------------------------------------------------------------------------------------------------------
// Geode sends a button press and its release as two events and forwards a release to the game only when the listeners let it pass.
// A press the viewer took is never seen by the game, so its release must not be either: this remembers which presses were ours.
bool g_ownedPress[5] = {};  // indexed by MouseInputData::Button (Left, Right, Middle, Button4, Button5)

bool onMouseButton(MouseInputData& d) {
	auto const index = static_cast<std::size_t>(d.button);
	if (index >= std::size(g_ownedPress)) return false;
	bool const left = d.button == MouseInputData::Button::Left;
	ViewerController* const c = ViewerController::current();

	if (d.action == MouseInputData::Action::Release) {
		bool const ours = g_ownedPress[index];
		g_ownedPress[index] = false;
		if (!ours) return false;  // a press the game saw: it gets its release
		if (c) {
			if (left) c->primaryButton(false);
			else c->otherButton(false);
		}
		return true;
	}

	if (!c) return false;
	if (gamePopupOpen()) return false;  // a popup of the game is open: it owns the mouse (its buttons may sit under the viewer's panel)
	bool taken = false;
	if (left) {
		taken = c->primaryButton(true);
	} else {
		c->otherButton(true);
		taken = c->modal();  // the fullscreen viewer is modal: no button reaches the editor
	}
	g_ownedPress[index] = taken;
	return taken;
}

bool onScroll(double /*xoff*/, double yoff) {
	ViewerController* const c = ViewerController::current();
	if (!c || gamePopupOpen()) return false;
	return c->scroll(yoff);  // GLFW: yoff > 0 is the wheel turned away from the user
}

// ---- keyboard ---------------------------------------------------------------------------------------------------------
// While the viewer is fullscreen nothing may reach the editor underneath (Delete, Ctrl+Z, ... would edit the level while it is
// out of sight). Runs after Geode's keybind dispatch (Normal priority), so the viewer's own hotkeys have been handled by then.
// Key releases are let through: a swallowed release would leave the game believing a key (Ctrl, Shift) is still down.
// And while a popup of the game is open (the level settings, the custom song window, this mod's export or settings window) the popup owns
// the keyboard: Escape closes IT, and the keys typed into its fields reach it. Swallowing them here is what made such popups impossible
// to close with the keyboard while the viewer was fullscreen.
bool onKey(KeyboardInputData& d) {
	ViewerController* const c = ViewerController::current();
	if (!c || !c->modal()) return false;
	if (d.action == KeyboardInputData::Action::Release) return false;
	if (gamePopupOpen()) return false;
	if (d.key == cocos2d::KEY_Escape && d.action == KeyboardInputData::Action::Press) c->escape();
	return true;
}

// ---- hotkeys (the viewer's keybind settings) ---------------------------------------------------------------------------
// Geode sends a press (down), its auto-repeats (down + repeat) and the release (not down; the result is ignored by Geode: a release
// always reaches the game). A press the viewer took is remembered so that its repeats are taken too.
std::uint32_t g_takenKeys = 0;  // one bit per ui::Action

bool repeatable(ltl::ui::Action a) {
	return a == ltl::ui::Action::JumpBack || a == ltl::ui::Action::JumpForward;  // holding the key keeps jumping
}

bool onHotkey(ltl::ui::Action a, bool down, bool repeat) {
	std::uint32_t const bit = std::uint32_t{1} << static_cast<unsigned>(a);
	if (!down) {
		g_takenKeys &= ~bit;
		return false;
	}
	ViewerController* const c = ViewerController::current();
	if (repeat) {
		if (!(g_takenKeys & bit)) return false;
		if (c && repeatable(a)) c->action(a);
		return true;
	}
	bool const taken = c && c->action(a);
	if (taken) g_takenKeys |= bit;
	else g_takenKeys &= ~bit;
	return taken;
}

} // namespace

void installViewerInput() noexcept {
	static bool installed = false;
	if (installed) return;
	installed = true;
	try {
		// Normal priority: before other mods' late listeners, like any ordinary receiver; a Stop keeps the press from the game.
		MouseInputEvent().listen([](MouseInputData& d) -> bool {
			try {
				return onMouseButton(d);
			} catch (...) {
				return false;
			}
		}).leak();

		ScrollWheelEvent().listen([](double xoff, double yoff) -> bool {
			try {
				return onScroll(xoff, yoff);
			} catch (...) {
				return false;
			}
		}).leak();

		KeyboardInputEvent().listen([](KeyboardInputData& d) -> bool {
			try {
				return onKey(d);
			} catch (...) {
				return false;
			}
		}, Priority::Late).leak();

		auto const* table = ltl::ui::hotkeyTable();
		for (std::size_t i = 0; i < ltl::ui::kActionCount; ++i) {
			ltl::ui::Action const action = table[i].action;
			listenForKeybindSettingPresses(table[i].settingKey, [action](Keybind const&, bool down, bool repeat, double) -> bool {
				try {
					return onHotkey(action, down, repeat);
				} catch (...) {
					return false;
				}
			});
		}
		log::info("[LTL] viewer input installed ({} hotkeys)", ltl::ui::kActionCount);
	} catch (std::exception const& e) {
		log::error("[LTL] viewer input could not be installed: {}", e.what());
	} catch (...) {
		log::error("[LTL] viewer input could not be installed: unknown exception");
	}
}

} // namespace ltl::gd
