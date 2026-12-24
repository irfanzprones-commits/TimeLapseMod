#include "gd/export_panel.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/file.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <new>

#include "core/settings/settings.hpp"
#include "core/video/options.hpp"
#include "gd/export_host.hpp"
#include "gd/export_runner.hpp"
#include "gd/settings_host.hpp"

using namespace geode::prelude;

namespace ltl::gd {

namespace {

// Videos are rendered and encoded on Windows only (ffmpeg.exe, pipes); elsewhere the tab just says so.
#ifdef GEODE_IS_WINDOWS
constexpr bool kCanRender = true;
#else
constexpr bool kCanRender = false;
#endif

constexpr int kQualities[] = {12, 15, 18, 21, 24, 28, 32};
constexpr int kFitSeconds[] = {30, 60, 120, 300};
constexpr double kRenderBudgetMs = 16.0;  // per game frame, while exporting

int stepIn(int index, int direction, int count) { return ((index + direction) % count + count) % count; }

std::string clockText(double seconds) {
	auto const total = static_cast<long long>(std::max(0.0, seconds) + 0.5);
	char buf[32];
	if (total >= 3600) std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld", total / 3600, (total / 60) % 60, total % 60);
	else std::snprintf(buf, sizeof buf, "%lld:%02lld", total / 60, total % 60);
	return buf;
}

std::string utf8Of(std::filesystem::path const& p) {
	std::u8string const u = p.u8string();
	return std::string(reinterpret_cast<char const*>(u.data()), u.size());
}

std::filesystem::path pathOf(std::string const& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }

// What a file dialog hands back, whatever path type it uses.
template <class P>
std::filesystem::path dialogPath(P const& p) {
	if constexpr (std::is_convertible_v<P, std::filesystem::path>) return p;
	else return pathOf(std::string(p.string()));
}

// "ffmpeg version 7.1-essentials_build-www.gyan.dev Copyright (c) ..." -> the part before the copyright
std::string shortVersion(std::string const& line) {
	auto const at = line.find(" Copyright");
	return at == std::string::npos ? line : line.substr(0, at);
}

// One line of text asked of the player, in a popup of the game (which takes the keyboard like any other).
class TextPrompt final : public geode::Popup {
public:
	static void open(char const* title, std::string const& text, char const* placeholder, char const* allowed, std::size_t maxChars,
		std::function<void(std::string)> done) {
		auto* popup = new (std::nothrow) TextPrompt();
		if (popup && popup->init(title, text, placeholder, allowed, maxChars, std::move(done))) {
			popup->autorelease();
			popup->show();
			return;
		}
		delete popup;
		log::error("[LTL] export: the text box could not be made");
	}

private:
	bool init(char const* title, std::string const& text, char const* placeholder, char const* allowed, std::size_t maxChars,
		std::function<void(std::string)> done) {
		if (!Popup::init(380.f, 130.f)) return false;
		this->setTitle(title);
		m_done = std::move(done);
		m_input = TextInput::create(340.f, placeholder);
		if (allowed) m_input->setFilter(allowed);
		else m_input->setCommonFilter(CommonFilter::Any);
		m_input->setMaxCharCount(maxChars);
		m_input->setString(text);
		m_mainLayer->addChildAtPosition(m_input, Anchor::Center, {0.f, 4.f});
		auto* ok = CCMenuItemExt::createSpriteExtra(ButtonSprite::create("OK"), [this](CCMenuItemSpriteExtra*) {
			auto done = std::move(m_done);
			std::string const value(m_input->getString());
			this->onClose(nullptr);
			if (done) done(value);
		});
		m_buttonMenu->addChildAtPosition(ok, Anchor::Bottom, {0.f, 24.f});
		return true;
	}

