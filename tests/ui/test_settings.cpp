// Phase 7 tests: the settings table, the loader, the sanitizer, and what the settings mean for the other modules.
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <variant>
#include "core/settings/settings.hpp"
#include "harness.hpp"
#include "rng.hpp"
#include "ui_rig.hpp"

using namespace ltl;
using namespace ltl::settings;

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

// A stand-in for Geode's settings: one value per key. Asking for another type than the stored one finds nothing, which is what a
// typed Geode setting does (the game side looks the setting up by type).
struct MapSource final : ISettingsSource {
	std::map<std::string, std::variant<bool, std::int64_t, double, std::string>, std::less<>> values;

	template <class T>
	std::optional<T> get(std::string_view key) const {
		const auto it = values.find(key);
		if (it == values.end()) return std::nullopt;
		if (const T* p = std::get_if<T>(&it->second)) return *p;
		return std::nullopt;
	}
	std::optional<bool> getBool(std::string_view key) const override { return get<bool>(key); }
	std::optional<std::int64_t> getInt(std::string_view key) const override { return get<std::int64_t>(key); }
	std::optional<double> getFloat(std::string_view key) const override { return get<double>(key); }
	std::optional<std::string> getString(std::string_view key) const override { return get<std::string>(key); }
};

// What a game with the settings `s` would hand to load(): every key with its value in the type of the setting.
MapSource sourceOf(const Settings& s) {
	MapSource m;
	for (const Definition& d : definitions()) {
		const double v = valueOf(s, d.key).value_or(0.0);
		const std::string key(d.key);
		switch (d.kind) {
			case Kind::Bool: m.values[key] = v != 0.0; break;
			case Kind::Int: m.values[key] = static_cast<std::int64_t>(v); break;
			case Kind::Float: m.values[key] = v; break;
			case Kind::Choice: m.values[key] = std::string(choiceName(d.choices, static_cast<int>(v))); break;
		}
	}
	return m;
}

bool kebab(std::string_view s) {
	if (s.empty() || s.front() == '-' || s.back() == '-') return false;
	for (std::size_t i = 0; i < s.size(); ++i) {
		const char c = s[i];
		const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
		if (!ok) return false;
		if (c == '-' && i + 1 < s.size() && s[i + 1] == '-') return false;  // no empty word
	}
	return true;
}

// A value of `d` that is not its default and is allowed.
double otherValue(const Definition& d) {
	switch (d.kind) {
		case Kind::Bool: return d.def != 0.0 ? 0.0 : 1.0;
		case Kind::Int: return d.def == d.lo ? d.lo + 1 : d.lo;
		case Kind::Float: return d.def == d.lo ? (d.lo + d.hi) / 2.0 : d.lo;
		case Kind::Choice: return d.def == 0.0 ? 1.0 : 0.0;
	}
	return d.def;
}

// Raw settings, many of them out of range, for the tests that must hold for every input.
Settings randomSettings(Rng& rng) {
	Settings s;
	for (const Definition& d : definitions()) {
		double v = d.def;
		switch (d.kind) {
			case Kind::Bool: v = rng.chance(0.5) ? 1.0 : 0.0; break;
			case Kind::Int:
			case Kind::Float: {
				const double span = d.hi - d.lo;
				switch (rng.below(9)) {
					case 0: v = d.lo; break;
					case 1: v = d.hi; break;
					case 2: v = d.lo - 1; break;
					case 3: v = d.hi + 1; break;
					case 4: v = d.kind == Kind::Float ? kNaN : -1e15; break;
					case 5: v = d.kind == Kind::Float ? kInf : 1e15; break;
					case 6: v = d.kind == Kind::Float ? -kInf : 0.0; break;
					default: v = d.lo + span * static_cast<double>(rng.below(1001)) / 1000.0; break;
				}
				if (d.kind == Kind::Int) v = std::round(v);
				break;
			}
			case Kind::Choice: v = static_cast<double>(rng.below(static_cast<std::uint64_t>(d.hi) + 4)); break;
		}
		assign(s, d.key, v);
	}
	return s;
}

} // namespace

