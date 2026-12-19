#include "core/settings/settings.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace ltl::settings {

namespace {

constexpr int countChoicesCx(std::string_view list) {
	if (list.empty()) return 0;
	int n = 1;
	for (const char c : list) {
		if (c == '|') ++n;
	}
	return n;
}

template <class E>
constexpr int enumCount() {
	return static_cast<int>(E::kCount);
}

// settings.def says how many names every choice has; that must be the number of enumerators.
#define LTL_SETTING_BOOL(member, key, def)
#define LTL_SETTING_INT(member, key, def, lo, hi)
#define LTL_SETTING_FLOAT(member, key, def, lo, hi)
#define LTL_SETTING_CHOICE(member, key, Enum, def, list) \
	static_assert(countChoicesCx(list) == enumCount<Enum>(), "settings.def: the names of " key " do not match the enumerators of " #Enum);
#include "core/settings/settings.def"
#undef LTL_SETTING_BOOL
#undef LTL_SETTING_INT
#undef LTL_SETTING_FLOAT
#undef LTL_SETTING_CHOICE

constexpr Definition kDefinitions[] = {
#define LTL_SETTING_BOOL(member, key, def) {key, Kind::Bool, (def) ? 1.0 : 0.0, 0.0, 1.0, {}},
#define LTL_SETTING_INT(member, key, def, lo, hi) \
	{key, Kind::Int, static_cast<double>(def), static_cast<double>(lo), static_cast<double>(hi), {}},
#define LTL_SETTING_FLOAT(member, key, def, lo, hi) \
	{key, Kind::Float, static_cast<double>(def), static_cast<double>(lo), static_cast<double>(hi), {}},
#define LTL_SETTING_CHOICE(member, key, Enum, def, list) \
	{key, Kind::Choice, static_cast<double>(static_cast<int>(Enum::def)), 0.0, static_cast<double>(countChoicesCx(list) - 1), list},
#include "core/settings/settings.def"
#undef LTL_SETTING_BOOL
#undef LTL_SETTING_INT
#undef LTL_SETTING_FLOAT
#undef LTL_SETTING_CHOICE
};

std::int64_t toInt64(double v) {
	if (std::isnan(v)) return 0;
	if (v >= 9.0e18) return (std::numeric_limits<std::int64_t>::max)();
	if (v <= -9.0e18) return (std::numeric_limits<std::int64_t>::min)();
	return static_cast<std::int64_t>(std::llround(v));
}

// An index that fits the enumerators' type; a value that does not fit becomes 255, which no choice list has.
std::uint8_t toChoiceByte(double v) {
	if (std::isnan(v) || v < 0.0 || v > 254.0) return 255;
	return static_cast<std::uint8_t>(std::llround(v));
}

template <class E>
bool validChoice(E v, int count) {
	return static_cast<int>(v) < count;
}

std::string number(double v) {
	char buf[40];
	std::snprintf(buf, sizeof buf, "%.6g", v);
	return buf;
}

std::uint64_t secondsToMs(double seconds) {  // `seconds` is sanitized: finite and >= 0
	return static_cast<std::uint64_t>(std::llround(seconds * 1000.0));
}

std::uint64_t gbToBytes(double gb) {  // sanitized: 0 .. 1000
	return static_cast<std::uint64_t>(gb * 1073741824.0);
}

view::CameraMode toCameraMode(CameraChoice c) {
	switch (c) {
		case CameraChoice::FollowEditor: return view::CameraMode::FollowEditor;
		case CameraChoice::FitLevel: return view::CameraMode::FitLevel;
		case CameraChoice::Free: return view::CameraMode::Free;
		case CameraChoice::FollowEdits:
		case CameraChoice::kCount: break;
	}
	return view::CameraMode::FollowEdits;
}

} // namespace

std::span<const Definition> definitions() {
	return std::span<const Definition>(kDefinitions);
}

const Definition* findDefinition(std::string_view key) {
	for (const Definition& d : kDefinitions) {
		if (d.key == key) return &d;
	}
	return nullptr;
}

int choiceCount(std::string_view list) {
	return countChoicesCx(list);
}

std::string_view choiceName(std::string_view list, int index) {
	if (index < 0 || list.empty()) return {};
	int i = 0;
	std::size_t start = 0;
	for (;;) {
		const std::size_t bar = list.find('|', start);
		const std::string_view part = bar == std::string_view::npos ? list.substr(start) : list.substr(start, bar - start);
		if (i == index) return part;
		if (bar == std::string_view::npos) return {};
		++i;
		start = bar + 1;
	}
}

int choiceIndex(std::string_view list, std::string_view name) {
	if (name.empty()) return -1;
	const int n = countChoicesCx(list);
	for (int i = 0; i < n; ++i) {
		if (choiceName(list, i) == name) return i;
	}
	return -1;
}

std::optional<double> valueOf(const Settings& s, std::string_view key) {
#define LTL_SETTING_BOOL(member, k, def) \
	if (key == k) return s.member ? 1.0 : 0.0;
#define LTL_SETTING_INT(member, k, def, lo, hi) \
	if (key == k) return static_cast<double>(s.member);
#define LTL_SETTING_FLOAT(member, k, def, lo, hi) \
	if (key == k) return s.member;
#define LTL_SETTING_CHOICE(member, k, Enum, def, list) \
	if (key == k) return static_cast<double>(static_cast<int>(s.member));
#include "core/settings/settings.def"
#undef LTL_SETTING_BOOL
#undef LTL_SETTING_INT
#undef LTL_SETTING_FLOAT
#undef LTL_SETTING_CHOICE
	return std::nullopt;
}

bool assign(Settings& s, std::string_view key, double value) {
#define LTL_SETTING_BOOL(member, k, def) \
	if (key == k) { \
		s.member = value != 0.0; \
		return true; \
	}
#define LTL_SETTING_INT(member, k, def, lo, hi) \
	if (key == k) { \
		s.member = toInt64(value); \
		return true; \
	}
#define LTL_SETTING_FLOAT(member, k, def, lo, hi) \
	if (key == k) { \
		s.member = value; \
		return true; \
	}
#define LTL_SETTING_CHOICE(member, k, Enum, def, list) \
	if (key == k) { \
		s.member = static_cast<Enum>(toChoiceByte(value)); \
		return true; \
	}
#include "core/settings/settings.def"
#undef LTL_SETTING_BOOL
#undef LTL_SETTING_INT
#undef LTL_SETTING_FLOAT
#undef LTL_SETTING_CHOICE
	return false;
}

Settings sanitized(Settings s) {
#define LTL_SETTING_BOOL(member, key, def)
#define LTL_SETTING_INT(member, key, def, lo, hi) s.member = (std::clamp<std::int64_t>)(s.member, lo, hi);
#define LTL_SETTING_FLOAT(member, key, def, lo, hi) \
	s.member = std::isnan(s.member) ? static_cast<double>(def) : (std::clamp)(s.member, static_cast<double>(lo), static_cast<double>(hi));
#define LTL_SETTING_CHOICE(member, key, Enum, def, list) \
	if (!validChoice(s.member, countChoicesCx(list))) s.member = Enum::def;
#include "core/settings/settings.def"
#undef LTL_SETTING_BOOL
#undef LTL_SETTING_INT
#undef LTL_SETTING_FLOAT
#undef LTL_SETTING_CHOICE
	return s;
}

Settings load(const ISettingsSource& src, std::vector<Problem>* problems) {
	const auto note = [problems](std::string_view key, std::string what) {
		if (problems) problems->push_back(Problem{std::string(key), std::move(what)});
	};
	Settings raw;
#define LTL_SETTING_BOOL(member, key, def) \
	if (const auto v = src.getBool(key)) { \
		raw.member = *v; \
	} else { \
		note(key, "missing or not a yes/no value: using the default"); \
	}
#define LTL_SETTING_INT(member, key, def, lo, hi) \
	if (const auto v = src.getInt(key)) { \
		raw.member = *v; \
	} else { \
		note(key, "missing or not a whole number: using the default"); \
	}
#define LTL_SETTING_FLOAT(member, key, def, lo, hi) \
	if (const auto v = src.getFloat(key)) { \
		raw.member = *v; \
	} else { \
		note(key, "missing or not a number: using the default"); \
	}
#define LTL_SETTING_CHOICE(member, key, Enum, def, list) \
	if (const auto v = src.getString(key)) { \
		const int index = choiceIndex(list, *v); \
		if (index >= 0) { \
			raw.member = static_cast<Enum>(index); \
		} else { \
			note(key, "'" + *v + "' is not one of " + std::string(list) + ": using the default"); \
		} \
	} else { \
		note(key, "missing or not text: using the default"); \
	}
#include "core/settings/settings.def"
#undef LTL_SETTING_BOOL
#undef LTL_SETTING_INT
#undef LTL_SETTING_FLOAT
#undef LTL_SETTING_CHOICE

	const Settings clean = sanitized(raw);
	if (problems) {
		// What the sanitizer had to change: a value outside its range (Geode checks the ranges itself, so this means the
		// saved settings file was edited by hand or a range here and in mod.json disagree).
		for (const Definition& d : kDefinitions) {
			const double before = valueOf(raw, d.key).value_or(0.0);
			const double after = valueOf(clean, d.key).value_or(0.0);
			if (std::isnan(before)) {
				problems->push_back(Problem{std::string(d.key), "not a number: using " + number(after)});
			} else if (before != after) {
				problems->push_back(Problem{std::string(d.key),
					number(before) + " is outside " + number(d.lo) + " .. " + number(d.hi) + ": using " + number(after)});
			}
		}
	}
	return clean;
}

store::StoragePolicy storagePolicy(const Settings& in) {
	const Settings s = sanitized(in);
	store::StoragePolicy p;
	p.autosaveIntervalMs = static_cast<std::uint64_t>(s.autosaveSeconds) * 1000;
	p.durableAutosave = s.durableAutosave;
	p.retention.enabled = s.retentionEnabled;
	p.retention.maxTotalBytes = gbToBytes(s.retentionMaxGb);
	p.retention.maxAgeDays = static_cast<std::uint32_t>(s.retentionMaxAgeDays);
	p.retention.minKeep = static_cast<std::uint32_t>(s.retentionMinKeep);
	return store::sanitized(p);
}

rec::PipelineConfig pipelineConfig(const Settings& in) {
	const store::StoragePolicy policy = storagePolicy(in);
	rec::PipelineConfig c;
	c.flushIntervalMs = policy.autosaveIntervalMs;
	c.durableFlush = policy.durableAutosave;
	return c;
}

rec::RecorderConfig recorderConfig(const Settings& in) {
	const Settings s = sanitized(in);
	rec::RecorderConfig c;
	c.idleMs = static_cast<std::uint64_t>(s.idlePauseMinutes) * 60'000;
	return c;
}

replay::EngineConfig engineConfig(const Settings& in) {
	const Settings s = sanitized(in);
	replay::EngineConfig c;
	c.clock.defaultSpeed = (std::clamp)(s.defaultSpeed, c.clock.minSpeed, c.clock.maxSpeed);
	c.warp.idleCompression = s.idleSkip;
	c.warp.idleThresholdMs = secondsToMs(s.idleSkipAfterSeconds);
	c.warp.idleCompressedMs = secondsToMs(s.idleSkipToSeconds);
	c.warp.adaptive = s.adaptiveSpeed;
	c.warp.adaptiveStrength = s.adaptiveStrength;
	c.warp = replay::sanitized(c.warp);
	return c;
}

view::ViewConfig viewConfig(const Settings& in) {
	const Settings s = sanitized(in);
	view::ViewConfig c;
	c.scene.maxNodes = static_cast<std::size_t>(s.maxNodes);
	c.scene.frameBudgetMs = s.frameBudgetMs;
	// every object keeps its real sprite at every zoom level: no boxes, no cell squares while the scene is being built
	c.scene.boxBelowPx = 0.0;
	c.scene.cellBelowPx = 0.0;
	c.scene.aggregateWhileBuilding = false;
	c.camera.mode = toCameraMode(s.cameraMode);
	c.highlights.enabled = s.highlightEdits;
	c.highlights.durationMs = static_cast<double>(s.highlightMs);
	return c;
}

video::EncodeSpec encodeSpec(const Settings& in) {
	const Settings s = sanitized(in);
	video::EncodeSpec e;
	e.codec = static_cast<video::Codec>(s.exportCodec);
	e.preset = static_cast<video::Preset>(s.exportPreset);
	e.quality = static_cast<int>(s.exportQuality);
	constexpr video::Dimensions sizes[] = {{854, 480}, {1280, 720}, {1920, 1080}, {2560, 1440}, {3840, 2160}};
	e.size = sizes[static_cast<std::size_t>(s.exportResolution)];
	e.fps = s.exportFps == ExportFps::Fps24 ? 24 : (s.exportFps == ExportFps::Fps30 ? 30 : 60);
	return e;
}

video::PlanSpec planSpec(const Settings& in) {
	const Settings s = sanitized(in);
	video::PlanSpec p;
	p.fps = encodeSpec(s).fps;
	if (s.exportSpeed == ExportSpeed::Fit) p.fitSeconds = static_cast<int>(s.exportFitSeconds);
	else p.speed = static_cast<double>(1u << static_cast<unsigned>(s.exportSpeed));
	p.skipIdle = s.exportSkipIdle;
	p.idleAfterSeconds = s.exportIdleSeconds;
	p.holdEndSeconds = static_cast<int>(s.exportHoldSeconds);
	return p;
}

ui::ViewerConfig viewerConfig(const Settings& in) {
	const Settings s = sanitized(in);
	ui::ViewerConfig c;
	c.ui.windowButton = s.separateWindow;
	c.session.fitTargetMs = static_cast<std::uint64_t>(s.fitSeconds) * 1000;
	c.session.jumpMs = static_cast<double>(s.jumpSeconds) * 1000.0;
	c.session.live.follow = s.liveFollow;
	c.session.live.catchUpSpeed = s.liveCatchUpSpeed;
	c.session.live.lagMs = s.liveLagSeconds * 1000.0;
	c.session.loop = s.loopPlayback;
	switch (s.viewerMode) {
		case ViewerMode::Fullscreen: c.openMode = ui::Mode::Fullscreen; break;
		// The window needs the separate-window switch; without it the panel is the way in.
		case ViewerMode::Window: c.openMode = s.separateWindow ? ui::Mode::Window : ui::Mode::Pip; break;
		case ViewerMode::Pip:
		case ViewerMode::kCount: c.openMode = ui::Mode::Pip; break;
	}
	return c;
}

std::uint64_t liveMemoryBytes(const Settings& in) {
	const Settings s = sanitized(in);
	return static_cast<std::uint64_t>(s.liveMemoryMb) << 20;
}

} // namespace ltl::settings
