// Hand-written stand-ins for the parts of Geode 6.0.0 the glue calls. Every signature was copied from the
// headers of the v6.0.0 SDK: loader/Mod.hpp, loader/Loader.hpp, loader/Log.hpp, utils/VersionInfo.hpp and
// deps/asp2/include/asp/fs/Path.hpp (Windows: NativePath = std::wstring). Declarations only.
#pragma once
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>

#include "cocos2d_stub.hpp"

namespace asp::fs {
using NativeChar = wchar_t;  // the Windows build
using NativePath = std::basic_string<NativeChar>;

class Path {
public:
	NativePath native() const;  // real: `NativePath native(this auto&& self)`
	std::string string() const;
};
Path operator/(const Path& lhs, std::string_view rhs);
} // namespace asp::fs

namespace geode {

class VersionInfo {
public:
	std::string toVString(bool includeTag = true) const;  // VersionInfo.hpp:193
};

// utils/ZStringView.hpp:11-60 (BasicZStringView<char>): a non-owning view of a zero-terminated string; it converts to
// std::string_view and to std::string. (Used by the notifications and by StringSettingV3::getValue.)
class ZStringView {
public:
	constexpr ZStringView(char const* str) : m_str(str) {}                    // :17
	constexpr ZStringView(std::string const& str) : m_str(str.c_str()) {}     // :35
	operator std::string_view() const { return std::string_view(m_str); }     // :44
	operator std::string() const { return std::string(m_str); }               // :48
	std::string_view view() const { return std::string_view(m_str); }         // :60
private:
	char const* m_str;
};

// loader/SettingV3.hpp (v6.0.0): the settings the glue reads. SettingBaseValueV3<T>::getValue() returns a T (:43 of the class, at
// SettingV3.hpp:206 and following); StringSettingV3 hides it with one that returns ZStringView (:490).
class SettingV3 : public std::enable_shared_from_this<SettingV3> {  // :23
public:
	virtual ~SettingV3() = default;
};
using Setting = SettingV3;  // loader/Setting.hpp:6
class BoolSettingV3 final : public SettingV3 {    // :403 (SettingBaseValueV3<bool>)
public:
	bool getValue() const;
	void setValue(bool value);                      // :304 (SettingBaseValueV3::setValue(V))
};
class IntSettingV3 final : public SettingV3 {     // :421 (SettingBaseValueV3<int64_t>)
public:
	std::int64_t getValue() const;
	void setValue(std::int64_t value);
};
class FloatSettingV3 final : public SettingV3 {   // :450 (SettingBaseValueV3<double>)
public:
	double getValue() const;
	void setValue(double value);
};
class StringSettingV3 final : public SettingV3 {  // :479
public:
	ZStringView getValue() const;                   // :490
	void setValue(std::string_view value);          // (ValueAssignType of StringSettingV3 is std::string_view)
};

// platform/platform.hpp:249-255 (typeinfo_pointer_cast); typeinfo_cast is the platform's checked downcast (platform/windows.hpp)
namespace cast {
template <class T, class U>
std::shared_ptr<T> typeinfo_pointer_cast(std::shared_ptr<U> const& r) noexcept;
template <class T, class U>
T typeinfo_cast(U* base);
}

// utils/cocos.hpp:274-352 (Ref: keeps a cocos object alive; converts to the pointer; data() gives it)
template <class T>
class Ref final {
public:
	Ref() = default;
	Ref(T* obj) : m_obj(obj) {}
	T* data() const { return m_obj; }
	operator T*() const { return m_obj; }
	T* operator->() const { return m_obj; }
private:
	T* m_obj = nullptr;
};

class Mod {
public:
	template <class = void>
	static Mod* get();                        // Mod.hpp:348
	std::shared_ptr<Setting> getSetting(std::string_view key) const;  // Mod.hpp:195
	asp::fs::Path getSaveDir() const;         // Mod.hpp:165
	VersionInfo getVersion() const;           // Mod.hpp:103
	template <class T>
	T getSettingValue(std::string_view key) const;                  // Mod.hpp:257
	template <class T>
	void setSettingValue(std::string_view key, T const& value);     // Mod.hpp:278 (real: `Ret`)
	template <class T>
	T getSavedValue(std::string_view key, T const& defaultValue);   // Mod.hpp:301
	template <class T>
	T setSavedValue(std::string_view key, T const& value);          // Mod.hpp:322 (returns the old value)
};
Mod* getMod();  // utils/terminate.hpp:10 (the default argument of the listenFor* functions)

// Loader.hpp:17 / 156: geode::Function is a move-only function wrapper
using ScheduledFunction = std::move_only_function<void()>;
void queueInMainThread(ScheduledFunction&& func);

// Log.hpp: format::FmtStr<Args...> is a compile-time checked format string; std::format_string is the same idea
namespace log {
template <class... Args> void trace(std::format_string<Args...> str, Args&&... args);
template <class... Args> void debug(std::format_string<Args...> str, Args&&... args);
template <class... Args> void info(std::format_string<Args...> str, Args&&... args);
template <class... Args> void warn(std::format_string<Args...> str, Args&&... args);
template <class... Args> void error(std::format_string<Args...> str, Args&&... args);
} // namespace log

// ---- Phase 6: the viewer's input and notifications ---------------------------------------------------------------------------------
// ui/Notification.hpp:11 (NotificationIcon), :20 (class), :49 (create), :84 (show)
enum class NotificationIcon { None, Loading, Success, Warning, Error, Info };
class Notification : public cocos2d::CCNodeRGBA {
public:
	static Notification* create(ZStringView text, NotificationIcon icon = NotificationIcon::None, float time = 1.8f);
	void show();
};

namespace cocos {
cocos2d::CCPoint getMousePos();  // utils/cocos.hpp:1041 (namespace geode::cocos, opened at :703)
}

// loader/Priority.hpp:4-24
class Priority {
public:
	static inline constexpr int Normal = 0;
	static inline constexpr int Late = 1000;
};

// utils/Keyboard.hpp:7-62 (KeyboardModifier), :65-85 (KeyboardInputData), :91-126 (MouseInputData), :140-146 (Keybind)
struct KeyboardModifier {
	enum : uint8_t { None = 0, Shift = 1 << 0, Control = 1 << 1, Alt = 1 << 2, Super = 1 << 3 };
	constexpr KeyboardModifier() = default;
	constexpr KeyboardModifier(uint8_t value) : value(value) {}
	uint8_t value = None;
};
struct KeyboardInputData final {
	enum class Action : uint8_t { Press, Release, Repeat };
	double timestamp;
	cocos2d::enumKeyCodes key;
	Action action;
	KeyboardModifier modifiers = KeyboardModifier::None;
};
struct MouseInputData final {
	enum class Action { Press, Release };
	enum class Button { Left, Right, Middle, Button4, Button5 };
	Button button;
	Action action;
	double timestamp;
	KeyboardModifier modifiers = KeyboardModifier::None;
};
struct Keybind final {
	cocos2d::enumKeyCodes key = cocos2d::KEY_None;
	KeyboardModifier modifiers = KeyboardModifier::None;
};

// loader/Event.hpp:157 (ListenerHandle: [[nodiscard]]), :204 (leak)
class [[nodiscard("ListenerHandle is immediately destroyed unless stored or .leak() is called")]] ListenerHandle {
public:
	ListenerHandle() noexcept {}
	ListenerHandle(ListenerHandle const&) = delete;
	ListenerHandle(ListenerHandle&&) noexcept {}
	ListenerHandle* leak() { return nullptr; }
};

// loader/Event.hpp:316-335 (BasicEvent::listen(Callable, int priority = 0): the callable is invoked with the event's
// arguments, a result convertible to bool is the "stop here" answer) and :393 (Event). utils/Keyboard.hpp:128-138: the three
// events below. KeyboardInputEvent is a GlobalEvent (Event.hpp:439-441: `requires std::is_invocable_v<Callable, PArgs...>`).
struct MouseInputEvent final {
	// (defined here: a template instantiated with a lambda has internal linkage, so it must be defined in the translation unit)
	template <class Callable> requires std::is_invocable_v<Callable, MouseInputData&>
	ListenerHandle listen(Callable, int = 0) const noexcept { return ListenerHandle(); }
};
struct ScrollWheelEvent final {
	template <class Callable> requires std::is_invocable_v<Callable, double, double>
	ListenerHandle listen(Callable, int = 0) const noexcept { return ListenerHandle(); }
};
struct KeyboardInputEvent final {
	template <class Callable> requires std::is_invocable_v<Callable, KeyboardInputData&>
	ListenerHandle listen(Callable, int = 0) const noexcept { return ListenerHandle(); }
};

// loader/SettingV3.hpp:862-871 (the callback is called with the key and the setting; it may not return a value that is not void
// where the event handler's own return is void: the glue's returns nothing)
template <class Callback>
requires std::is_invocable_v<Callback, std::string_view, std::shared_ptr<SettingV3>>
ListenerHandle* listenForAllSettingChanges(Callback&&, Mod* = getMod()) { return nullptr; }

// loader/SettingV3.hpp:875 (the callback returns true to consume the key press)
template <class Callback>
requires std::is_invocable_v<Callback, Keybind const&, bool, bool, double>
ListenerHandle* listenForKeybindSettingPresses(std::string, Callback&&, Mod* = getMod()) { return nullptr; }

} // namespace geode

// Mod.hpp:575 (with GEODE_MOD_ID defined)
constexpr char const* operator""_spr(char const* str, std::size_t len) {
	(void)len;
	return str;
}