TEST(settings_table_is_consistent) {
	const auto defs = definitions();
	REQUIRE(defs.size() >= 20);
	std::set<std::string> keys;
	for (const Definition& d : defs) {
		const std::string key(d.key);
		CHECK(kebab(d.key));
		CHECK(keys.insert(key).second);  // no key twice
		CHECK(d.lo <= d.def && d.def <= d.hi);
		CHECK(findDefinition(d.key) == &d);
		switch (d.kind) {
			case Kind::Bool:
				CHECK(d.lo == 0.0 && d.hi == 1.0);
				CHECK(d.def == 0.0 || d.def == 1.0);
				CHECK(d.choices.empty());
				break;
			case Kind::Int:
				CHECK(d.lo < d.hi);
				CHECK(d.lo == std::floor(d.lo) && d.hi == std::floor(d.hi) && d.def == std::floor(d.def));
				CHECK(d.choices.empty());
				break;
			case Kind::Float:
				CHECK(d.lo < d.hi);
				CHECK(std::isfinite(d.lo) && std::isfinite(d.hi));
				CHECK(d.choices.empty());
				break;
			case Kind::Choice: {
				const int n = choiceCount(d.choices);
				CHECK(n >= 2);
				CHECK(d.lo == 0.0);
				CHECK(d.hi == static_cast<double>(n - 1));
				std::set<std::string> names;
				for (int i = 0; i < n; ++i) {
					CHECK(kebab(choiceName(d.choices, i)));
					CHECK(names.insert(std::string(choiceName(d.choices, i))).second);
				}
				break;
			}
		}
		// The default of the struct is the default of the table.
		CHECK_EQ(valueOf(Settings{}, d.key).value_or(-12345.0), d.def);
	}
	CHECK(findDefinition("no-such-setting") == nullptr);
	CHECK(findDefinition("") == nullptr);
	CHECK(!valueOf(Settings{}, "no-such-setting").has_value());
	Settings s;
	CHECK(!assign(s, "no-such-setting", 1.0));
	CHECK(s == Settings{});
}

TEST(choice_lists) {
	CHECK_EQ(choiceCount(""), 0);
	CHECK_EQ(choiceCount("a"), 1);
	CHECK_EQ(choiceCount("a|b|c"), 3);
	CHECK(choiceName("a|bb|c", 0) == "a");
	CHECK(choiceName("a|bb|c", 1) == "bb");
	CHECK(choiceName("a|bb|c", 2) == "c");
	CHECK(choiceName("a|bb|c", 3).empty());
	CHECK(choiceName("a|bb|c", -1).empty());
	CHECK(choiceName("", 0).empty());
	CHECK_EQ(choiceIndex("a|bb|c", "a"), 0);
	CHECK_EQ(choiceIndex("a|bb|c", "bb"), 1);
	CHECK_EQ(choiceIndex("a|bb|c", "c"), 2);
	CHECK_EQ(choiceIndex("a|bb|c", "b"), -1);   // only whole names
	CHECK_EQ(choiceIndex("a|bb|c", "bbb"), -1);
	CHECK_EQ(choiceIndex("a|bb|c", ""), -1);
	CHECK_EQ(choiceIndex("a|bb|c", "a|bb"), -1);
	CHECK_EQ(choiceIndex("pip|pipe", "pip"), 0);
	CHECK_EQ(choiceIndex("pip|pipe", "pipe"), 1);
	// The real lists, with the enumerators they stand for.
	const Definition* mode = findDefinition("viewer-mode");
	REQUIRE(mode != nullptr);
	CHECK_EQ(choiceIndex(mode->choices, "pip"), static_cast<int>(ViewerMode::Pip));
	CHECK_EQ(choiceIndex(mode->choices, "fullscreen"), static_cast<int>(ViewerMode::Fullscreen));
	CHECK_EQ(choiceIndex(mode->choices, "window"), static_cast<int>(ViewerMode::Window));
	const Definition* cam = findDefinition("camera-mode");
	REQUIRE(cam != nullptr);
	CHECK_EQ(choiceIndex(cam->choices, "follow-edits"), static_cast<int>(CameraChoice::FollowEdits));
	CHECK_EQ(choiceIndex(cam->choices, "follow-editor"), static_cast<int>(CameraChoice::FollowEditor));
	CHECK_EQ(choiceIndex(cam->choices, "fit-level"), static_cast<int>(CameraChoice::FitLevel));
	CHECK_EQ(choiceIndex(cam->choices, "free"), static_cast<int>(CameraChoice::Free));
}

