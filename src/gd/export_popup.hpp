// The video export's two windows: the one where it is set up, and the one that shows it running.
//
// Built from Geode's Popup, so they take the keyboard and the mouse like any game popup. They name the game's button classes and
// nothing of the editor; the only thing they do to the viewer is hide it while an area is picked.
#pragma once
#include <Geode/Geode.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/settings/settings.hpp"
#include "core/video/options.hpp"
#include "gd/export_runner.hpp"

namespace ltl::gd {

class ExportPopup final : public geode::Popup {
public:
	// `fresh`: read the recording again (the dialog was opened); not fresh: the dialog comes back after an area was picked.
	static void open(bool fresh);
	// Hooks the viewer gives: hide it while an area is picked, and bring it back.
	static void setAreaPicker(std::function<void(std::function<void(std::optional<ltl::view::Rect>)>)> picker);

	void update(float dt) override;

protected:
	bool init(bool fresh);

private:
	struct Row {
		cocos2d::CCLabelBMFont* value = nullptr;
		std::function<std::string()> text;
	};
	void addCycleRow(float y, std::string const& label, std::function<std::string()> text, std::function<void(int)> step);
	void refresh();
	void onExport();
	void begin(bool download);
	void saveChoices();
	void pickArea();

	ltl::settings::Settings m_s;
	std::vector<Row> m_rows;
	cocos2d::CCLabelBMFont* m_areaText = nullptr;
	cocos2d::CCLabelBMFont* m_summary = nullptr;
	cocos2d::CCLabelBMFont* m_ffmpeg = nullptr;
	geode::TextInput* m_ranges = nullptr;
	CCMenuItemSpriteExtra* m_exportButton = nullptr;
	ButtonSprite* m_exportSprite = nullptr;
	ltl::video::ParsedRanges m_parsed;
	bool m_ready = false;
	int m_lastPhase = -1;
	std::string m_lastRanges;
};

class ExportProgressPopup final : public geode::Popup {
public:
	static void start(ExportRequest request);

	void update(float dt) override;
	void visit() override;
	void onClose(cocos2d::CCObject*) override;

protected:
	bool init(ExportRequest request);

private:
	void showEnd();

	std::unique_ptr<ExportRunner> m_runner;
	cocos2d::CCLabelBMFont* m_status = nullptr;
	cocos2d::CCLabelBMFont* m_detail = nullptr;
	std::vector<cocos2d::CCLabelBMFont*> m_lines;
	cocos2d::CCLayerColor* m_fill = nullptr;
	float m_barWidth = 0.f;
	CCMenuItemSpriteExtra* m_cancel = nullptr;
	CCMenuItemSpriteExtra* m_openFolder = nullptr;
	CCMenuItemSpriteExtra* m_close = nullptr;
	bool m_ended = false;
};

} // namespace ltl::gd
