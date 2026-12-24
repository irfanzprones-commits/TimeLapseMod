#include "core/ui/export_tab.hpp"

#include <algorithm>

namespace ltl::ui {

namespace {

constexpr ExportControl control(int i) { return static_cast<ExportControl>(i); }

// the design grid's pieces, measured from its top left corner
struct Grid {
	std::vector<ExportItem>& out;
	double left, top, scale;

	void add(ExportItem::Kind kind, ExportControl c, ExportSlot slot, int index, double x, double y, double w, double h) {
		ExportItem it;
		it.kind = kind;
		it.control = c;
		it.slot = slot;
		it.index = index;
		it.rect = {left + x * scale, top - (y + h) * scale, left + (x + w) * scale, top - y * scale};
		out.push_back(it);
	}
	void label(ExportSlot s, int i, double x, double y, double w, double h = 18) { add(ExportItem::Kind::Label, ExportControl::None, s, i, x, y, w, h); }
	void field(ExportSlot s, int i, double x, double y, double w, double h = 18) { add(ExportItem::Kind::Field, ExportControl::None, s, i, x, y, w, h); }
	void text(ExportSlot s, int i, double x, double y, double w, double h) { add(ExportItem::Kind::Text, ExportControl::None, s, i, x, y, w, h); }
	void button(ExportControl c, double x, double y, double w, double h = 18) { add(ExportItem::Kind::Button, c, ExportSlot::None, 0, x, y, w, h); }
};

} // namespace

std::vector<ExportItem> computeExportTab(const view::Rect& content, bool supported, bool running) {
	std::vector<ExportItem> out;
	if (content.isEmpty()) return out;
	const double availW = content.width() - 2.0 * kExportPad, availH = content.height() - 2.0 * kExportPad;
	const double scale = (std::min)({availW / kExportDesignW, availH / kExportDesignH, kExportMaxScale});
	if (!(scale > 0.0)) return out;
	Grid g{out, content.x0 + (content.width() - kExportDesignW * scale) * 0.5, content.y1 - kExportPad, scale};
	out.reserve(48);

	if (!supported) {
		for (int line = 0; line < 3; ++line) g.text(ExportSlot::Notice, line, 0, 66 + 20 * line, kExportDesignW, 16);
		return out;
	}

	// ---- left: what kind of video
	for (int row = 0; row < kExportRows; ++row) {
		const double y = 20.0 * row;
		const int first = static_cast<int>(ExportControl::ResolutionPrev) + 2 * row;
		g.label(ExportSlot::RowLabel, row, 0, y, 76);
		g.button(control(first), 78, y, 16);
		g.field(ExportSlot::RowValue, row, 96, y, 82);
		g.button(control(first + 1), 180, y, 16);
	}

	// ---- right: what of the level and the recording, and where it goes
	g.label(ExportSlot::AreaLabel, 0, 208, 0, 32);
	g.field(ExportSlot::AreaValue, 0, 242, 0, 76);
	g.button(ExportControl::SelectArea, 320, 0, 38);
	g.button(ExportControl::ClearArea, 360, 0, 40);
	g.label(ExportSlot::KeepLabel, 0, 208, 20, 32);
	g.field(ExportSlot::KeepValue, 0, 242, 20, 116);
	g.button(ExportControl::EditKeep, 360, 20, 40);
	g.label(ExportSlot::FolderLabel, 0, 208, 40, 32);
	g.field(ExportSlot::FolderValue, 0, 242, 40, 76);
	g.button(ExportControl::ChooseFolder, 320, 40, 38);
	g.button(ExportControl::OpenFolder, 360, 40, 40);

	// ---- right: FFmpeg
	g.text(ExportSlot::FfmpegStatus, 0, 208, 64, 192, 14);
	g.text(ExportSlot::FfmpegPath, 0, 208, 80, 192, 12);
	g.button(ExportControl::Download, 208, 94, 46);
	g.button(ExportControl::Browse, 256, 94, 46);
	g.button(ExportControl::TypePath, 304, 94, 46);
	g.button(ExportControl::Test, 352, 94, 48);
	g.text(ExportSlot::FfmpegDetail, 0, 208, 116, 192, 12);

	// ---- bottom: the result and the run
	g.text(ExportSlot::Summary, 0, 0, 144, kExportDesignW, 14);
	g.add(ExportItem::Kind::Bar, ExportControl::None, ExportSlot::ProgressBar, 0, 0, 160, kExportDesignW, 5);
	g.text(ExportSlot::RunStatus, 0, 0, 167, 198, 12);
	g.text(ExportSlot::RunDetail, 0, 202, 167, 198, 12);
	g.button(running ? ExportControl::Cancel : ExportControl::Export, 140, 181, 120, 19);
	return out;
}

ExportControl hitExport(const std::vector<ExportItem>& items, view::Vec2 p) {
	for (const ExportItem& it : items)
		if (it.kind == ExportItem::Kind::Button && it.rect.contains(p)) return it.control;
	return ExportControl::None;
}

bool exportControlEnabled(ExportControl c, const ExportView& v) {
	if (!v.supported) return false;
	const bool idle = !v.running, toolFree = idle && v.tool != ExportView::Tool::Busy;
	switch (c) {
		case ExportControl::None:
		case ExportControl::Count: return false;
		case ExportControl::CameraPrev:
		case ExportControl::CameraNext: return idle && !v.areaSet;  // a chosen area fixes the camera
		case ExportControl::ClearArea: return idle && v.areaSet;
		case ExportControl::OpenFolder: return true;
		case ExportControl::Download:
		case ExportControl::Browse:
		case ExportControl::TypePath:
		case ExportControl::Test: return toolFree;
		case ExportControl::Export: return idle && v.canExport;
		case ExportControl::Cancel: return v.running;
		default: return idle;
	}
}

const char* exportButtonText(ExportControl c) {
	switch (c) {
		case ExportControl::SelectArea: return "Select";
		case ExportControl::ClearArea: return "Clear";
		case ExportControl::EditKeep: return "Edit";
		case ExportControl::ChooseFolder: return "Choose";
		case ExportControl::OpenFolder: return "Open";
		case ExportControl::Download: return "Download";
		case ExportControl::Browse: return "Browse";
		case ExportControl::TypePath: return "Type path";
		case ExportControl::Test: return "Test";
		case ExportControl::Export: return "EXPORT VIDEO";
		case ExportControl::Cancel: return "Cancel";
		case ExportControl::None:
		case ExportControl::Count: return "";
		default:  // the arrows: "previous" controls are the odd values of the list
			return (static_cast<int>(c) - static_cast<int>(ExportControl::ResolutionPrev)) % 2 == 0 ? "<" : ">";
	}
}

const char* exportRowLabel(int row) {
	static constexpr const char* kLabels[kExportRows] = {"Resolution", "Frame rate", "Codec", "Quality", "Speed", "Skip AFK", "Camera"};
	return row >= 0 && row < kExportRows ? kLabels[row] : "";
}

} // namespace ltl::ui
