// The video export's surroundings: where FFmpeg is, where videos go, the recording being exported and the choices made so far.
// Pure glue (settings, folders, the recorder host); it names no game class and reads nothing of the editor.
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "core/replay/engine.hpp"
#include "core/ui/async_open.hpp"
#include "core/view/geometry.hpp"

namespace ltl::gd {

// ---- places
std::filesystem::path configuredFfmpeg();   // the "FFmpeg program" setting; empty when unset
std::filesystem::path ffmpegInstallDir();   // where a downloaded FFmpeg lives (the mod's save folder)
std::filesystem::path findFfmpegNow();      // the custom one, the downloaded one or one on PATH; empty when none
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
