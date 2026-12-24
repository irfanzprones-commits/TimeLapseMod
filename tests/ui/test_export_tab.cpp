// The FFmpeg / Export tab: its layout never overlaps or leaves the window at any size, and the panel switches to it and back.
#include <string>
#include <vector>

#include "core/ui/chrome.hpp"
#include "core/ui/export_tab.hpp"
#include "core/ui/layout.hpp"
#include "core/ui/viewer.hpp"
#include "harness.hpp"
#include "ui_rig.hpp"

using namespace ltl;
using namespace ltl::ui;

namespace {

constexpr double kEps = 1e-6;

bool inside(const view::Rect& a, const view::Rect& outer) {
	return a.x0 >= outer.x0 - kEps && a.y0 >= outer.y0 - kEps && a.x1 <= outer.x1 + kEps && a.y1 <= outer.y1 + kEps;
}

bool overlap(const view::Rect& a, const view::Rect& b) {  // by an area (touching edges do not count)
	return (std::min)(a.x1, b.x1) - (std::max)(a.x0, b.x0) > kEps && (std::min)(a.y1, b.y1) - (std::max)(a.y0, b.y0) > kEps;
}

void checkItems(const std::vector<ExportItem>& items, const view::Rect& content) {
	REQUIRE(!items.empty());
	for (std::size_t i = 0; i < items.size(); ++i) {
		CHECK(!items[i].rect.isEmpty());
		CHECK(inside(items[i].rect, content));
		for (std::size_t j = i + 1; j < items.size(); ++j) CHECK(!overlap(items[i].rect, items[j].rect));
	}
}

int buttons(const std::vector<ExportItem>& items, ExportControl c) {
	int n = 0;
	for (const ExportItem& it : items) n += it.kind == ExportItem::Kind::Button && it.control == c;
	return n;
}

view::Rect itemRect(const std::vector<ExportItem>& items, ExportControl c) {
	for (const ExportItem& it : items)
		if (it.control == c && it.kind == ExportItem::Kind::Button) return it.rect;
	return view::Rect::nothing();
}

ViewerConfig exportConfig() {
	ViewerConfig cfg;
	cfg.ui.exportButton = true;
	return cfg;
}

struct TabRig {
	ut::FakeHost host;
	Viewer v;
	double now = 1000.0;
	explicit TabRig(view::Size screen = view::Size{569, 320}) : v(host, exportConfig()) {
		v.setScreen(screen);
		host.exportState.tool = ExportView::Tool::Ready;
		host.exportState.canExport = true;
		v.open();
	}
	view::Vec2 centre(Widget w) const { return v.ui().layout().rect(w).center(); }
	void click(view::Vec2 p) {
		v.pointerDown(p, now);
		v.pointerUp(p, now);
		now += 1000.0;
	}
};

} // namespace

TEST(export_tab_items_never_overlap_or_leave_the_content_at_any_size) {
	const view::Rect contents[] = {
		{0, 0, 408, 208}, {10, 20, 10 + 569, 20 + 300}, {0, 0, 264, 150}, {0, 0, 200, 260}, {0, 0, 1200, 640}, {5, 5, 365, 125},
	};
	for (const view::Rect& content : contents) {
		for (const bool running : {false, true}) {
			const std::vector<ExportItem> items = computeExportTab(content, true, running);
			checkItems(items, content);
			CHECK_EQ(buttons(items, running ? ExportControl::Cancel : ExportControl::Export), 1);
			CHECK_EQ(buttons(items, running ? ExportControl::Export : ExportControl::Cancel), 0);
		}
		const std::vector<ExportItem> mobile = computeExportTab(content, false, false);
		checkItems(mobile, content);
		for (const ExportItem& it : mobile) CHECK(it.kind == ExportItem::Kind::Text);  // a notice and nothing to press
	}
	CHECK(computeExportTab(view::Rect::nothing(), true, false).empty());
}

TEST(export_tab_has_every_setting_and_every_ffmpeg_button_once) {
	const std::vector<ExportItem> items = computeExportTab({0, 0, 500, 260}, true, false);
	for (int c = 1; c < static_cast<int>(ExportControl::Count); ++c) {
		const auto control = static_cast<ExportControl>(c);
		CHECK_EQ(buttons(items, control), control == ExportControl::Cancel ? 0 : 1);
		if (buttons(items, control)) CHECK_EQ(hitExport(items, itemRect(items, control).center()), control);
	}
	CHECK_EQ(std::string(exportButtonText(ExportControl::ResolutionPrev)), std::string("<"));
	CHECK_EQ(std::string(exportButtonText(ExportControl::CameraNext)), std::string(">"));
}