	TextInput* m_input = nullptr;
	std::function<void(std::string)> m_done;
};

} // namespace

// Lives in the scene as long as the panel does: polls it every frame and renders the export's frames inside visit().
class ExportPump final : public cocos2d::CCNode {
public:
	static ExportPump* create(ExportPanel* panel) {
		auto* node = new (std::nothrow) ExportPump();
		if (node && node->init()) {
			node->m_panel = panel;
			node->autorelease();
			node->scheduleUpdate();
			return node;
		}
		delete node;
		return nullptr;
	}
	void detach() { m_panel = nullptr; }
	void update(float) override {
		if (m_panel && (m_panel->m_shown || m_panel->busy())) m_panel->update();
	}
	void visit() override {
		if (m_panel && m_panel->m_runner && !m_panel->m_runner->finished()) m_panel->m_runner->render(kRenderBudgetMs);
		CCNode::visit();
	}

private:
	ExportPanel* m_panel = nullptr;
};

ExportPanel::ExportPanel(Hooks hooks) : m_hooks(std::move(hooks)) {
	m_view.supported = kCanRender;
	m_s = settings();
	m_settingsGeneration = settingsGeneration();
	if (auto* pump = ExportPump::create(this)) {
		pump->retain();
		m_pump = pump;
	}
}

cocos2d::CCNode* ExportPanel::pumpNode() const { return m_pump; }

ExportPanel::~ExportPanel() {
	*m_alive = false;
	if (m_pump) {
		m_pump->detach();
		m_pump->removeFromParentAndCleanup(true);
		m_pump->release();
		m_pump = nullptr;
	}
	if (m_runner && !m_runner->finished()) {
		m_runner->cancel();
		log::info("[LTL] export: cancelled, the editor was left");
		if (m_hooks.notice) m_hooks.notice("The video export was cancelled: the level was closed.");
	}
}

bool ExportPanel::busy() const { return m_locator || m_download || m_runner; }

void ExportPanel::opened() {
	m_shown = true;
	m_s = settings();
	if (!m_view.supported) return;
	ExportDraft& d = ExportDraft::get();
	std::string const before = d.levelName;
	if (!m_runner) d.open(true);  // everything recorded so far (a running export holds its own copy)
	if (d.levelName != before) {   // an area or ranges of another level mean nothing here
		d.area.reset();
		d.ranges.clear();
	}
	m_lastPhase = -1;
	m_folder = utf8Of(exportFolder());
	if ((!m_located || m_found.path.empty()) && !m_locator) locate();  // (it may have been installed since)
	summarise();
	rebuild();
}

void ExportPanel::closed() { m_shown = false; }

void ExportPanel::locate() {
	if (!m_view.supported) return;
	m_located = false;
	m_found = {};
	m_locator.reset();  // (waits for an earlier search to stop)
	ltl::video::LocateSpec spec = ffmpegLocateSpec();
	m_customSeen = configuredFfmpeg();
	m_locator = std::make_unique<ltl::video::Locator>(std::move(spec));
}

void ExportPanel::update() {
	if (!m_view.supported) return;
	ExportDraft& d = ExportDraft::get();
	if (settingsGeneration() != m_settingsGeneration) {  // the settings window was used (or a choice here was saved)
		m_settingsGeneration = settingsGeneration();
		m_s = settings();
		m_folder = utf8Of(exportFolder());
		if (!m_runner && !m_download && configuredFfmpeg() != m_customSeen) locate();
		summarise();
	}
	d.poll();
	if (static_cast<int>(d.phase()) != m_lastPhase || d.phase() == ExportDraft::Phase::Opening) {
		m_lastPhase = static_cast<int>(d.phase());
		summarise();
	}
	if (m_locator && m_locator->finished()) {
		m_found = m_locator->result();
		m_locator.reset();
		m_located = true;
		log::info("[LTL] export: FFmpeg {}", m_found.path.empty() ? "not usable: " + m_found.problem
																  : utf8Of(m_found.path) + " (" + m_found.where + ", " + shortVersion(m_found.version) + ")");
		if (m_exportAfterDownload) {
			m_exportAfterDownload = false;
			startExport();
		}
	}
	if (m_download && m_download->finished()) {
		bool const ok = m_download->ok();
		if (!ok) {
			m_downloadError = m_download->message();
			m_exportAfterDownload = false;
			log::warn("[LTL] export: the FFmpeg download failed: {}", m_downloadError);
			if (m_hooks.notice) m_hooks.notice("FFmpeg download failed: " + m_downloadError);
		}
		if (ok) chooseFfmpeg(m_download->result());  // use what was just downloaded, whatever was chosen before
		m_download.reset();
		if (ok) locate();
	}
	if (m_runner) {
		m_runner->poll();
		m_runStatus = m_runner->status();
		m_runDetail = m_runner->detail();
		if (m_runner->finished()) {
			auto const phase = m_runner->phase();
			if (phase == ExportRunner::Phase::Done) {
				m_runStatus = "Saved: " + utf8Of(m_runner->output().filename());
				m_runDetail = "Press Open to see the folder";
				if (m_hooks.notice) m_hooks.notice("Video saved: " + utf8Of(m_runner->output().filename()));
			} else if (phase == ExportRunner::Phase::Failed) {
				m_runStatus = "Export failed";
				m_runDetail = m_runner->error();
				log::warn("[LTL] export failed: {}", m_runner->error());
				if (m_hooks.notice) m_hooks.notice("Export failed: " + m_runner->error());
			} else {
				m_runStatus = "Export cancelled";
				m_runDetail.clear();
			}
			m_runner.reset();
			d.open(false);  // the export took the recording: read it again
			m_lastPhase = -1;
		}
	}
	rebuild();
}

void ExportPanel::summarise() {
	ExportDraft& d = ExportDraft::get();
	m_summaryOk = false;
	switch (d.phase()) {
		case ExportDraft::Phase::Opening: {
			char buf[64];
			double const p = d.progress();
			std::snprintf(buf, sizeof buf, p >= 0.0 ? "Reading the recording... %d%%" : "Reading the recording...", static_cast<int>(p * 100.0));
			m_summary = buf;
			break;
		}
		case ExportDraft::Phase::Failed: m_summary = d.error(); break;
		case ExportDraft::Phase::Idle: m_summary = m_runner ? std::string() : "No recording"; break;
		case ExportDraft::Phase::Ready: {
			m_parsed = ltl::video::parseRanges(d.ranges);
			if (!m_parsed.error.empty()) {
				m_summary = m_parsed.error;
				break;
			}
			ltl::video::PlanSpec spec = ltl::settings::planSpec(m_s);
			spec.ranges = m_parsed.ranges;
			ltl::video::FramePlan plan;
			std::string error;
			if (!d.engine() || !plan.build(d.engine()->timeline(), spec, error)) {
				m_summary = error.empty() ? "Nothing to export" : error;
				break;
			}
			ltl::video::Dimensions const limit = ltl::settings::encodeSpec(m_s).size;
			double const aspect = d.area && d.area->height() > 0.0 ? d.area->width() / d.area->height() : 0.0;
			ltl::video::Dimensions const size = ltl::video::outputSize(limit, aspect);
			char buf[160];
			std::snprintf(buf, sizeof buf, "%s of video, %llu frames, %d x %d, %.0fx faster", clockText(plan.seconds()).c_str(),
				static_cast<unsigned long long>(plan.frames()), size.width, size.height, plan.speed());
			m_summary = buf;
			m_summaryOk = true;
			break;
		}
	}
}

void ExportPanel::rebuild() {
	using ltl::ui::ExportRow;
	using Tool = ltl::ui::ExportView::Tool;
	ExportDraft const& d = ExportDraft::get();
	ltl::ui::ExportView v;
	v.supported = m_view.supported;
	auto const choice = [this](char const* key) -> std::string {
		auto const* def = ltl::settings::findDefinition(key);
		if (!def) return {};
		return std::string(ltl::settings::choiceName(def->choices, static_cast<int>(ltl::settings::valueOf(m_s, key).value_or(0.0))));
	};
	auto const set = [&v](ExportRow row, std::string text) { v.values[static_cast<std::size_t>(row)] = std::move(text); };
	set(ExportRow::Resolution, choice("export-resolution"));
	set(ExportRow::Fps, choice("export-fps"));
	set(ExportRow::Codec, choice("export-codec"));
	set(ExportRow::Quality, "CRF " + std::to_string(m_s.exportQuality));
	set(ExportRow::Speed, m_s.exportSpeed == ltl::settings::ExportSpeed::Fit
		? "fit " + clockText(static_cast<double>(m_s.exportFitSeconds))
		: std::to_string(1u << static_cast<unsigned>(m_s.exportSpeed)) + "x");
	set(ExportRow::SkipIdle, m_s.exportSkipIdle ? "on" : "off");
	set(ExportRow::Camera, d.area ? "area (fixed)" : (d.wholeLevelCamera ? "whole level" : "follow edits"));

	v.areaSet = d.area.has_value();
	if (d.area) {
		char buf[96];
		std::snprintf(buf, sizeof buf, "x %.0f-%.0f  y %.0f-%.0f", d.area->x0, d.area->x1, d.area->y0, d.area->y1);
		v.area = buf;
	} else {
		v.area = "whole level";
	}
	v.keep = d.ranges.empty() ? "all of it" : d.ranges;
	v.folder = m_folder;

	if (m_download) {
		v.tool = Tool::Busy;
		v.ffmpegStatus = m_download->message();
		std::uint64_t const got = m_download->bytes(), all = m_download->total();
		char buf[80];
		if (all > 0) {
			v.progress = std::min(1.0, static_cast<double>(got) / static_cast<double>(all));
			std::snprintf(buf, sizeof buf, "%.1f of %.1f MB (%d%%)", got / 1048576.0, all / 1048576.0, static_cast<int>(v.progress * 100.0));
		} else {
			std::snprintf(buf, sizeof buf, "%.1f MB downloaded", got / 1048576.0);
		}
		v.ffmpegDetail = buf;
		v.ffmpegPath = "from gyan.dev, checked against its SHA-256";
	} else if (m_locator || !m_located) {
		v.tool = Tool::Checking;
		v.ffmpegStatus = "Looking for FFmpeg...";
	} else if (!m_found.path.empty()) {
		v.tool = Tool::Ready;
		v.ffmpegStatus = "FFmpeg ready (" + m_found.where + ")";
		v.ffmpegPath = utf8Of(m_found.path);
		v.ffmpegDetail = shortVersion(m_found.version);
	} else {
		v.tool = m_customSeen.empty() && m_found.tried == 0 ? Tool::Missing : Tool::Broken;
		v.ffmpegStatus = v.tool == Tool::Missing ? "FFmpeg is not installed" : "FFmpeg does not work";
		v.ffmpegPath = m_found.problem;
		v.ffmpegDetail = !m_downloadError.empty() ? "Download failed: " + m_downloadError : "Press Download, or Browse to ffmpeg.exe";
	}

	v.summary = m_summary;
	v.summaryOk = m_summaryOk;
	v.running = m_runner != nullptr || m_download != nullptr;
	v.canExport = m_summaryOk && !v.running && (v.tool == Tool::Ready || (v.tool == Tool::Missing && m_s.ffmpegAutoDownload));
	v.runStatus = m_runStatus;
	v.runDetail = m_runDetail;
	if (m_runner) v.progress = m_runner->progress();
	m_view = std::move(v);
}

void ExportPanel::saveChoices(ltl::settings::Settings const& before) {
	for (auto const& def : ltl::settings::definitions()) {
		if (def.key.rfind("export-", 0) != 0) continue;
		auto const a = ltl::settings::valueOf(before, def.key), b = ltl::settings::valueOf(m_s, def.key);
		if (a && b && *a != *b) writeSetting(def.key, *b);
	}
}

void ExportPanel::stepRow(int row, int direction) {
	using ltl::ui::ExportRow;
	ExportDraft& d = ExportDraft::get();
	ltl::settings::Settings const before = m_s;
	auto const cycle = [this, direction](char const* key) {
		auto const* def = ltl::settings::findDefinition(key);
		if (!def) return;
		int const n = ltl::settings::choiceCount(def->choices);
		int const now = static_cast<int>(ltl::settings::valueOf(m_s, key).value_or(0.0));
		ltl::settings::assign(m_s, key, stepIn(now, direction, n));
	};
	switch (static_cast<ExportRow>(row)) {
		case ExportRow::Resolution: cycle("export-resolution"); break;
		case ExportRow::Fps: cycle("export-fps"); break;
		case ExportRow::Codec: cycle("export-codec"); break;
		case ExportRow::Quality: {
			int const count = static_cast<int>(std::size(kQualities));
			int at = 0;
			for (int i = 0; i < count; ++i)
				if (kQualities[i] <= m_s.exportQuality) at = i;
			m_s.exportQuality = kQualities[stepIn(at, direction, count)];
			break;
		}
		case ExportRow::Speed: {
			int const fits = static_cast<int>(std::size(kFitSeconds));
			int at = static_cast<int>(m_s.exportSpeed);
			if (m_s.exportSpeed == ltl::settings::ExportSpeed::Fit) {
				int f = 0;
				for (int i = 0; i < fits; ++i)
					if (kFitSeconds[i] <= m_s.exportFitSeconds) f = i;
				at = 7 + f;
			}
			at = stepIn(at, direction, 7 + fits);
			if (at < 7) {
				m_s.exportSpeed = static_cast<ltl::settings::ExportSpeed>(at);
			} else {
				m_s.exportSpeed = ltl::settings::ExportSpeed::Fit;
				m_s.exportFitSeconds = kFitSeconds[at - 7];
			}
			break;
		}
		case ExportRow::SkipIdle: m_s.exportSkipIdle = !m_s.exportSkipIdle; break;
		case ExportRow::Camera:
			if (!d.area) d.wholeLevelCamera = !d.wholeLevelCamera;
			break;
		case ExportRow::Count: break;
	}
	saveChoices(before);
}

void ExportPanel::startDownload(bool exportAfter) {
	m_downloadError.clear();
	m_runStatus.clear();
	m_runDetail.clear();
	m_exportAfterDownload = exportAfter;
	ltl::video::DownloadSpec spec;
	spec.url = ffmpegDownloadUrl();
	spec.installDir = ffmpegInstallDir();
	spec.tools = ltl::video::systemTools();
	m_download = std::make_unique<ltl::video::Download>(std::move(spec));
}

void ExportPanel::startExport() {
	ExportDraft& d = ExportDraft::get();
	summarise();
	if (m_runner || !m_summaryOk || !d.engine() || m_found.path.empty()) return;
	ExportRequest req;
	req.encode = ltl::settings::encodeSpec(m_s);
	req.limit = req.encode.size;
	req.plan = ltl::settings::planSpec(m_s);
	req.plan.ranges = m_parsed.ranges;
	req.area = d.area;
	req.wholeLevel = d.wholeLevelCamera && !d.area;
	req.settings = m_s;
	req.ffmpeg = m_found.path;
	req.downloadUrl = ffmpegDownloadUrl();
	req.output = newOutputPath(d.levelName, ltl::video::containerOf(req.encode.codec));
	req.engine = d.take();
	m_runStatus = "Starting...";
	m_runDetail = "Keep this level open until it finishes";
	m_summary.clear();
	m_runner = std::make_unique<ExportRunner>(std::move(req));
}

void ExportPanel::press(ltl::ui::ExportControl control) {
	using ltl::ui::ExportControl;
	ExportDraft& d = ExportDraft::get();
	std::weak_ptr<bool> const alive = m_alive;
	auto const gone = [alive] {
		auto const a = alive.lock();
		return !a || !*a;
	};
	if (!m_view.supported) return;
	switch (control) {
		case ExportControl::SelectArea:
			if (m_hooks.pickArea) {
				m_hooks.pickArea([this, gone](std::optional<ltl::view::Rect> area) {
					if (gone()) return;
					if (area) ExportDraft::get().area = area;
					summarise();
					rebuild();
				});
			}
			return;
		case ExportControl::ClearArea: d.area.reset(); break;
		case ExportControl::EditKeep:
			TextPrompt::open("Keep (m:ss-m:ss, ...)", d.ranges, "empty: all of it", "0123456789:.-, ;", 120, [this, gone](std::string text) {
				if (gone()) return;
				ExportDraft::get().ranges = std::move(text);
				summarise();
				rebuild();
			});
			return;
		case ExportControl::TypePath:
			TextPrompt::open("Path of ffmpeg.exe (or its folder)", utf8Of(configuredFfmpeg()), "empty: search", nullptr, 260, [this, gone](std::string text) {
				if (gone()) return;
				std::string const cleaned = ltl::video::cleanToolPath(text);
				chooseFfmpeg(cleaned.empty() ? std::filesystem::path() : pathOf(cleaned));
				locate();
				rebuild();
			});
			return;
		case ExportControl::Browse:
			geode::async::spawn(geode::utils::file::pick(geode::utils::file::PickMode::OpenFile, {}), [this, gone](auto result) {
				if (gone()) return;
				if (result.isErr()) {
					if (m_hooks.notice) m_hooks.notice("The file window did not open: use Type path");
					return;
				}
				auto const picked = std::move(result).unwrap();
				if (!picked) return;
				chooseFfmpeg(dialogPath(*picked));
				locate();
				rebuild();
			});
			return;
		case ExportControl::ChooseFolder:
			geode::async::spawn(geode::utils::file::pick(geode::utils::file::PickMode::OpenFolder, {}), [this, gone](auto result) {
				if (gone() || result.isErr()) return;
				auto const picked = std::move(result).unwrap();
				if (!picked) return;
				chooseExportFolder(dialogPath(*picked));
				m_folder = utf8Of(exportFolder());
				rebuild();
			});
			return;
		case ExportControl::OpenFolder: geode::utils::file::openFolder(utf8Of(exportFolder())); return;
		case ExportControl::Test:
			locate();
			break;
		case ExportControl::Download:
			createQuickPopup("Download FFmpeg?",
				"About <cy>110 MB</c> from <cg>gyan.dev</c>, checked against its SHA-256, kept in the mod's save folder.",
				"Cancel", "Download", [this, gone](FLAlertLayer*, bool yes) {
					if (yes && !gone() && !m_download && !m_runner) startDownload(false);
				});
			return;
		case ExportControl::Export:
			if (!m_found.path.empty()) {
				startExport();
				break;
			}
			createQuickPopup("FFmpeg is not installed",
				"Download it now (about <cy>110 MB</c> from <cg>gyan.dev</c>, checked against its SHA-256) and then export?",
				"Cancel", "Download", [this, gone](FLAlertLayer*, bool yes) {
					if (yes && !gone() && !m_download && !m_runner) startDownload(true);
				});
			return;
		case ExportControl::Cancel:
			if (m_runner) m_runner->cancel();
			if (m_download) {
				m_download->cancel();
				m_exportAfterDownload = false;
			}
			break;
		default: {
			int const i = static_cast<int>(control) - static_cast<int>(ExportControl::ResolutionPrev);
			if (i < 0 || control > ExportControl::CameraNext) return;
			stepRow(i / 2, i % 2 == 0 ? -1 : 1);
			break;
		}
	}
	summarise();
	rebuild();
}

} // namespace ltl::gd
