// The "FFmpeg / Export" tab of the viewer window: what it shows (ExportView), where everything goes (computeExportTab) and which
// control is under a point (hitExport). Pure arithmetic and strings, so it is unit-tested; the glue (src/gd/export_panel.cpp) fills
// the view and acts on the presses, and the chrome (chrome.cpp) draws it.
//
// Everything is laid out once on a fixed design grid and then scaled as one piece to fit the window's content, so controls can
// neither overlap nor leave the window at any size.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/view/geometry.hpp"

namespace ltl::ui {

// The things that can be pressed.
enum class ExportControl : std::uint8_t {
	None,
	// the arrows of the option rows, two per ExportRow, in its order
	ResolutionPrev, ResolutionNext, FpsPrev, FpsNext, CodecPrev, CodecNext, QualityPrev, QualityNext,
	SpeedPrev, SpeedNext, SkipIdlePrev, SkipIdleNext, CameraPrev, CameraNext,
	SelectArea, ClearArea, EditKeep, ChooseFolder, OpenFolder,
	Download, Browse, TypePath, Test,
	Export, Cancel,
	Count
};

enum class ExportRow : std::uint8_t { Resolution, Fps, Codec, Quality, Speed, SkipIdle, Camera, Count };
inline constexpr int kExportRows = static_cast<int>(ExportRow::Count);

// Which text a piece of the layout shows.
enum class ExportSlot : std::uint8_t {
	None,
	RowLabel, RowValue,  // index = the ExportRow
	AreaLabel, AreaValue, KeepLabel, KeepValue, FolderLabel, FolderValue,
	FfmpegStatus, FfmpegPath, FfmpegDetail,
	Summary, RunStatus, RunDetail, ProgressBar,
	Notice,  // index = the line
};

// What the tab shows, filled by the glue.
struct ExportView {
	enum class Tool : std::uint8_t { Checking, Ready, Missing, Broken, Busy };

	std::array<std::string, kExportRows> values;
	std::string area, keep, folder;
	Tool tool = Tool::Checking;
	std::string ffmpegStatus, ffmpegPath, ffmpegDetail;
	std::string summary;         // what the export would make, or why it cannot
	bool summaryOk = false;
	std::string runStatus, runDetail;
	double progress = -1.0;      // of a download or an export, 0..1; below 0: no bar
	bool supported = true;       // false: this device cannot make videos (the tab then only says so)
	bool running = false;        // an export is under way
	bool canExport = false;
	bool areaSet = false;

	bool operator==(const ExportView&) const = default;
};

// Whether a control does something in this state (the chrome dims the others; a press on one is ignored).
bool exportControlEnabled(ExportControl c, const ExportView& v);
// The words on a button ("<", "Download", ...) and in front of a row or field.
const char* exportButtonText(ExportControl c);
const char* exportRowLabel(int row);

struct ExportItem {
	enum class Kind : std::uint8_t { Label, Field, Button, Text, Bar };
	Kind kind = Kind::Text;
	ExportControl control = ExportControl::None;  // Button
	ExportSlot slot = ExportSlot::None;           // Label / Field / Text / Bar
	int index = 0;                                // the row or line of a RowLabel / RowValue / Notice
	view::Rect rect;
};

// The size the design grid has at scale 1 (screen points). The viewer makes its window at least this big for the tab.
inline constexpr double kExportDesignW = 400.0;
inline constexpr double kExportDesignH = 200.0;
inline constexpr double kExportPad = 4.0;
inline constexpr double kExportMaxScale = 1.6;

// The pieces of the tab inside `content`. Which pieces there are depends on `supported` (a device that cannot export shows only the
// notice) and `running` (Cancel instead of Export). Empty when `content` has no room.
std::vector<ExportItem> computeExportTab(const view::Rect& content, bool supported, bool running);

// The button under `p` (ExportControl::None when there is none).
ExportControl hitExport(const std::vector<ExportItem>& items, view::Vec2 p);

} // namespace ltl::ui