// What the design asks for, written out so that changing a default is a decision and not an accident.
TEST(the_defaults_are_the_designed_ones) {
	const Settings s;
	CHECK(s.recordEnabled);
	CHECK_EQ(s.autosaveSeconds, 5);
	CHECK(s.durableAutosave);
	CHECK_EQ(s.idlePauseMinutes, 2);
	CHECK(s.retentionEnabled);
	CHECK_EQ(s.retentionMaxGb, 4.0);
	CHECK_EQ(s.retentionMaxAgeDays, 0);   // a level you come back to after a year still has its history
	CHECK_EQ(s.retentionMinKeep, 5);
	CHECK(s.viewerMode == ViewerMode::Pip);
	CHECK(!s.separateWindow);
	CHECK(s.cameraMode == CameraChoice::FollowEdits);
	CHECK(s.highlightEdits);
	CHECK_EQ(s.highlightMs, 700);
	CHECK_EQ(s.defaultSpeed, 1.0);
	CHECK_EQ(s.fitSeconds, 30);
	CHECK_EQ(s.jumpSeconds, 5);
	CHECK(s.idleSkip);                   // gaps over 3 s play as 0.5 s
	CHECK_EQ(s.idleSkipAfterSeconds, 3.0);
	CHECK_EQ(s.idleSkipToSeconds, 0.5);
	CHECK(!s.adaptiveSpeed);
	CHECK_EQ(s.adaptiveStrength, 0.5);
	CHECK(!s.loopPlayback);
	CHECK(s.liveFollow);
	CHECK_EQ(s.liveCatchUpSpeed, 32.0);  // catch up at 32x ...
	CHECK_EQ(s.liveLagSeconds, 1.0);     // ... then follow about a second behind
	CHECK_EQ(s.liveMemoryMb, 256);
	CHECK_EQ(s.maxNodes, 12000);
	CHECK_EQ(s.frameBudgetMs, 4.0);
}

