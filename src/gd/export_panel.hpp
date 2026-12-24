// The game side of the viewer's FFmpeg / Export tab (core/ui/export_tab.hpp lays it out, the chrome draws it): it fills the tab's
// view, acts on its controls, looks for FFmpeg, downloads it, and runs the export. Nothing here blocks the game: looking for FFmpeg
// and downloading happen on threads of their own, frames are rendered a few per game frame by the small node ExportPump.
//
// Belongs to the viewer controller of one editor session: leaving the editor cancels a running export.
#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "core/settings/settings.hpp"
#include "core/ui/export_tab.hpp"
#include "core/video/ffmpeg.hpp"
#include "core/video/plan.hpp"
#include "core/view/geometry.hpp"

namespace cocos2d {
class CCNode;
}

namespace ltl::gd {

class ExportRunner;
class ExportPump;

class ExportPanel {
public:
	struct Hooks {
		// Let the player drag an area in the editor (the viewer gets out of the way meanwhile).
		std::function<void(std::function<void(std::optional<ltl::view::Rect>)>)> pickArea;
		std::function<void(std::string const&)> notice;  // a short message (a toast)
	};
	explicit ExportPanel(Hooks hooks);
	~ExportPanel();  // cancels whatever is running
	ExportPanel(ExportPanel const&) = delete;
	ExportPanel& operator=(ExportPanel const&) = delete;

	void opened();  // the tab is shown: read the recording again, look for FFmpeg
	void closed();  // the tab is hidden (a download or an export goes on)
	void press(ltl::ui::ExportControl control);
	void update();  // every frame while the tab is shown or busy()
	bool busy() const;  // looking for FFmpeg, downloading or exporting
	ltl::ui::ExportView const& view() const { return m_view; }
	// The node that polls and renders; the owner adds it to the scene (it takes itself out again when the panel goes).
	cocos2d::CCNode* pumpNode() const;

private:
	void locate();           // look for FFmpeg (again)
	void startDownload(bool exportAfter);
	void startExport();
	void stepRow(int row, int direction);
	void saveChoices(ltl::settings::Settings const& before);
	void rebuild();          // m_view from everything below
	void summarise();        // the line that says what the export would make

	Hooks m_hooks;
	std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);  // for answers that arrive after the panel is gone
	ltl::settings::Settings m_s;
	std::uint32_t m_settingsGeneration = 0;

	std::unique_ptr<ltl::video::Locator> m_locator;
	std::filesystem::path m_customSeen;  // the chosen path the last search used
	std::string m_folder;                // where videos go (looked up when it can have changed, not every frame)
	ltl::video::Located m_found;
	bool m_located = false;

	std::unique_ptr<ltl::video::Download> m_download;
	bool m_exportAfterDownload = false;
	std::string m_downloadError;

	std::unique_ptr<ExportRunner> m_runner;
	ExportPump* m_pump = nullptr;  // retained; the owner puts it in the scene
	std::string m_runStatus, m_runDetail;

	ltl::video::ParsedRanges m_parsed;
	std::string m_summary;
	bool m_summaryOk = false;
	int m_lastPhase = -1;
	bool m_shown = false;
	ltl::ui::ExportView m_view;
	friend class ExportPump;
};

} // namespace ltl::gd
