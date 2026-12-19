// Pure logic: the mod's settings (Phase 7).
//
// The list of settings is ONE file, settings.def: a line per setting with its key (its id in mod.json), its default and its
// allowed range. The Settings struct, the table of definitions, the loader and the sanitizer are all generated from it, and
// tools/check_settings.py checks mod.json against it (keys, types, defaults, ranges, choices), so the two cannot drift apart.
//
//   * load() reads every setting through ISettingsSource (the game side implements that on Geode's settings; the tests use a map).
//     A missing setting, one of the wrong type, NaN, or a value outside its range never gets through: it becomes the default or the
//     nearest allowed value, and the problem is handed back so the log can say so.
//   * The derived configs (storagePolicy, engineConfig, ...) turn Settings into the structs the other modules take. Each sanitizes
//     its input first, and the modules clamp again on their own, so a bad setting can never switch a safety off by accident
//     (the retention limits, the autosave interval, the memory bound of the live view).
//   * With the default settings every derived config equals what the earlier phases were built and tested with (a test pins that).
//
// The keybinds are not in this list: Geode's keybind listeners read them (src/gd/viewer_input.cpp) and hotkeys.cpp names them.
// No GD headers.
#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "core/video/plan.hpp"
#include "core/rec/pipeline.hpp"
#include "core/rec/recorder.hpp"
#include "core/replay/engine.hpp"
#include "core/store/policy.hpp"
#include "core/ui/viewer.hpp"
#include "core/view/view.hpp"

namespace ltl::settings {

// The choice settings. The enumerators are in the order of the names in settings.def / "one-of" in mod.json; kCount stays last.
enum class ViewerMode : std::uint8_t { Pip, Fullscreen, Window, kCount };
enum class CameraChoice : std::uint8_t { FollowEdits, FollowEditor, FitLevel, Free, kCount };
// The export choices; the codecs and presets are in the order of video::Codec / video::Preset.
enum class ExportCodec : std::uint8_t { H264, H265, Vp9, Av1, H264Nvenc, H264Amf, H264Qsv, kCount };
enum class ExportResolution : std::uint8_t { P480, P720, P1080, P1440, P2160, kCount };
enum class ExportFps : std::uint8_t { Fps24, Fps30, Fps60, kCount };
enum class ExportPreset : std::uint8_t { Ultrafast, Veryfast, Medium, Slow, kCount };
enum class ExportSpeed : std::uint8_t { X1, X2, X4, X8, X16, X32, X64, Fit, kCount };

struct Settings {
#define LTL_SETTING_BOOL(member, key, def) bool member = def;
#define LTL_SETTING_INT(member, key, def, lo, hi) std::int64_t member = def;
#define LTL_SETTING_FLOAT(member, key, def, lo, hi) double member = def;
#define LTL_SETTING_CHOICE(member, key, Enum, def, list) Enum member = Enum::def;
#include "core/settings/settings.def"
#undef LTL_SETTING_BOOL
#undef LTL_SETTING_INT
#undef LTL_SETTING_FLOAT
#undef LTL_SETTING_CHOICE

	bool operator==(const Settings&) const = default;
};

// ---- the table: what the loader, the sanitizer and the tests know about every setting
enum class Kind : std::uint8_t { Bool, Int, Float, Choice };

struct Definition {
	std::string_view key;
	Kind kind = Kind::Bool;
	double def = 0;            // Bool: 0 or 1. Choice: the index of the default.
	double lo = 0, hi = 1;     // the allowed range. Bool: 0..1. Choice: 0 .. number of choices - 1.
	std::string_view choices;  // Choice only: "a|b|c"
};

std::span<const Definition> definitions();
const Definition* findDefinition(std::string_view key);  // nullptr when there is no such setting

// A choice list is "a|b|c". The index of a name is -1 when it is not in the list.
int choiceCount(std::string_view list);
std::string_view choiceName(std::string_view list, int index);  // empty when out of range
int choiceIndex(std::string_view list, std::string_view name);

// A setting by its key as a number (Bool: 0 / 1, Choice: the index). Generic access for the tests and the log.
std::optional<double> valueOf(const Settings& s, std::string_view key);
// false when there is no such key. The value is stored as it is (not sanitized): a test can put a bad value in.
bool assign(Settings& s, std::string_view key, double value);

// ---- reading
class ISettingsSource {
public:
	virtual ~ISettingsSource() = default;
	// Each returns nothing when the setting does not exist or is of another type.
	virtual std::optional<bool> getBool(std::string_view key) const = 0;
	virtual std::optional<std::int64_t> getInt(std::string_view key) const = 0;
	virtual std::optional<double> getFloat(std::string_view key) const = 0;
	virtual std::optional<std::string> getString(std::string_view key) const = 0;
};

struct Problem {
	std::string key;
	std::string what;  // one line, for the log
};

// Every value in range, every choice a valid one (NaN and an invalid choice become the default).
Settings sanitized(Settings s);

// Reads everything through `src` and returns the sanitized result. `problems`, when given, gets one entry for each setting that
// was missing, of the wrong type, not one of its choices, or out of range.
Settings load(const ISettingsSource& src, std::vector<Problem>* problems = nullptr);

// ---- what the settings mean for the other modules (each sanitizes `s` first)
store::StoragePolicy storagePolicy(const Settings& s);
rec::PipelineConfig pipelineConfig(const Settings& s);
rec::RecorderConfig recorderConfig(const Settings& s);   // the caller adds gdVersion and modVersion
replay::EngineConfig engineConfig(const Settings& s);
view::ViewConfig viewConfig(const Settings& s);
ui::ViewerConfig viewerConfig(const Settings& s);
// What an export is asked to do, as the settings say it (the pieces to keep and the area are chosen per export).
video::EncodeSpec encodeSpec(const Settings& s);
video::PlanSpec planSpec(const Settings& s);
std::uint64_t liveMemoryBytes(const Settings& s);        // the live hub's bound (replay::LiveHub)

} // namespace ltl::settings