// The default settings must hand every module the configuration the earlier phases were built and tested with.
TEST(default_settings_give_the_defaults_of_the_modules) {
	const Settings s;
	{
		const store::StoragePolicy want, got = storagePolicy(s);
		CHECK_EQ(got.autosaveIntervalMs, want.autosaveIntervalMs);
		CHECK_EQ(got.durableAutosave, want.durableAutosave);
		CHECK_EQ(got.warnFileBytes, want.warnFileBytes);
		CHECK_EQ(got.retention.enabled, want.retention.enabled);
		CHECK_EQ(got.retention.maxTotalBytes, want.retention.maxTotalBytes);
		CHECK_EQ(got.retention.maxAgeDays, want.retention.maxAgeDays);
		CHECK_EQ(got.retention.minKeep, want.retention.minKeep);
	}
	{
		const rec::PipelineConfig want, got = pipelineConfig(s);
		CHECK_EQ(got.flushIntervalMs, want.flushIntervalMs);
		CHECK_EQ(got.durableFlush, want.durableFlush);
		CHECK_EQ(got.keyframeEveryEvents, want.keyframeEveryEvents);
		CHECK_EQ(got.keyframeEveryActiveMs, want.keyframeEveryActiveMs);
		CHECK_EQ(got.maxRecordsPerEvent, want.maxRecordsPerEvent);
	}
	{
		const rec::RecorderConfig want, got = recorderConfig(s);
		CHECK_EQ(got.settleMs, want.settleMs);
		CHECK_EQ(got.watchMs, want.watchMs);
		CHECK_EQ(got.watchPollMs, want.watchPollMs);
		CHECK_EQ(got.watchMaxSelection, want.watchMaxSelection);
		CHECK_EQ(got.idleMs, want.idleMs);
		CHECK_EQ(got.thoroughOnSave, want.thoroughOnSave);
		CHECK_EQ(got.burstFlushes, want.burstFlushes);
		CHECK_EQ(got.burstWindowMs, want.burstWindowMs);
		CHECK_EQ(got.gdVersion, want.gdVersion);
		CHECK(got.modVersion == want.modVersion);
		CHECK_EQ(got.recordingFlags, want.recordingFlags);
		CHECK_EQ(got.cosmeticSampleMs, want.cosmeticSampleMs);
		CHECK_EQ(got.costSampleMask, want.costSampleMask);
	}
	{
		const replay::EngineConfig want, got = engineConfig(s);
		CHECK_EQ(got.warp.idleCompression, want.warp.idleCompression);
		CHECK_EQ(got.warp.idleThresholdMs, want.warp.idleThresholdMs);
		CHECK_EQ(got.warp.idleCompressedMs, want.warp.idleCompressedMs);
		CHECK_EQ(got.warp.adaptive, want.warp.adaptive);
		CHECK_EQ(got.warp.adaptiveMin, want.warp.adaptiveMin);
		CHECK_EQ(got.warp.adaptiveMax, want.warp.adaptiveMax);
		CHECK_EQ(got.warp.adaptiveStrength, want.warp.adaptiveStrength);
		CHECK_EQ(got.warp.adaptiveMinEvents, want.warp.adaptiveMinEvents);
		CHECK_EQ(got.clock.minSpeed, want.clock.minSpeed);
		CHECK_EQ(got.clock.maxSpeed, want.clock.maxSpeed);
		CHECK_EQ(got.clock.defaultSpeed, want.clock.defaultSpeed);
		CHECK_EQ(got.clock.maxFrameDtMs, want.clock.maxFrameDtMs);
		CHECK_EQ(got.readBatch, want.readBatch);
		CHECK_EQ(got.restoreThresholdEvents, want.restoreThresholdEvents);
		CHECK_EQ(got.warpRebuildIntervalMs, want.warpRebuildIntervalMs);
	}
	{
		const view::ViewConfig want, got = viewConfig(s);
		CHECK_EQ(got.scene.maxNodes, want.scene.maxNodes);
		CHECK_EQ(got.scene.frameBudgetMs, want.scene.frameBudgetMs);
		CHECK_EQ(got.scene.boxBelowPx, want.scene.boxBelowPx);
		CHECK_EQ(got.scene.cellBelowPx, want.scene.cellBelowPx);
		CHECK(got.camera.mode == want.camera.mode);
		CHECK(got.camera.mode == view::CameraMode::FollowEdits);
		CHECK_EQ(got.camera.smoothingMs, want.camera.smoothingMs);
		CHECK_EQ(got.highlights.enabled, want.highlights.enabled);
		CHECK_EQ(got.highlights.durationMs, want.highlights.durationMs);
		CHECK_EQ(got.highlights.maxActive, want.highlights.maxActive);
		CHECK_EQ(got.activityScan, want.activityScan);
	}
	{
		const ui::ViewerConfig want, got = viewerConfig(s);
		CHECK(got.openMode == want.openMode);
		CHECK(got.openMode == ui::Mode::Pip);
		CHECK_EQ(got.session.fitTargetMs, want.session.fitTargetMs);
		CHECK_EQ(got.session.jumpMs, want.session.jumpMs);
		CHECK_EQ(got.session.bookmarkNudgeMs, want.session.bookmarkNudgeMs);
		CHECK(got.session.live == want.session.live);
		CHECK(got.session.live.follow);
		CHECK_EQ(got.session.live.catchUpSpeed, 32.0);
		CHECK_EQ(got.session.live.lagMs, 1000.0);
		CHECK_EQ(got.session.loop, want.session.loop);
		CHECK(!got.session.loop);
		CHECK(!got.ui.windowButton);  // the window button is offered only while "separate window" is on (the struct's own default is on)
	}
	CHECK_EQ(liveMemoryBytes(s), std::uint64_t{256} << 20);
}

TEST(every_setting_is_read_by_its_own_key) {
	// One setting at a time away from its default: only that one changes, so no key is wired to another's member.
	for (const Definition& d : definitions()) {
		const double want = otherValue(d);
		Settings s;
		REQUIRE(assign(s, d.key, want));
		MapSource src = sourceOf(Settings{});
		const MapSource full = sourceOf(s);
		src.values[std::string(d.key)] = full.values.at(std::string(d.key));
		std::vector<Problem> problems;
		const Settings got = load(src, &problems);
		CHECK(problems.empty());
		for (const Definition& other : definitions()) {
			const double expect = other.key == d.key ? want : other.def;
			CHECK_EQ(valueOf(got, other.key).value_or(-1.0), expect);
		}
	}
}

