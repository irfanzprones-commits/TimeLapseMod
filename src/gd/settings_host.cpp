#include "gd/settings_host.hpp"

#include <Geode/Geode.hpp>

#include <atomic>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace geode::prelude;

namespace ltl::gd {

namespace {

std::atomic<std::uint32_t> g_changes{0};  // bumped by the listener (whatever thread Geode calls it on)

// The cache (main thread): what the last read gave, and the value of g_changes it was read at.
ltl::settings::Settings g_cached;
std::uint32_t g_readAt = ~std::uint32_t{0};
std::string g_lastProblems;  // so that the same problems are not logged again at every read

// The setting called `key` as the class `S`, or null when there is no such setting or it is of another type (Geode's own
// getSettingValue<T> gives a zero value then, which would pass for a real one).
template <class S>
std::shared_ptr<S> settingAs(std::string_view key) {
	auto base = Mod::get()->getSetting(key);
	if (!base) return nullptr;
	return geode::cast::typeinfo_pointer_cast<S>(base);
}

class GeodeSettings final : public ltl::settings::ISettingsSource {
public:
	std::optional<bool> getBool(std::string_view key) const override {
		if (auto s = settingAs<BoolSettingV3>(key)) return s->getValue();
		return std::nullopt;
	}
	std::optional<std::int64_t> getInt(std::string_view key) const override {
		if (auto s = settingAs<IntSettingV3>(key)) return static_cast<std::int64_t>(s->getValue());
		return std::nullopt;
	}
	std::optional<double> getFloat(std::string_view key) const override {
		if (auto s = settingAs<FloatSettingV3>(key)) return s->getValue();
		return std::nullopt;
	}
	std::optional<std::string> getString(std::string_view key) const override {
		if (auto s = settingAs<StringSettingV3>(key)) return std::string(s->getValue().view());
		return std::nullopt;
	}
};

void logProblems(std::vector<ltl::settings::Problem> const& problems) {
	std::string text;
	for (auto const& p : problems) text += p.key + ": " + p.what + "\n";
	if (text == g_lastProblems) return;
	g_lastProblems = text;
	for (auto const& p : problems) log::warn("[LTL] setting \"{}\": {}", p.key, p.what);
}

} // namespace

void installSettingsWatch() noexcept {
	static bool installed = false;
	if (installed) return;
	installed = true;
	try {
		listenForAllSettingChanges([](std::string_view, std::shared_ptr<SettingV3>) { g_changes.fetch_add(1, std::memory_order_relaxed); });
	} catch (std::exception const& e) {
		log::error("[LTL] settings: the change watch could not be installed: {}", e.what());
	} catch (...) {
		log::error("[LTL] settings: the change watch could not be installed: unknown exception");
	}
}

std::uint32_t settingsGeneration() noexcept {
	return g_changes.load(std::memory_order_relaxed);
}

ltl::settings::Settings settings() noexcept {
	std::uint32_t const seen = g_changes.load(std::memory_order_relaxed);
	if (g_readAt == seen) return g_cached;
	g_readAt = seen;  // (also when the read below fails: it is tried again after the next change, not at every call)
	try {
		GeodeSettings source;
		std::vector<ltl::settings::Problem> problems;
		g_cached = ltl::settings::load(source, &problems);
		logProblems(problems);
	} catch (std::exception const& e) {
		log::error("[LTL] settings: could not be read ({}); the last ones stay", e.what());
	} catch (...) {
		log::error("[LTL] settings: could not be read; the last ones stay");
	}
	return g_cached;
}

} // namespace ltl::gd
