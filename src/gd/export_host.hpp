// The video export's surroundings: where FFmpeg is, where videos go, the recording being exported and the choices made so far.
// Pure glue (settings, folders, the recorder host); it names no game class and reads nothing of the editor.
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "core/video/ffmpeg.hpp"
#include "core/replay/engine.hpp"
#include "core/ui/async_open.hpp"
#include "core/view/geometry.hpp"

namespace ltl::gd {

// ---- places
// The FFmpeg chosen by the player: picked or typed in the Export tab, else the "FFmpeg program" setting. Empty: none chosen.
std::filesystem::path configuredFfmpeg();
void chooseFfmpeg(std::filesystem::path const& path);        // empty: back to the setting / automatic search
std::filesystem::path ffmpegInstallDir();   // where a downloaded FFmpeg lives (the mod's save folder)
// Everywhere an ffmpeg.exe is looked for, in order: the chosen one only, or the downloaded one, the mod's config and resources
// folders, the game folder, PATH and the usual install folders. ltl::video::locateFfmpeg runs each and keeps the first that works.
ltl::video::LocateSpec ffmpegLocateSpec();
void chooseExportFolder(std::filesystem::path const& folder);
std::filesystem::path exportFolder();       // the "Export folder" setting, or the mod's own; made when it is missing
std::string ffmpegDownloadUrl();
// A file in exportFolder() for this level that does not exist yet.
std::filesystem::path newOutputPath(std::string const& levelName, std::string_view extension);

// ---- the choices of the dialog that outlive it (it is closed while an area is picked)
class ExportDraft {
public:
	static ExportDraft& get();

	// Starts reading the recording of the editor that is open (the whole file up to this moment). `fresh`: even when one is read already.
	void open(bool fresh);
	void poll();  // main thread, every frame the dialog is up
	enum class Phase : std::uint8_t { Idle, Opening, Ready, Failed };
	Phase phase() const { return m_phase; }
	double progress() const { return m_opening ? m_opening->progress() : 0.0; }
	std::string const& error() const { return m_error; }
	ltl::replay::ReplayEngine* engine() { return m_engine.get(); }
	std::unique_ptr<ltl::replay::ReplayEngine> take();  // for the export; the draft is then idle
	void forgetRecording();                             // (and cancels a read that is under way)

	std::string levelName;
	std::string ranges;                           // the pieces to keep, as typed ("" = all)
	std::optional<ltl::view::Rect> area;          // part of the level, in level units
	bool wholeLevelCamera = false;                // otherwise the camera follows the edits

private:
	std::unique_ptr<ltl::ui::AsyncOpen> m_opening;
	std::unique_ptr<ltl::replay::ReplayEngine> m_engine;
	Phase m_phase = Phase::Idle;
	std::string m_error;
};

} // namespace ltl::gd