TEST(a_full_source_loads_back_what_was_put_in) {
	Rng rng(7);
	for (int i = 0; i < vt::runs(200); ++i) {
		const Settings clean = sanitized(randomSettings(rng));
		std::vector<Problem> problems;
		const Settings got = load(sourceOf(clean), &problems);
		CHECK(got == clean);
		CHECK(problems.empty());
	}
}

TEST(loading_what_is_missing_or_of_the_wrong_type) {
	{
		std::vector<Problem> problems;
		const Settings got = load(MapSource{}, &problems);
		CHECK(got == Settings{});
		CHECK_EQ(problems.size(), definitions().size());  // each setting is reported once
		std::set<std::string> keys;
		for (const Problem& p : problems) {
			keys.insert(p.key);
			CHECK(p.what.find("default") != std::string::npos);
		}
		CHECK_EQ(keys.size(), definitions().size());
	}
	{
		// The wrong type: text where a switch is expected, a switch where a number is expected, a whole number where a
		// fractional one is expected, a number where a choice is expected.
		MapSource src = sourceOf(Settings{});
		src.values["record-enabled"] = std::string("yes");
		src.values["autosave-seconds"] = true;
		src.values["retention-max-gb"] = std::int64_t{9};
		src.values["viewer-mode"] = std::int64_t{2};
		std::vector<Problem> problems;
		const Settings got = load(src, &problems);
		CHECK(got == Settings{});
		CHECK_EQ(problems.size(), 4u);
		std::set<std::string> keys;
		for (const Problem& p : problems) keys.insert(p.key);
		CHECK(keys == (std::set<std::string>{"record-enabled", "autosave-seconds", "retention-max-gb", "viewer-mode"}));
	}
	{
		// Nothing asked: not an error to pass no problem list.
		const Settings got = load(MapSource{}, nullptr);
		CHECK(got == Settings{});
	}
}

TEST(loading_a_choice_that_is_not_one_of_the_names) {
	MapSource src = sourceOf(Settings{});
	src.values["viewer-mode"] = std::string("tiny");
	src.values["camera-mode"] = std::string("");
	std::vector<Problem> problems;
	const Settings got = load(src, &problems);
	CHECK(got == Settings{});
	REQUIRE_EQ(problems.size(), 2u);
	for (const Problem& p : problems) CHECK(p.what.find("not one of") != std::string::npos);

	src.values["viewer-mode"] = std::string("fullscreen");
	src.values["camera-mode"] = std::string("free");
	problems.clear();
	const Settings ok = load(src, &problems);
	CHECK(problems.empty());
	CHECK(ok.viewerMode == ViewerMode::Fullscreen);
	CHECK(ok.cameraMode == CameraChoice::Free);
	// Names are matched whole and exactly (case matters: Geode only lets the listed strings through).
	src.values["viewer-mode"] = std::string("Fullscreen");
	problems.clear();
	CHECK(load(src, &problems).viewerMode == ViewerMode::Pip);
	CHECK_EQ(problems.size(), 1u);
}

TEST(loading_a_value_out_of_range) {
	MapSource src = sourceOf(Settings{});
	src.values["autosave-seconds"] = std::int64_t{100000};
	src.values["idle-pause-minutes"] = std::int64_t{-5};
	src.values["default-speed"] = 500.0;
	src.values["adaptive-strength"] = -0.25;
	src.values["live-lag-seconds"] = kNaN;
	std::vector<Problem> problems;
	const Settings got = load(src, &problems);
	CHECK_EQ(got.autosaveSeconds, 300);
	CHECK_EQ(got.idlePauseMinutes, 1);
	CHECK_EQ(got.defaultSpeed, 64.0);
	CHECK_EQ(got.adaptiveStrength, 0.0);
	CHECK_EQ(got.liveLagSeconds, 1.0);  // NaN: the default
	REQUIRE_EQ(problems.size(), 5u);
	for (const Problem& p : problems) {
		const bool nan = p.key == "live-lag-seconds";
		CHECK(p.what.find(nan ? "not a number" : "outside") != std::string::npos);
	}
}

