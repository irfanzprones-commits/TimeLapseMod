#include "gd/export_host.hpp"

#include <Geode/Geode.hpp>

#include <chrono>
#include <ctime>

#include "core/video/ffmpeg.hpp"
#include "core/video/options.hpp"
#include "gd/open_job.hpp"
#include "gd/recorder_host.hpp"
#include "gd/settings_host.hpp"

using namespace geode::prelude;

namespace ltl::gd {

namespace {

std::filesystem::path toPath(asp::fs::Path const& p) {
	std::string const utf8 = p.string();
	return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::filesystem::path settingPath(char const* key) {
	try {
		return toPath(Mod::get()->getSettingValue<asp::fs::Path>(key));
	} catch (...) {
		return {};
	}
}

} // namespace

namespace {

std::string utf8Of(std::filesystem::path const& p) {
	std::u8string const u = p.u8string();
	return std::string(reinterpret_cast<char const*>(u.data()), u.size());
}

std::filesystem::path pathOf(std::string const& utf8) {
	return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

// A folder the mod's loader owns, whatever path type it hands out.
template <class P>
std::filesystem::path fsPath(P const& p) {
	if constexpr (std::is_convertible_v<P, std::filesystem::path>) return p;
	else return toPath(p);
}

// A choice made in the Export tab stands until the player changes the matching setting (whichever is newer wins).
std::filesystem::path chosenOver(char const* key, std::filesystem::path const& setting) {
	std::string const chosen = Mod::get()->getSavedValue<std::string>(std::string(key) + "-chosen", std::string());
	std::string const over = Mod::get()->getSavedValue<std::string>(std::string(key) + "-chosen-over", std::string());
	return !chosen.empty() && over == utf8Of(setting) ? pathOf(chosen) : setting;
}

void choose(char const* key, std::filesystem::path const& value) {
	Mod::get()->setSavedValue<std::string>(std::string(key) + "-chosen", utf8Of(value));
	Mod::get()->setSavedValue<std::string>(std::string(key) + "-chosen-over", utf8Of(settingPath(key)));
}

} // namespace

std::filesystem::path configuredFfmpeg() { return chosenOver("ffmpeg-path", settingPath("ffmpeg-path")); }
void chooseFfmpeg(std::filesystem::path const& path) { choose("ffmpeg-path", path); }
void chooseExportFolder(std::filesystem::path const& folder) { choose("export-folder", folder); }

std::filesystem::path ffmpegInstallDir() { return toPath(Mod::get()->getSaveDir() / "ffmpeg"); }

ltl::video::LocateSpec ffmpegLocateSpec() {
	ltl::video::LocateSpec spec;
	std::string const chosen = ltl::video::cleanToolPath(utf8Of(configuredFfmpeg()));
	if (!chosen.empty()) spec.custom = pathOf(chosen);
	auto const add = [&spec](std::filesystem::path const& dir, char const* where) {
		if (dir.empty()) return;
		spec.places.push_back({dir / spec.exeName, where});
		spec.places.push_back({dir / "bin" / spec.exeName, where});
	};
	add(ffmpegInstallDir(), "downloaded by the mod");
	add(fsPath(Mod::get()->getConfigDir()), "the mod's config folder");
	add(fsPath(Mod::get()->getConfigDir()) / "ffmpeg", "the mod's config folder");
	add(fsPath(Mod::get()->getResourcesDir()), "the mod's resources");
	add(fsPath(geode::dirs::getGameDir()), "the Geometry Dash folder");
	for (std::filesystem::path const& dir : ltl::video::searchPathDirs()) spec.places.push_back({dir / spec.exeName, "PATH"});
	for (std::filesystem::path const& dir : ltl::video::windowsFfmpegDirs(ltl::video::environmentUtf8))
		spec.places.push_back({dir / spec.exeName, "installed on this PC"});
	spec.logFile = ffmpegInstallDir() / "check.log";
	return spec;
}

std::filesystem::path exportFolder() {
	std::filesystem::path dir = chosenOver("export-folder", settingPath("export-folder"));
	if (dir.empty()) dir = toPath(Mod::get()->getSaveDir() / "exports");
	std::error_code ec;
	std::filesystem::create_directories(dir, ec);
	return dir;
}

std::string ffmpegDownloadUrl() { return "https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip"; }

std::filesystem::path newOutputPath(std::string const& levelName, std::string_view extension) {
	std::time_t const now = std::time(nullptr);
	std::tm local{};
#ifdef _WIN32
	localtime_s(&local, &now);
#else
	localtime_r(&now, &local);
#endif
	char stamp[32];
	std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H-%M-%S", &local);
	std::string const base = ltl::video::safeFileName(levelName.empty() ? "Timelapse" : levelName) + " " + stamp;
	std::filesystem::path const dir = exportFolder();
	for (int n = 0; n < 1000; ++n) {
		std::string name = base + (n ? " (" + std::to_string(n) + ")" : std::string()) + "." + std::string(extension);
		std::filesystem::path const path = dir / std::filesystem::path(std::u8string(name.begin(), name.end()));
		std::error_code ec;
		if (!std::filesystem::exists(path, ec)) return path;
	}
	return dir / std::filesystem::path(base + "." + std::string(extension));
}

// ---- the draft

ExportDraft& ExportDraft::get() {
	static ExportDraft draft;
	return draft;
}

void ExportDraft::forgetRecording() {
	if (m_opening) m_opening->cancel();
	m_opening.reset();  // (joins the worker: it stops at its next check)
	m_engine.reset();
	m_phase = Phase::Idle;
	m_error.clear();
}

void ExportDraft::open(bool fresh) {
	if (!fresh && (m_phase == Phase::Ready || m_phase == Phase::Opening)) return;
	forgetRecording();
	levelName = recorderStatus().levelName;
	RecordingSource src = recordingSource(nullptr);  // no live feed: the file as it is now, after the writer has flushed it
	if (!src.whyNot.empty()) {
		m_phase = Phase::Failed;
		m_error = src.whyNot;
		return;
	}
	m_opening = std::make_unique<ltl::ui::AsyncOpen>(recordingOpenJob(std::move(src), ltl::settings::engineConfig(settings()), nullptr));
	m_phase = Phase::Opening;
}

void ExportDraft::poll() {
	if (m_phase != Phase::Opening || !m_opening || !m_opening->finished()) return;
	if (m_opening->state() == ltl::ui::AsyncOpen::State::Done) {
		m_engine = m_opening->take();
		m_phase = m_engine ? Phase::Ready : Phase::Failed;
		if (!m_engine) m_error = "The recording could not be read";
	} else {
		m_phase = Phase::Failed;
		m_error = m_opening->error().empty() ? "The recording could not be read" : m_opening->error();
	}
	m_opening.reset();
}

std::unique_ptr<ltl::replay::ReplayEngine> ExportDraft::take() {
	std::unique_ptr<ltl::replay::ReplayEngine> e = std::move(m_engine);
	m_phase = Phase::Idle;
	return e;
}

} // namespace ltl::gd
