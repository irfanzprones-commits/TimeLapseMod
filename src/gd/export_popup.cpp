#include "gd/export_popup.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "core/video/plan.hpp"
#include "gd/area_select.hpp"
#include "gd/export_host.hpp"
#include "gd/settings_host.hpp"

using namespace geode::prelude;

namespace ltl::gd {

namespace {

constexpr int kQualities[] = {12, 15, 18, 21, 24, 28, 32};
constexpr int kFitSeconds[] = {30, 60, 120, 300};
constexpr float kPopupW = 420.f, kPopupH = 300.f;

std::function<void(std::function<void(std::optional<ltl::view::Rect>)>)>& areaPicker() {
	static std::function<void(std::function<void(std::optional<ltl::view::Rect>)>)> picker;
	return picker;
}

int stepIn(int index, int dir, int count) { return ((index + dir) % count + count) % count; }

std::string clockText(double seconds) {
	auto const total = static_cast<long long>(std::max(0.0, seconds) + 0.5);
	char buf[32];
	if (total >= 3600) std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld", total / 3600, (total / 60) % 60, total % 60);
	else std::snprintf(buf, sizeof buf, "%lld:%02lld", total / 60, total % 60);
	return buf;
}

// Lines of at most `width` characters, at most `lines` of them: the end is cut with "..." when it does not fit.
std::vector<std::string> wrap(std::string const& text, std::size_t width, std::size_t lines) {
	std::vector<std::string> out;
	std::string line, word;
	auto flushWord = [&] {
		if (word.empty()) return;
		if (!line.empty() && line.size() + 1 + word.size() > width) {
			out.push_back(line);
			line.clear();
		}
		line += (line.empty() ? "" : " ") + word;
		word.clear();
	};
	for (char const c : text) {
		if (c == ' ' || c == '\n' || c == '\r' || c == '\t') flushWord();
		else word.push_back(c);
	}
	flushWord();
	if (!line.empty()) out.push_back(line);
	if (out.size() > lines) {
		out.resize(lines);
		out.back() = out.back().substr(0, out.back().size() > 3 ? out.back().size() - 3 : 0) + "...";
	}
	return out;
}

// The label no wider than `width`: its natural scale, or smaller (never below `minScale`) when the text is long.
void fit(CCLabelBMFont* l, float width, float scale, float minScale) {
	if (!l) return;
	l->setScale(scale);
	float const w = l->getContentSize().width * scale;
	if (w > width && w > 0.f) l->setScale(std::max(minScale, scale * width / w));
}

CCLabelBMFont* label(std::string const& text, float scale, char const* font = "bigFont.fnt", bool left = false) {
	auto* l = CCLabelBMFont::create(text.c_str(), font);
	if (!l) return l;
	l->setScale(scale);
	if (left) l->setAnchorPoint(CCPoint(0.f, 0.5f));
	return l;
}

} // namespace

// ================================================================================================ the setup window

void ExportPopup::setAreaPicker(std::function<void(std::function<void(std::optional<ltl::view::Rect>)>)> picker) { areaPicker() = std::move(picker); }

void ExportPopup::open(bool fresh) {
	auto* popup = new (std::nothrow) ExportPopup();
	if (popup && popup->init(fresh)) {
		popup->autorelease();
		popup->show();
		return;
	}
	delete popup;
	log::error("[LTL] export: the dialog could not be made");
}

bool ExportPopup::init(bool fresh) {
	if (!Popup::init(kPopupW, kPopupH)) return false;
	this->setTitle("Export video");
	m_s = settings();
	ExportDraft& draft = ExportDraft::get();
	draft.open(fresh);

	float y = 52.f;
	constexpr float kRow = 26.f;
	auto choice = [this](char const* key) {
		return [this, key](int dir) {
			auto const* def = ltl::settings::findDefinition(key);
			if (!def) return;
			int const n = ltl::settings::choiceCount(def->choices);
			int const now = static_cast<int>(ltl::settings::valueOf(m_s, key).value_or(0.0));
			ltl::settings::assign(m_s, key, stepIn(now, dir, n));
		};
	};
	auto choiceText = [this](char const* key) {
		return [this, key]() -> std::string {
			auto const* def = ltl::settings::findDefinition(key);
			if (!def) return {};
			return std::string(ltl::settings::choiceName(def->choices, static_cast<int>(ltl::settings::valueOf(m_s, key).value_or(0.0))));
		};
	};
	addCycleRow(y, "Resolution", choiceText("export-resolution"), choice("export-resolution")); y += kRow;
	addCycleRow(y, "Frame rate", choiceText("export-fps"), choice("export-fps")); y += kRow;
	addCycleRow(y, "Codec", choiceText("export-codec"), choice("export-codec")); y += kRow;
	addCycleRow(y, "Quality (lower = better)",
		[this] { return std::to_string(m_s.exportQuality); },
		[this](int dir) {
			int const count = static_cast<int>(sizeof kQualities / sizeof kQualities[0]);
			int at = 0;
			for (int i = 0; i < count; ++i)
				if (kQualities[i] <= m_s.exportQuality) at = i;
			m_s.exportQuality = kQualities[stepIn(at, dir, count)];
		}); y += kRow;
	addCycleRow(y, "Speed",
		[this]() -> std::string {
			if (m_s.exportSpeed == ltl::settings::ExportSpeed::Fit) return "fit " + clockText(static_cast<double>(m_s.exportFitSeconds));
			return std::to_string(1u << static_cast<unsigned>(m_s.exportSpeed)) + "x";
		},
		[this](int dir) {
			// 1x..64x, then "fit to 0:30 / 1:00 / 2:00 / 5:00"
			int const fits = static_cast<int>(sizeof kFitSeconds / sizeof kFitSeconds[0]);
			int at = static_cast<int>(m_s.exportSpeed);
			if (m_s.exportSpeed == ltl::settings::ExportSpeed::Fit) {
				int f = 0;
				for (int i = 0; i < fits; ++i)
					if (kFitSeconds[i] <= m_s.exportFitSeconds) f = i;
				at = 7 + f;
			}
			at = stepIn(at, dir, 7 + fits);
			if (at < 7) m_s.exportSpeed = static_cast<ltl::settings::ExportSpeed>(at);
			else {
				m_s.exportSpeed = ltl::settings::ExportSpeed::Fit;
				m_s.exportFitSeconds = kFitSeconds[at - 7];
			}
		}); y += kRow;
	addCycleRow(y, "Skip idle (AFK) time", [this] { return std::string(m_s.exportSkipIdle ? "on" : "off"); }, [this](int) { m_s.exportSkipIdle = !m_s.exportSkipIdle; }); y += kRow;
	addCycleRow(y, "Camera",
		[]() -> std::string {
			ExportDraft const& d = ExportDraft::get();
			return d.area ? "area (fixed)" : (d.wholeLevelCamera ? "whole level" : "follow edits");
		},
		[](int) {
			ExportDraft& d = ExportDraft::get();
			if (!d.area) d.wholeLevelCamera = !d.wholeLevelCamera;
		}); y += kRow;

	// the area: what it is, and the two buttons
	m_mainLayer->addChildAtPosition(label("Area", 0.4f, "bigFont.fnt", true), Anchor::TopLeft, {16.f, -y}, false);
	m_areaText = label("whole level", 0.4f, "bigFont.fnt", true);
	m_mainLayer->addChildAtPosition(m_areaText, Anchor::TopLeft, {150.f, -y}, false);
	auto* select = CCMenuItemExt::createSpriteExtra(ButtonSprite::create("Select", "bigFont.fnt", "GJ_button_04.png", 0.5f), [this](CCMenuItemSpriteExtra*) { pickArea(); });
	auto* clear = CCMenuItemExt::createSpriteExtra(ButtonSprite::create("Clear", "bigFont.fnt", "GJ_button_04.png", 0.5f), [this](CCMenuItemSpriteExtra*) {
		ExportDraft::get().area.reset();
		refresh();
	});
	m_buttonMenu->addChildAtPosition(select, Anchor::TopLeft, {312.f, -y}, false);
	m_buttonMenu->addChildAtPosition(clear, Anchor::TopLeft, {372.f, -y}, false);
	y += kRow;

	// the pieces to keep
	m_mainLayer->addChildAtPosition(label("Keep (m:ss-m:ss, ...)", 0.4f, "bigFont.fnt", true), Anchor::TopLeft, {16.f, -y}, false);
	m_ranges = TextInput::create(190.f, "empty: all of it");
	m_ranges->setFilter("0123456789:.-, ;");
	m_ranges->setMaxCharCount(120);
	m_ranges->setString(draft.ranges);
	m_ranges->setCallback([this](std::string const& text) {
		ExportDraft::get().ranges = text;
		refresh();
	});
	m_mainLayer->addChildAtPosition(m_ranges, Anchor::TopLeft, {300.f, -y}, false);
	y += kRow + 4.f;

	m_summary = label("", 0.38f);
	m_mainLayer->addChildAtPosition(m_summary, Anchor::TopLeft, {kPopupW * 0.5f, -y}, false);
	y += 16.f;
	m_ffmpeg = label("", 0.32f);
	m_mainLayer->addChildAtPosition(m_ffmpeg, Anchor::TopLeft, {kPopupW * 0.5f, -y}, false);

	m_exportSprite = ButtonSprite::create("Export");
	m_exportButton = CCMenuItemExt::createSpriteExtra(m_exportSprite, [this](CCMenuItemSpriteExtra*) { onExport(); });
	m_buttonMenu->addChildAtPosition(m_exportButton, Anchor::Bottom, {0.f, 26.f}, false);

	this->scheduleUpdate();
	refresh();
	return true;
}

void ExportPopup::addCycleRow(float y, std::string const& text, std::function<std::string()> value, std::function<void(int)> step) {
	auto* name = label(text, 0.4f, "bigFont.fnt", true);
	m_mainLayer->addChildAtPosition(name, Anchor::TopLeft, {16.f, -y}, false);

	auto arrow = [&](bool left) {
		auto* sprite = CCSprite::createWithSpriteFrameName("navArrowBtn_001.png");
		sprite->setScale(0.45f);
		sprite->setFlipX(left);
		return CCMenuItemExt::createSpriteExtra(sprite, [this, step, left](CCMenuItemSpriteExtra*) {
			step(left ? -1 : 1);
			refresh();
		});
	};
	m_buttonMenu->addChildAtPosition(arrow(true), Anchor::TopLeft, {236.f, -y}, false);
	m_buttonMenu->addChildAtPosition(arrow(false), Anchor::TopLeft, {384.f, -y}, false);
	auto* v = label(value(), 0.42f);
	m_mainLayer->addChildAtPosition(v, Anchor::TopLeft, {310.f, -y}, false);
	m_rows.push_back({v, std::move(value)});
}

void ExportPopup::refresh() {
	for (Row& r : m_rows) {
		r.value->setString(r.text().c_str());
		fit(r.value, 120.f, 0.42f, 0.2f);
	}
	ExportDraft& d = ExportDraft::get();
	if (m_areaText) {
		char buf[96];
		if (d.area) std::snprintf(buf, sizeof buf, "x %.0f to %.0f,  y %.0f to %.0f", d.area->x0, d.area->x1, d.area->y0, d.area->y1);
		else std::snprintf(buf, sizeof buf, "whole level");
		m_areaText->setString(buf);
		fit(m_areaText, 150.f, 0.4f, 0.2f);
	}

	std::string line;
	bool ok = false;
	switch (d.phase()) {
		case ExportDraft::Phase::Opening: {
			char buf[64];
			double const p = d.progress();
			std::snprintf(buf, sizeof buf, p >= 0.0 ? "Reading the recording... %d%%" : "Reading the recording...", static_cast<int>(p * 100.0));
			line = buf;
			break;
		}
		case ExportDraft::Phase::Failed: line = d.error(); break;
		case ExportDraft::Phase::Idle: break;
		case ExportDraft::Phase::Ready: {
			m_parsed = ltl::video::parseRanges(m_ranges ? m_ranges->getString() : std::string());
			if (!m_parsed.error.empty()) {
				line = m_parsed.error;
				break;
			}
			ltl::video::PlanSpec spec = ltl::settings::planSpec(m_s);
			spec.ranges = m_parsed.ranges;
			ltl::video::FramePlan plan;
			std::string error;
			if (!plan.build(d.engine()->timeline(), spec, error)) {
				line = error;
				break;
			}
			ltl::video::Dimensions const limit = ltl::settings::encodeSpec(m_s).size;
			double const aspect = d.area && d.area->height() > 0.0 ? d.area->width() / d.area->height() : 0.0;
			ltl::video::Dimensions const size = ltl::video::outputSize(limit, aspect);
			char buf[160];
			std::snprintf(buf, sizeof buf, "%s of video, %llu frames, %d x %d, %.0fx faster", clockText(plan.seconds()).c_str(),
				static_cast<unsigned long long>(plan.frames()), size.width, size.height, plan.speed());
			line = buf;
			ok = true;
			break;
		}
	}
	if (m_summary) {
		m_summary->setString(line.c_str());
		fit(m_summary, kPopupW - 30.f, 0.38f, 0.2f);
		m_summary->setColor(ok ? ccColor3B{255, 255, 255} : ccColor3B{255, 190, 90});
	}
	if (m_ffmpeg) {
		bool const have = !findFfmpegNow().empty();
		std::string const text = have ? "FFmpeg found" : (m_s.ffmpegAutoDownload ? "FFmpeg is not installed: it will be downloaded when you export" : "FFmpeg is not installed: set its path in the mod's settings");
		m_ffmpeg->setString(text.c_str());
		fit(m_ffmpeg, kPopupW - 30.f, 0.32f, 0.2f);
	}
	m_ready = ok;
	if (m_exportButton) {
		m_exportButton->setEnabled(ok);
		m_exportSprite->setColor(ok ? ccColor3B{255, 255, 255} : ccColor3B{120, 120, 120});
	}
}

void ExportPopup::update(float) {
	ExportDraft& d = ExportDraft::get();
	d.poll();
	bool const opening = d.phase() == ExportDraft::Phase::Opening;
	if (static_cast<int>(d.phase()) != m_lastPhase || opening) {
		m_lastPhase = static_cast<int>(d.phase());
		refresh();
	}
}

void ExportPopup::pickArea() {
	auto& picker = areaPicker();
	if (!picker) {
		FLAlertLayer::create("Export", "Choosing an area needs the editor to be open.", "OK")->show();
		return;
	}
	// this dialog goes away while the editor is shown and comes back with the area (the recording stays read)
	this->onClose(nullptr);
	picker([](std::optional<ltl::view::Rect> area) {
		if (area) ExportDraft::get().area = area;
		ExportPopup::open(false);
	});
}

void ExportPopup::saveChoices() {
	ltl::settings::Settings const before = settings();
	for (auto const& def : ltl::settings::definitions()) {
		if (def.key.rfind("export-", 0) != 0) continue;
		auto const a = ltl::settings::valueOf(before, def.key), b = ltl::settings::valueOf(m_s, def.key);
		if (a && b && *a != *b) writeSetting(def.key, *b);
	}
}

void ExportPopup::onExport() {
	if (!m_ready) return;
	if (!findFfmpegNow().empty()) {
		begin(false);
		return;
	}
	if (!m_s.ffmpegAutoDownload) {
		FLAlertLayer::create("FFmpeg is not installed", "The export needs <cy>FFmpeg</c>, and it was not found.\nSet the path of ffmpeg.exe in the mod's settings (\"FFmpeg program\"), or switch on \"Offer to download FFmpeg\".", "OK")->show();
		return;
	}
	createQuickPopup("FFmpeg is not installed",
		"The export needs <cy>FFmpeg</c>, and it is not installed.\nDownload it now (about 110 MB from <cg>gyan.dev</c>, checked against its SHA-256) and keep it in the mod's save folder?",
		"Cancel", "Download", [this](FLAlertLayer*, bool download) {
			if (download) this->begin(true);
		});
}

void ExportPopup::begin(bool download) {
	ExportDraft& d = ExportDraft::get();
	if (!d.engine()) return;
	saveChoices();
	ExportRequest req;
	req.encode = ltl::settings::encodeSpec(m_s);
	req.limit = req.encode.size;
	req.plan = ltl::settings::planSpec(m_s);
	req.plan.ranges = m_parsed.ranges;
	req.area = d.area;
	req.wholeLevel = d.wholeLevelCamera && !d.area;
	req.settings = m_s;
	req.ffmpeg = download ? std::filesystem::path() : findFfmpegNow();
	req.downloadUrl = ffmpegDownloadUrl();
	req.output = newOutputPath(d.levelName, ltl::video::containerOf(req.encode.codec));
	req.engine = d.take();
	this->onClose(nullptr);
	ExportProgressPopup::start(std::move(req));
}

// ================================================================================================ the progress window

void ExportProgressPopup::start(ExportRequest request) {
	auto* popup = new (std::nothrow) ExportProgressPopup();
	if (popup && popup->init(std::move(request))) {
		popup->autorelease();
		popup->show();
		return;
	}
	delete popup;
	log::error("[LTL] export: the progress window could not be made");
}

bool ExportProgressPopup::init(ExportRequest request) {
	if (!Popup::init(380.f, 190.f)) return false;
	this->setTitle("Exporting video");
	m_runner = std::make_unique<ExportRunner>(std::move(request));

	m_status = label("", 0.5f);
	m_mainLayer->addChildAtPosition(m_status, Anchor::Top, {0.f, -52.f}, false);
	m_detail = label("", 0.34f);
	m_mainLayer->addChildAtPosition(m_detail, Anchor::Top, {0.f, -112.f}, false);
	for (int i = 0; i < 3; ++i) {
		auto* l = label("", 0.34f, "chatFont.fnt");
		m_lines.push_back(l);
		m_mainLayer->addChildAtPosition(l, Anchor::Top, {0.f, -76.f - 15.f * static_cast<float>(i)}, false);
	}

	m_barWidth = 320.f;
	auto* back = CCLayerColor::create(ccColor4B{0, 0, 0, 160}, m_barWidth, 10.f);
	m_mainLayer->addChildAtPosition(back, Anchor::Top, {-m_barWidth * 0.5f, -98.f}, false);
	m_fill = CCLayerColor::create(ccColor4B{120, 255, 120, 255}, 1.f, 10.f);
	m_mainLayer->addChildAtPosition(m_fill, Anchor::Top, {-m_barWidth * 0.5f, -98.f}, false);

	m_cancel = CCMenuItemExt::createSpriteExtra(ButtonSprite::create("Cancel"), [this](CCMenuItemSpriteExtra*) { this->onClose(nullptr); });
	m_buttonMenu->addChildAtPosition(m_cancel, Anchor::Bottom, {0.f, 28.f}, false);
	m_openFolder = CCMenuItemExt::createSpriteExtra(ButtonSprite::create("Open folder"), [this](CCMenuItemSpriteExtra*) {
		geode::utils::file::openFolder(std::string(reinterpret_cast<char const*>(m_runner->output().parent_path().u8string().c_str())));
	});
	m_close = CCMenuItemExt::createSpriteExtra(ButtonSprite::create("Close"), [this](CCMenuItemSpriteExtra*) { Popup::onClose(nullptr); });
	m_buttonMenu->addChildAtPosition(m_openFolder, Anchor::Bottom, {-70.f, 28.f}, false);
	m_buttonMenu->addChildAtPosition(m_close, Anchor::Bottom, {70.f, 28.f}, false);
	m_openFolder->setVisible(false);
	m_close->setVisible(false);
	m_openFolder->setEnabled(false);
	m_close->setEnabled(false);

	this->scheduleUpdate();
	return true;
}

void ExportProgressPopup::visit() {
	if (m_runner && !m_runner->finished()) m_runner->render(16.0);
	Popup::visit();
}

void ExportProgressPopup::update(float) {
	if (!m_runner) return;
	m_runner->poll();
	m_status->setString(m_runner->status().c_str());
	fit(m_status, 340.f, 0.5f, 0.2f);
	m_detail->setString(m_runner->detail().c_str());
	fit(m_detail, 340.f, 0.34f, 0.2f);
	m_fill->setContentSize(CCSize(std::max(1.f, m_barWidth * static_cast<float>(m_runner->progress())), 10.f));
	if (m_runner->finished() && !m_ended) showEnd();
}

void ExportProgressPopup::showEnd() {
	m_ended = true;
	if (m_runner->phase() == ExportRunner::Phase::Cancelled) {
		Popup::onClose(nullptr);
		return;
	}
	m_cancel->setVisible(false);
	m_cancel->setEnabled(false);
	m_close->setVisible(true);
	m_close->setEnabled(true);
	bool const done = m_runner->phase() == ExportRunner::Phase::Done;
	if (done) {
		m_openFolder->setVisible(true);
		m_openFolder->setEnabled(true);
		std::string const name(reinterpret_cast<char const*>(m_runner->output().filename().u8string().c_str()));
		auto lines = wrap(name, 52, 2);
		lines.insert(lines.begin(), "Saved as:");
		for (std::size_t i = 0; i < m_lines.size(); ++i) m_lines[i]->setString(i < lines.size() ? lines[i].c_str() : "");
	} else {
		auto lines = wrap(m_runner->error(), 58, 3);
		for (std::size_t i = 0; i < m_lines.size(); ++i) {
			m_lines[i]->setString(i < lines.size() ? lines[i].c_str() : "");
			m_lines[i]->setColor(ccColor3B{255, 150, 120});
		}
	}
}

void ExportProgressPopup::onClose(CCObject*) {
	if (!m_runner || m_runner->finished()) {
		Popup::onClose(nullptr);
		return;
	}
	createQuickPopup("Cancel the export?", "The video made so far is thrown away.", "Keep going", "Cancel export", [this](FLAlertLayer*, bool cancel) {
		if (!cancel || !m_runner) return;
		m_runner->cancel();
		Popup::onClose(nullptr);
	});
}

} // namespace ltl::gd