TEST(sanitizing_clamps_every_number_and_choice) {
	for (const Definition& d : definitions()) {
		const auto sane = [&](double raw) {
			Settings s;
			assign(s, d.key, raw);
			return valueOf(sanitized(s), d.key).value_or(-99999.0);
		};
		switch (d.kind) {
			case Kind::Bool:
				CHECK_EQ(sane(0.0), 0.0);
				CHECK_EQ(sane(1.0), 1.0);
				break;
			case Kind::Int:
			case Kind::Float:
				CHECK_EQ(sane(d.lo), d.lo);
				CHECK_EQ(sane(d.hi), d.hi);
				CHECK_EQ(sane(d.lo - 1.0), d.lo);
				CHECK_EQ(sane(d.hi + 1.0), d.hi);
				CHECK_EQ(sane(-1e12), d.lo);
				CHECK_EQ(sane(1e12), d.hi);
				if (d.kind == Kind::Float) {
					CHECK_EQ(sane(-kInf), d.lo);
					CHECK_EQ(sane(kInf), d.hi);
					CHECK_EQ(sane(kNaN), d.def);
					CHECK_EQ(sane((d.lo + d.hi) / 2.0), (d.lo + d.hi) / 2.0);
				}
				break;
			case Kind::Choice:
				for (int i = 0; i < choiceCount(d.choices); ++i) CHECK_EQ(sane(i), static_cast<double>(i));
				CHECK_EQ(sane(d.hi + 1.0), d.def);
				CHECK_EQ(sane(200.0), d.def);
				CHECK_EQ(sane(1e9), d.def);
				CHECK_EQ(sane(kNaN), d.def);
				break;
		}
	}
}

TEST(sanitizing_is_idempotent_and_keeps_what_is_valid) {
	Rng rng(11);
	for (int i = 0; i < vt::runs(300); ++i) {
		const Settings raw = randomSettings(rng);
		const Settings once = sanitized(raw);
		CHECK(sanitized(once) == once);
		for (const Definition& d : definitions()) {
			const double v = valueOf(once, d.key).value_or(kNaN);
			CHECK(v >= d.lo && v <= d.hi);
			if (d.kind == Kind::Int) CHECK(v == std::floor(v));
			// A value that was allowed is left alone.
			const double before = valueOf(raw, d.key).value_or(kNaN);
			if (before >= d.lo && before <= d.hi) CHECK_EQ(v, before);
		}
	}
}