TEST(export_tab_opens_from_the_title_bar_in_a_window_big_enough_and_closes_again) {
	TabRig r;
	const Layout before = r.v.ui().layout();
	REQUIRE(before.visible(Widget::TabViewer));
	REQUIRE(before.visible(Widget::TabExport));
	r.click(r.centre(Widget::TabExport));
	CHECK(r.v.exportTab());
	REQUIRE_EQ(r.host.exportTabs.size(), 1u);
	CHECK(r.host.exportTabs.back());
	CHECK(!r.v.pictureWanted());  // the replay is not drawn behind the tab
	const Layout tab = r.v.ui().layout();
	const view::Rect content = tab.rect(Widget::Content);
	CHECK(content.width() >= kExportDesignW);
	CHECK(content.height() >= kExportDesignH);
	CHECK(inside(tab.frame, view::Rect{0, 0, 569, 320}));
	CHECK(!tab.visible(Widget::Play));  // no transport on this tab
	CHECK(!tab.resizable);
	checkItems(r.v.ui().exportItems(), content);
	// the title bar's widgets do not overlap each other either
	const Widget bar[] = {Widget::TabViewer, Widget::TabExport, Widget::Rec, Widget::Collapse, Widget::Fullscreen, Widget::Window, Widget::Close};
	for (const Widget a : bar)
		for (const Widget b : bar)
			if (a != b && tab.visible(a) && tab.visible(b)) CHECK(!overlap(tab.rect(a), tab.rect(b)));
	r.click(r.centre(Widget::TabViewer));
	CHECK(!r.v.exportTab());
	CHECK(!r.host.exportTabs.back());
	CHECK(r.v.ui().layout().frame == before.frame);  // the window is the size it was
}

TEST(export_tab_controls_reach_the_host_only_when_enabled) {
	TabRig r;
	r.v.setExportTab(true);
	r.host.exportState.areaSet = false;
	const std::vector<ExportItem> items = r.v.ui().exportItems();
	r.click(itemRect(items, ExportControl::FpsNext).center());
	r.click(itemRect(items, ExportControl::Download).center());
	r.click(itemRect(items, ExportControl::ClearArea).center());  // nothing to clear
	REQUIRE_EQ(r.host.exportPresses.size(), 2u);
	CHECK_EQ(r.host.exportPresses[0], ExportControl::FpsNext);
	CHECK_EQ(r.host.exportPresses[1], ExportControl::Download);
	// an empty spot of the tab takes the press: the replay is not panned, nothing is pressed
	const view::Rect content = r.v.ui().layout().rect(Widget::Content);
	CHECK(r.v.pointerDown({content.x0 + 1.0, content.y0 + 1.0}, r.now));
	CHECK(r.v.pointerUp({content.x0 + 1.0, content.y0 + 1.0}, r.now));
	CHECK(r.v.scroll(content.center(), 1.0));  // the wheel is the panel's, and does nothing
	CHECK_EQ(r.host.exportPresses.size(), 2u);
	// while running, only Cancel (and Open) work
	r.host.exportState.running = true;
	const std::vector<ExportItem> running = r.v.ui().exportItems();
	r.v.pointerMove(content.center(), r.now);  // refreshes which controls there are
	const std::vector<ExportItem> now = r.v.ui().exportItems();
	r.click(itemRect(now, ExportControl::Cancel).center());
	r.click(itemRect(now, ExportControl::FpsNext).center());
	REQUIRE_EQ(r.host.exportPresses.size(), 3u);
	CHECK_EQ(r.host.exportPresses[2], ExportControl::Cancel);
}

TEST(export_tab_escape_goes_back_to_the_replay_and_the_drawn_page_stays_inside_the_window) {
	TabRig r;
	r.v.setExportTab(true);
	r.host.exportState.folder = "C:\\Users\\Somebody With A Very Long Name\\Videos\\Geometry Dash\\Level Time Lapses";
	r.host.exportState.ffmpegPath = r.host.exportState.folder + "\\ffmpeg.exe";
	r.host.exportState.summary = "0:03 of video, 205 frames, 1920 x 1080, 8x faster";
	const Chrome& c = r.v.chrome(r.now);
	const view::Rect frame = r.v.ui().layout().frame;
	int texts = 0;
	for (const DrawList* list : {&c.statics(), &c.dynamics()})
		for (const DrawOp& op : *list)
			if (op.kind == DrawOp::Kind::Text && !op.text.empty()) {
				++texts;
				CHECK(inside(op.box, frame) || op.box.y0 >= frame.y0 - kEps);  // tooltips may go above the frame, never below it
			}
	CHECK(texts > 30);
	CHECK(r.v.escape());
	CHECK(!r.v.exportTab());
}
