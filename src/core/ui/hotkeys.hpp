// Pure logic: the viewer's actions and their default keys. No GD headers.
//
// The keys themselves are Geode's own rebindable "keybind" settings (mod.json, type "keybind"): the player changes them in the
// mod's settings or Geode's keybinds popup, Geode finds conflicts and ignores presses while a text field has focus. This table
// is the single list of what exists; tools/check_keybinds.py checks mod.json against it and the defaults against the key names
// Geode's own parser accepts (tests/ui checks the same with a local copy of that grammar).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ltl::ui {

enum class Action : std::uint8_t {
	TogglePanel,      // opens the viewer on the current level / closes it
	ToggleFullscreen,
	ToggleCollapse,
	PlayPause,
	SpeedUp,
	SlowDown,
	JumpBack,
	JumpForward,
	PreviousBookmark,
	NextBookmark,
	AddBookmark,      // marks "now" in the recording that is being made
	CameraNext,       // follow edits -> follow editor -> fit whole level -> free
	GoToStart,
	GoToEnd,
	GoLive,           // a recording that is being written: catch up with its end and follow it
	ToggleLoop,       // a finished recording starts again from the beginning when it has played to its end
	ExportVideo,      // opens the video export
	Count
};
inline constexpr std::size_t kActionCount = static_cast<std::size_t>(Action::Count);

struct HotkeyDef {
	Action action;
	const char* settingKey;   // the mod.json setting
	const char* defaultBind;  // Geode's syntax: "Alt+T", "Alt+Left", "Alt+PageUp"
	const char* name;         // the setting's name in the settings page
	bool withoutViewer;       // works while the viewer is closed
};

// One entry per Action, in Action order.
const HotkeyDef* hotkeyTable();
const HotkeyDef& hotkeyFor(Action a);
// The action of a setting key, or Action::Count when the key is not one of ours.
Action actionOfSetting(std::string_view settingKey);

// The grammar Geode's Keybind::fromString accepts: modifiers (Ctrl/Control, Shift, Alt/Opt/Option, Super/Cmd/Command/Win/Windows; exact case) joined by '+', then one
// key name from the list in geode/loader/src/utils/Keyboard.cpp. `knownKey` is that list's check. Returns an empty string for a
// valid bind, or what is wrong.
std::string checkBind(std::string_view bind, bool (*knownKey)(std::string_view));
// The key names of Geode's table that the viewer's defaults use (a subset: enough to test the defaults; the tool checks the whole file).
bool isDefaultKeyName(std::string_view name);

} // namespace ltl::ui
