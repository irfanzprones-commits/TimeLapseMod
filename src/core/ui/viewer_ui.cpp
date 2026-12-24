#include "core/ui/viewer_ui.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/ui/scrubber.hpp"

namespace ltl::ui {

namespace {

double distance(Vec2 a, Vec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }

} // namespace

ViewerUi::ViewerUi(UiConfig cfg) : cfg_(cfg), panel_(cfg.panel) {}

void ViewerUi::setWindowButton(bool on) { cfg_.windowButton = on; }

void ViewerUi::setExportButton(bool on) { cfg_.exportButton = on; }
void ViewerUi::setSkipAfkButton(bool on) { cfg_.skipAfkButton = on; }
void ViewerUi::setSettingsButton(bool on) { cfg_.settingsButton = on; }

void ViewerUi::setLive(bool on) { live_ = on; }

void ViewerUi::setExportTab(bool on) {
	if (on == exportTab_) return;
	cancelGesture();
	exportTab_ = on;
	exportControl_ = exportHover_ = ExportControl::None;
	if (on && panel_.collapsed()) panel_.setCollapsed(false);
}

std::vector<ExportItem> ViewerUi::exportItems() const {
	if (!exportTab_) return {};
	const Layout& L = layout();
	if (!L.visible(Widget::Content)) return {};
	return computeExportTab(L.rect(Widget::Content), exportSupported_, exportRunning_);
}

const Layout& ViewerUi::layout() const {
	Rect f = panel_.frame();
	// a floating window too small for the tab is drawn bigger while the tab is shown, its top edge where it was, kept on screen
	if (exportTab_ && panel_.mode() == Mode::Pip && !f.isEmpty()) {
		const Size screen = panel_.screen();
		const double w = (std::min)((std::max)(f.width(), kExportDesignW + 2.0 * kExportPad), screen.w);
		const double h = (std::min)((std::max)(f.height(), kExportDesignH + 2.0 * kExportPad + cfg_.panel.titleH), screen.h);
		const double x0 = (std::min)((std::max)(f.center().x - w * 0.5, 0.0), screen.w - w);
		const double y1 = (std::max)((std::min)(f.y1, screen.h), h);
		f = Rect{x0, y1 - h, x0 + w, y1};
	}
	const LayoutOptions opt{panel_.mode(), panel_.collapsed(), cfg_.windowButton, live_, cfg_.exportButton, cfg_.skipAfkButton, cfg_.settingsButton, exportTab_};
	if (!layoutValid_ || !(f == layoutFrame_) || opt.mode != layoutOpt_.mode || opt.collapsed != layoutOpt_.collapsed ||
		opt.windowButton != layoutOpt_.windowButton || opt.live != layoutOpt_.live || opt.exportButton != layoutOpt_.exportButton ||
		opt.skipAfkButton != layoutOpt_.skipAfkButton || opt.settingsButton != layoutOpt_.settingsButton || opt.exportTab != layoutOpt_.exportTab) {
		layout_ = computeLayout(f, cfg_.panel, opt);
		layoutFrame_ = f;
		layoutOpt_ = opt;
		layoutValid_ = true;
	}
	return layout_;
}

bool ViewerUi::isButton(Widget w) {
	switch (w) {
		case Widget::Collapse: case Widget::Fullscreen: case Widget::Window: case Widget::Close:
		case Widget::Play: case Widget::Slower: case Widget::Speed: case Widget::Faster: case Widget::Fit: case Widget::Live:
		case Widget::Camera: case Widget::Bookmark: case Widget::Reload: case Widget::Export: case Widget::SkipAfk: case Widget::Settings:
		case Widget::TabViewer: case Widget::TabExport:
			return true;
		default: return false;
	}
}

Cmd ViewerUi::commandOf(Widget w) {
	switch (w) {
		case Widget::Collapse: return Cmd::ToggleCollapse;
		case Widget::Fullscreen: return Cmd::ToggleFullscreen;
		case Widget::Window: return Cmd::ToggleWindow;
		case Widget::Close: return Cmd::Close;
		case Widget::Play: return Cmd::TogglePlay;
		case Widget::Slower: return Cmd::SlowDown;
		case Widget::Speed: return Cmd::ResetSpeed;
		case Widget::Faster: return Cmd::SpeedUp;
		case Widget::Fit: return Cmd::ToggleFit;
		case Widget::Live: return Cmd::GoLive;
		case Widget::Camera: return Cmd::CameraNext;
		case Widget::Bookmark: return Cmd::AddBookmark;
		case Widget::Reload: return Cmd::Reload;
		case Widget::Export:
		case Widget::TabExport: return Cmd::ExportVideo;
		case Widget::TabViewer: return Cmd::ShowReplay;
		case Widget::SkipAfk: return Cmd::ToggleSkipAfk;
		case Widget::Settings: return Cmd::OpenSettings;
		default: return Cmd::TogglePlay;  // not reached: callers check isButton
	}
}

void ViewerUi::emit(Cmd c, double value, Vec2 a) {
	// A burst of moves is one command: the newest scrub position replaces the last one, pans add up.
	if (!cmds_.empty()) {
		Command& last = cmds_.back();
		if (c == Cmd::ScrubTo && last.cmd == Cmd::ScrubTo) {
			last.value = value;
			return;
		}
		if (c == Cmd::Pan && last.cmd == Cmd::Pan) {
			last.a.x += a.x;
			last.a.y += a.y;
			return;
		}
	}
	cmds_.push_back(Command{c, value, a});
}

Commands ViewerUi::takeCommands() { return std::exchange(cmds_, Commands{}); }

double ViewerUi::fractionAt(Vec2 p) const {
	const Layout& L = layout();
	if (L.track.isEmpty()) return 0.0;
	return fractionAtX(p.x - L.track.x0, L.track.width());
}

double ViewerUi::scrubberX() const {
	const Layout& L = layout();
	if (L.track.isEmpty()) return -1.0;
	const bool over = gesture_ == Gesture::Scrub || (gesture_ == Gesture::None && onPanel_ && hover_ == Widget::Scrubber);
	if (!over) return -1.0;
	return (std::min)((std::max)(pointer_.x - L.track.x0, 0.0), L.track.width());
}

void ViewerUi::hoverAt(Vec2 p) {
	exportHover_ = ExportControl::None;
	if (foreignPrimary_ || foreignOther_ > 0) {  // the game is dragging something: nothing under the pointer is the panel's to light up
		onPanel_ = false;
		hover_ = Widget::None;
		hoverGrip_ = Grip::None;
		return;
	}
	const Hit h = hitTest(layout(), p);
	onPanel_ = h.inside;
	hover_ = h.inside ? h.widget : Widget::None;
	hoverGrip_ = h.inside ? h.grip : Grip::None;
	if (exportTab_ && hover_ == Widget::Content) exportHover_ = hitExport(exportItems(), p);
}

void ViewerUi::beginPanelGesture() {
	panel_.beginGesture();
	panelGestureOpen_ = true;
}

void ViewerUi::endPanelGesture() {
	if (panelGestureOpen_) panel_.endGesture();
	panelGestureOpen_ = false;
}

void ViewerUi::cancelGesture() {
	endPanelGesture();
	if (gesture_ == Gesture::Scrub) emit(Cmd::ScrubEnd, scrubFraction_);
	gesture_ = Gesture::None;
	widget_ = Widget::None;
	grip_ = Grip::None;
	exportControl_ = ExportControl::None;
	pressedInside_ = false;
	moved_ = false;
}

void ViewerUi::pointerCancel() {
	cancelGesture();
	pressConsumed_ = false;
	foreignPrimary_ = false;
	foreignOther_ = 0;
}

void ViewerUi::otherButton(bool down) {
	if (down) ++foreignOther_;
	else if (foreignOther_ > 0) --foreignOther_;
}

bool ViewerUi::pointerDown(Vec2 p, double) {
	if (gesture_ != Gesture::None) cancelGesture();  // a press whose release never came
	pointer_ = p;
	pressConsumed_ = false;
	foreignPrimary_ = false;
	const Layout& L = layout();
	const Hit h = hitTest(L, p);
	onPanel_ = h.inside;
	hover_ = h.inside ? h.widget : Widget::None;
	hoverGrip_ = h.inside ? h.grip : Grip::None;
	if (!h.inside) {
		foreignPrimary_ = true;
		onPanel_ = false;
		return false;
	}
	pressConsumed_ = true;
	start_ = last_ = p;
	moved_ = false;

	if (h.grip != Grip::None) {
		gesture_ = Gesture::Resize;
		grip_ = h.grip;
		beginPanelGesture();
		return true;
	}
	switch (h.widget) {
		case Widget::Title:
		case Widget::Rec:
			gesture_ = Gesture::Title;
			if (panel_.mode() == Mode::Pip) beginPanelGesture();
			break;
		case Widget::Scrubber:
			if (L.track.isEmpty()) break;
			gesture_ = Gesture::Scrub;
			scrubFraction_ = fractionAt(p);
			emit(Cmd::ScrubBegin);
			emit(Cmd::ScrubTo, scrubFraction_);
			break;
		case Widget::Content:
			if (exportTab_) {  // the tab's controls; its empty places take the press and do nothing
				exportControl_ = hitExport(exportItems(), p);
				if (exportControl_ != ExportControl::None) {
					gesture_ = Gesture::Export;
					pressedInside_ = true;
				}
				break;
			}
			gesture_ = Gesture::Pan;
			break;
		default:
			if (isButton(h.widget)) {
				gesture_ = Gesture::Button;
				widget_ = h.widget;
				pressedInside_ = true;
			}
			break;
	}
	return true;
}

bool ViewerUi::pointerMove(Vec2 p, double) {
	pointer_ = p;
	switch (gesture_) {
		case Gesture::None:
			hoverAt(p);
			return onPanel_;
		case Gesture::Button: {
			const Hit h = hitTest(layout(), p);
			pressedInside_ = h.inside && h.widget == widget_;
			hover_ = h.inside ? h.widget : Widget::None;
			return true;
		}
		case Gesture::Title: {
			if (panel_.mode() != Mode::Pip) return true;
			if (!moved_ && distance(p, start_) < cfg_.dragDeadZonePt) return true;
			moved_ = true;
			panel_.moveGesture(p.x - start_.x, p.y - start_.y);
			return true;
		}
		case Gesture::Resize:
			moved_ = true;
			panel_.resizeGesture(grip_, p.x - start_.x, p.y - start_.y);
			return true;
		case Gesture::Scrub:
			scrubFraction_ = fractionAt(p);
			emit(Cmd::ScrubTo, scrubFraction_);
			return true;
		case Gesture::Export:
			pressedInside_ = hitExport(exportItems(), p) == exportControl_;
			exportHover_ = pressedInside_ ? exportControl_ : ExportControl::None;
			return true;
		case Gesture::Pan:
			if (!moved_) {
				if (distance(p, start_) < cfg_.dragDeadZonePt) return true;
				moved_ = true;
				last_ = start_;  // the dead zone's distance is not lost
			}
			emit(Cmd::Pan, 0.0, Vec2{p.x - last_.x, p.y - last_.y});
			last_ = p;
			return true;
	}
	return true;
}

bool ViewerUi::pointerUp(Vec2 p, double nowMs) {
	pointer_ = p;
	const bool ours = pressConsumed_;
	pressConsumed_ = false;
	foreignPrimary_ = false;
	const Gesture g = gesture_;
	gesture_ = Gesture::None;
	pressedInside_ = false;
	switch (g) {
		case Gesture::None: break;
		case Gesture::Button: {
			const Hit h = hitTest(layout(), p);
			if (h.inside && h.widget == widget_) emit(commandOf(widget_));
			break;
		}
		case Gesture::Title:
			endPanelGesture();
			if (panel_.mode() == Mode::Pip) {
				if (!moved_) {
					const bool second = lastClickMs_ >= 0.0 && nowMs >= lastClickMs_ && nowMs - lastClickMs_ <= cfg_.doubleClickMs &&
						distance(p, lastClick_) <= cfg_.doubleClickDistPt;
					if (second) {
						emit(Cmd::ToggleCollapse);
						lastClickMs_ = -1.0;
					} else {
						lastClickMs_ = nowMs;
						lastClick_ = p;
					}
				} else {
					lastClickMs_ = -1.0;
				}
			}
			break;
		case Gesture::Resize: endPanelGesture(); break;
		case Gesture::Scrub:
			scrubFraction_ = fractionAt(p);
			emit(Cmd::ScrubEnd, scrubFraction_);
			break;
		case Gesture::Export:
			if (hitExport(exportItems(), p) == exportControl_) emit(Cmd::ExportPress, static_cast<double>(static_cast<int>(exportControl_)));
			exportControl_ = ExportControl::None;
			break;
		case Gesture::Pan: break;
	}
	widget_ = Widget::None;
	grip_ = Grip::None;
	moved_ = false;
	hoverAt(p);
	return ours;
}

bool ViewerUi::scroll(Vec2 p, double notches) {
	pointer_ = p;
	const Hit h = hitTest(layout(), p);
	if (!h.inside) return false;
	if (h.widget == Widget::Content && !exportTab_ && std::isfinite(notches) && notches != 0.0) {
		const double n = (std::min)((std::max)(notches, -cfg_.maxNotchesPerEvent), cfg_.maxNotchesPerEvent);
		emit(Cmd::Zoom, std::pow(cfg_.zoomPerNotch, n), p);
	}
	return true;
}

bool ViewerUi::action(Action a) {
	switch (a) {
		case Action::TogglePanel: return false;
		case Action::ToggleFullscreen: emit(Cmd::ToggleFullscreen); return true;
		case Action::ToggleCollapse:
			if (panel_.mode() != Mode::Pip) return true;  // known, but there is nothing to collapse
			emit(Cmd::ToggleCollapse);
			return true;
		case Action::PlayPause: emit(Cmd::TogglePlay); return true;
		case Action::SpeedUp: emit(Cmd::SpeedUp); return true;
		case Action::SlowDown: emit(Cmd::SlowDown); return true;
		case Action::JumpBack: emit(Cmd::JumpBack); return true;
		case Action::JumpForward: emit(Cmd::JumpForward); return true;
		case Action::PreviousBookmark: emit(Cmd::PreviousBookmark); return true;
		case Action::NextBookmark: emit(Cmd::NextBookmark); return true;
		case Action::AddBookmark: emit(Cmd::AddBookmark); return true;
		case Action::CameraNext: emit(Cmd::CameraNext); return true;
		case Action::GoToStart: emit(Cmd::GoToStart); return true;
		case Action::GoToEnd: emit(Cmd::GoToEnd); return true;
		case Action::GoLive: emit(Cmd::GoLive); return true;
		case Action::ToggleLoop: emit(Cmd::ToggleLoop); return true;
		case Action::ExportVideo: emit(Cmd::ExportVideo); return true;
		case Action::Count: break;
	}
	return false;
}

} // namespace ltl::ui