TEST(each_setting_changes_what_it_says) {
	const auto with = [](auto&& edit) {
		Settings s;
		edit(s);
		return s;
	};
	// recording and storage
	{
		const Settings s = with([](Settings& x) { x.autosaveSeconds = 12; x.durableAutosave = false; });
		CHECK_EQ(storagePolicy(s).autosaveIntervalMs, 12'000u);
		CHECK(!storagePolicy(s).durableAutosave);
		CHECK_EQ(pipelineConfig(s).flushIntervalMs, 12'000u);
		CHECK(!pipelineConfig(s).durableFlush);
		CHECK_EQ(recorderConfig(with([](Settings& x) { x.idlePauseMinutes = 7; })).idleMs, 420'000u);
	}
	{
		const store::StoragePolicy p = storagePolicy(with([](Settings& x) {
			x.retentionEnabled = false;
			x.retentionMaxGb = 2.5;
			x.retentionMaxAgeDays = 90;
			x.retentionMinKeep = 12;
		}));
		CHECK(!p.retention.enabled);
		CHECK_EQ(p.retention.maxTotalBytes, 2'684'354'560u);  // 2.5 GiB
		CHECK_EQ(p.retention.maxAgeDays, 90u);
		CHECK_EQ(p.retention.minKeep, 12u);
		CHECK_EQ(storagePolicy(with([](Settings& x) { x.retentionMaxGb = 0.0; })).retention.maxTotalBytes, 0u);  // 0 = no limit
		CHECK_EQ(storagePolicy(with([](Settings& x) { x.retentionMaxGb = 1000.0; })).retention.maxTotalBytes, 1'073'741'824'000u);
	}
	// playback
	{
		const replay::EngineConfig c = engineConfig(with([](Settings& x) {
			x.defaultSpeed = 8.0;
			x.idleSkip = false;
			x.idleSkipAfterSeconds = 10.0;
			x.idleSkipToSeconds = 1.5;
			x.adaptiveSpeed = true;
			x.adaptiveStrength = 0.8;
		}));
		CHECK_EQ(c.clock.defaultSpeed, 8.0);
		CHECK(!c.warp.idleCompression);
		CHECK_EQ(c.warp.idleThresholdMs, 10'000u);
		CHECK_EQ(c.warp.idleCompressedMs, 1'500u);
		CHECK(c.warp.adaptive);
		CHECK_EQ(c.warp.adaptiveStrength, 0.8);
		// "play it as ..." is never longer than "gaps longer than ...": the warp's own rule, which the settings do not bypass
		const replay::EngineConfig capped = engineConfig(with([](Settings& x) {
			x.idleSkipAfterSeconds = 2.0;
			x.idleSkipToSeconds = 5.0;
		}));
		CHECK_EQ(capped.warp.idleThresholdMs, 2'000u);
		CHECK_EQ(capped.warp.idleCompressedMs, 2'000u);
		CHECK_EQ(engineConfig(with([](Settings& x) { x.idleSkipAfterSeconds = 0.5; })).warp.idleThresholdMs, 500u);
	}
	// the view
	{
		const view::ViewConfig c = viewConfig(with([](Settings& x) {
			x.maxNodes = 5000;
			x.frameBudgetMs = 8.0;
			x.highlightEdits = false;
			x.highlightMs = 1500;
		}));
		CHECK_EQ(c.scene.maxNodes, 5000u);
		CHECK_EQ(c.scene.frameBudgetMs, 8.0);
		CHECK(!c.highlights.enabled);
		CHECK_EQ(c.highlights.durationMs, 1500.0);
		const auto camera = [&](CameraChoice choice) {
			return viewConfig(with([&](Settings& x) { x.cameraMode = choice; })).camera.mode;
		};
		CHECK(camera(CameraChoice::FollowEdits) == view::CameraMode::FollowEdits);
		CHECK(camera(CameraChoice::FollowEditor) == view::CameraMode::FollowEditor);
		CHECK(camera(CameraChoice::FitLevel) == view::CameraMode::FitLevel);
		CHECK(camera(CameraChoice::Free) == view::CameraMode::Free);
	}
	// the viewer
	{
		const ui::ViewerConfig c = viewerConfig(with([](Settings& x) { x.fitSeconds = 60; x.jumpSeconds = 10; }));
		CHECK_EQ(c.session.fitTargetMs, 60'000u);
		CHECK_EQ(c.session.jumpMs, 10'000.0);
		const auto mode = [&](ViewerMode m, bool window) {
			return viewerConfig(with([&](Settings& x) { x.viewerMode = m; x.separateWindow = window; }));
		};
		CHECK(mode(ViewerMode::Pip, false).openMode == ui::Mode::Pip);
		CHECK(mode(ViewerMode::Pip, true).openMode == ui::Mode::Pip);
		CHECK(mode(ViewerMode::Fullscreen, false).openMode == ui::Mode::Fullscreen);
		CHECK(mode(ViewerMode::Fullscreen, true).openMode == ui::Mode::Fullscreen);
		CHECK(mode(ViewerMode::Window, true).openMode == ui::Mode::Window);
		CHECK(mode(ViewerMode::Window, false).openMode == ui::Mode::Pip);  // no window without the "separate window" switch
		CHECK(mode(ViewerMode::Pip, true).ui.windowButton);
		CHECK(!mode(ViewerMode::Pip, false).ui.windowButton);
	}
	// live and loop
	{
		const ui::ViewerConfig c = viewerConfig(with([](Settings& x) {
			x.liveFollow = false;
			x.liveCatchUpSpeed = 8.0;
			x.liveLagSeconds = 2.5;
			x.loopPlayback = true;
		}));
		CHECK(!c.session.live.follow);
		CHECK_EQ(c.session.live.catchUpSpeed, 8.0);
		CHECK_EQ(c.session.live.lagMs, 2500.0);
		CHECK(c.session.loop);
		CHECK(viewerConfig(with([](Settings& x) { x.liveFollow = true; })).session.live.follow);
		CHECK_EQ(viewerConfig(with([](Settings& x) { x.liveLagSeconds = 0.0; })).session.live.lagMs, 0.0);
		CHECK_EQ(viewerConfig(with([](Settings& x) { x.liveLagSeconds = 30.0; })).session.live.lagMs, 30'000.0);
		CHECK_EQ(viewerConfig(with([](Settings& x) { x.liveCatchUpSpeed = 64.0; })).session.live.catchUpSpeed, 64.0);
	}
	CHECK_EQ(liveMemoryBytes(with([](Settings& x) { x.liveMemoryMb = 64; })), std::uint64_t{64} << 20);
	CHECK_EQ(liveMemoryBytes(with([](Settings& x) { x.liveMemoryMb = 2048; })), std::uint64_t{2048} << 20);
}

// Whatever is in the settings, every module is handed a configuration it accepts as it is.
TEST(whatever_the_settings_every_config_is_accepted_unchanged) {
	Rng rng(23);
	for (int i = 0; i < vt::runs(400); ++i) {
		const Settings raw = randomSettings(rng);
		const Settings s = sanitized(raw);

		const store::StoragePolicy p = storagePolicy(raw);
		const store::StoragePolicy q = store::sanitized(p);
		CHECK_EQ(p.autosaveIntervalMs, q.autosaveIntervalMs);
		CHECK_EQ(p.retention.minKeep, q.retention.minKeep);
		CHECK_EQ(p.retention.maxAgeDays, q.retention.maxAgeDays);
		CHECK(p.autosaveIntervalMs >= 1'000 && p.autosaveIntervalMs <= 300'000);
		CHECK_EQ(p.autosaveIntervalMs, static_cast<std::uint64_t>(s.autosaveSeconds) * 1000);
		CHECK_EQ(pipelineConfig(raw).flushIntervalMs, p.autosaveIntervalMs);
		CHECK_EQ(pipelineConfig(raw).durableFlush, p.durableAutosave);
		CHECK(recorderConfig(raw).idleMs >= 60'000 && recorderConfig(raw).idleMs <= 3'600'000);

		const replay::EngineConfig e = engineConfig(raw);
		const replay::WarpConfig w = replay::sanitized(e.warp);
		CHECK_EQ(e.warp.idleThresholdMs, w.idleThresholdMs);
		CHECK_EQ(e.warp.idleCompressedMs, w.idleCompressedMs);
		CHECK_EQ(e.warp.adaptiveStrength, w.adaptiveStrength);
		CHECK(e.warp.idleCompressedMs <= e.warp.idleThresholdMs);
		CHECK(e.warp.idleThresholdMs >= replay::kMinGapMs);
		CHECK(e.clock.defaultSpeed >= e.clock.minSpeed && e.clock.defaultSpeed <= e.clock.maxSpeed);

		const view::ViewConfig v = viewConfig(raw);
		CHECK(v.scene.maxNodes >= 1000 && v.scene.maxNodes <= 100000);
		CHECK(v.scene.frameBudgetMs >= 1.0 && v.scene.frameBudgetMs <= 16.0);
		CHECK(v.highlights.durationMs >= 100.0 && v.highlights.durationMs <= 5000.0);

		const ui::ViewerConfig c = viewerConfig(raw);
		CHECK(c.session.fitTargetMs >= 5'000 && c.session.fitTargetMs <= 600'000);
		CHECK(c.session.jumpMs >= 1'000.0 && c.session.jumpMs <= 60'000.0);
		CHECK(c.session.live.catchUpSpeed >= 2.0 && c.session.live.catchUpSpeed <= 64.0);
		CHECK(c.session.live.lagMs >= 0.0 && c.session.live.lagMs <= 30'000.0);
		CHECK(c.openMode == ui::Mode::Pip || c.openMode == ui::Mode::Fullscreen || c.openMode == ui::Mode::Window);
		if (c.openMode == ui::Mode::Window) CHECK(s.separateWindow);

		const std::uint64_t live = liveMemoryBytes(raw);
		CHECK(live >= (std::uint64_t{16} << 20) && live <= (std::uint64_t{2048} << 20));
	}
}
