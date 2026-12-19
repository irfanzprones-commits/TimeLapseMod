#include "core/ui/hotkeys.hpp"

#include <algorithm>
#include <cstring>

namespace ltl::ui {

namespace {

// Alt+letter and Alt+arrow combinations: GD's editor has no Alt shortcuts of its own that I know of, and Alt+Space (the Windows
// system menu) is avoided. Every one of them can be rebound.
const HotkeyDef kTable[kActionCount] = {
	{Action::TogglePanel, "key-toggle-viewer", "Alt+T", "Show or hide the viewer", true},
	{Action::ToggleFullscreen, "key-fullscreen", "Alt+F", "Viewer: fullscreen", false},
	{Action::ToggleCollapse, "key-collapse", "Alt+C", "Viewer: collapse the panel", false},
	{Action::PlayPause, "key-play-pause", "Alt+P", "Viewer: play / pause", false},
	{Action::SpeedUp, "key-speed-up", "Alt+Up", "Viewer: faster", false},
	{Action::SlowDown, "key-speed-down", "Alt+Down", "Viewer: slower", false},
	{Action::JumpBack, "key-jump-back", "Alt+Left", "Viewer: jump back", false},
	{Action::JumpForward, "key-jump-forward", "Alt+Right", "Viewer: jump forward", false},
	{Action::PreviousBookmark, "key-bookmark-previous", "Alt+PageUp", "Viewer: previous bookmark", false},
	{Action::NextBookmark, "key-bookmark-next", "Alt+PageDown", "Viewer: next bookmark", false},
	{Action::AddBookmark, "key-bookmark-add", "Alt+B", "Add a bookmark to the recording", true},
	{Action::CameraNext, "key-camera-next", "Alt+V", "Viewer: next camera mode", false},
	{Action::GoToStart, "key-go-start", "Alt+Home", "Viewer: go to the start", false},
	{Action::GoToEnd, "key-go-end", "Alt+End", "Viewer: go to the end", false},
	{Action::GoLive, "key-go-live", "Alt+L", "Viewer: go live", false},
	{Action::ToggleLoop, "key-toggle-loop", "Alt+O", "Viewer: loop on / off", false},
	{Action::ExportVideo, "key-export", "Alt+E", "Viewer: export a video", false},
};

bool isModifier(std::string_view t) {
	// exactly what Keybind::fromString accepts (case-sensitive)
	static const char* const names[] = {"Ctrl", "Control", "Shift", "Alt", "Opt", "Option", "Super", "Cmd", "Command", "Win", "Windows"};
	for (const char* m : names) {
		if (t == m) return true;
	}
	return false;
}

} // namespace

const HotkeyDef* hotkeyTable() { return kTable; }

const HotkeyDef& hotkeyFor(Action a) { return kTable[static_cast<std::size_t>(a)]; }

Action actionOfSetting(std::string_view key) {
	for (const HotkeyDef& d : kTable) {
		if (key == d.settingKey) return d.action;
	}
	return Action::Count;
}

bool isDefaultKeyName(std::string_view n) {
	static const char* const names[] = {"A", "B", "C", "E", "F", "L", "O", "P", "T", "V", "Up", "Down", "Left", "Right", "PageUp", "PageDown", "Home", "End"};
	for (const char* k : names) {
		if (n == k) return true;
	}
	return false;
}

std::string checkBind(std::string_view bind, bool (*knownKey)(std::string_view)) {
	if (bind.empty()) return "empty";
	std::size_t pos = 0;
	bool haveKey = false;
	int modifiers = 0;
	while (pos <= bind.size()) {
		const std::size_t plus = bind.find('+', pos);
		const std::string_view part = bind.substr(pos, plus == std::string_view::npos ? std::string_view::npos : plus - pos);
		if (part.empty()) return "empty part (a '+' at the start or the end, or two in a row)";
		if (haveKey) return "something after the key";
		if (isModifier(part)) {
			++modifiers;
		} else if (knownKey && knownKey(part)) {
			haveKey = true;
		} else {
			return "unknown key or modifier '" + std::string(part) + "'";
		}
		if (plus == std::string_view::npos) break;
		pos = plus + 1;
	}
	if (!haveKey) return "no key (only modifiers)";
	if (modifiers > 4) return "too many modifiers";
	return {};
}

} // namespace ltl::ui
