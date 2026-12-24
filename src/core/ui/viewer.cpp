#include "core/ui/viewer.hpp"

#include <utility>

#include "core/ui/format.hpp"

namespace ltl::ui {

Viewer::Viewer(IViewerHost& host, ViewerConfig cfg)
	: host_(host), cfg_(cfg), ui_(cfg.ui), lastMode_(cfg.openMode == Mode::Hidden ? Mode::Pip : cfg.openMode) {
	ui_.panel().setMode(Mode::Hidden);
}

Viewer::~Viewer() = default;

// ---- the panel

void Viewer::setScreen(Size s) { ui_.panel().setScreen(s); }

Rect Viewer::contentRect() const {
	const Layout& L = ui_.layout();
	return L.visible(Widget::Content) ? L.rect(Widget::Content) : Rect::nothing();
}

bool Viewer::pictureWanted() const { return visible() && !collapsed() && !ui_.exportTab() && session_ != nullptr; }

bool Viewer::restorePlace(std::string_view text) {
	if (!ui_.panel().restore(text)) return false;
	notifyIfChanged();
	return true;
}

void Viewer::notifyIfChanged() {
	const Notified now{mode(), collapsed(), pictureWanted()};
	if (now == notified_) return;
	notified_ = now;
	host_.stateChanged();
}

void Viewer::applyMode(Mode m) {
	ui_.cancelGesture();  // a gesture does not survive a change of what the panel is (its press stays the panel's until the release)
	drain();
	// What showing the viewer opens next: where the user last put it. Fullscreen is a visit, not a place: closing it from there
	// and showing the viewer again goes back to what it was before (unless fullscreen is what the configuration asks for).
	if (m == Mode::Pip || m == Mode::Window) lastMode_ = m;
	ui_.panel().setMode(m);
	notifyIfChanged();
}

void Viewer::setMode(Mode m) {
	if (m == mode()) return;
	applyMode(m);
}

void Viewer::open() {
	if (visible()) return;
	if (lastMode_ == Mode::Window) {
		host_.requestWindow(true);  // the host makes the window, then calls setMode(Window)
		return;
	}
	applyMode(lastMode_);
}

void Viewer::close() {
	if (!visible()) return;
	const bool wasWindow = mode() == Mode::Window;
	applyMode(Mode::Hidden);
	if (wasWindow) host_.requestWindow(false);
}

void Viewer::setExportTab(bool on) {
	if (on == ui_.exportTab() || (on && !cfg_.ui.exportButton)) return;
	ui_.cancelGesture();
	drain();
	if (on && session_ && session_->transport().playing) session_->togglePlay();  // the replay is out of sight: pause it
	ui_.setExportTab(on);
	host_.exportTabChanged(on);
	syncExportState();
	notifyIfChanged();
}

void Viewer::syncExportState() {
	if (!ui_.exportTab()) return;
	const ExportView* v = host_.exportView();
	ui_.setExportState(!v || v->supported, v && v->running);
}

bool Viewer::escape() {
	if (visible() && ui_.exportTab()) {  // Escape leaves the tab first
		setExportTab(false);
		return true;
	}
	if (mode() != Mode::Fullscreen) return false;
	applyMode(Mode::Pip);
	return true;
}

// ---- the recording

void Viewer::startLoading(AsyncOpen::Job job) {
	opening_.reset();  // cancels and joins an earlier one
	emptyText_.clear();
	errorText_.clear();
	opening_ = std::make_unique<AsyncOpen>(std::move(job));
}

std::unique_ptr<replay::ReplayEngine> Viewer::pollLoading() {
	if (!opening_ || !opening_->finished()) return nullptr;
	std::unique_ptr<replay::ReplayEngine> engine;
	switch (opening_->state()) {
		case AsyncOpen::State::Done: engine = opening_->take(); break;
		case AsyncOpen::State::Failed: errorText_ = "Could not open the recording: " + ellipsize(opening_->error(), 140); break;
		case AsyncOpen::State::Cancelled:
		case AsyncOpen::State::Running: break;
	}
	opening_.reset();
	return engine;
}

void Viewer::showEmpty(std::string text) {
	opening_.reset();
	errorText_.clear();
	emptyText_ = std::move(text);
}

void Viewer::showError(std::string text) {
	opening_.reset();
	emptyText_.clear();
	errorText_ = std::move(text);
}

void Viewer::dropSession() {
	if (ui_.sessionGestureActive()) ui_.cancelGesture();  // moving or resizing the panel has nothing to do with the recording: it goes on
	(void)ui_.takeCommands();  // nothing is left to resume: the session and the replay behind it are going away
	session_.reset();
	scrubber_ = ScrubberModel{};
	haveScrubber_ = false;
	reloadAsked_ = false;
	ui_.setLive(false);
}

void Viewer::attach(view::ReplayView& view, ViewerSession::NowFn now, LiveStatusFn live) {
	dropSession();
	emptyText_.clear();
	errorText_.clear();
	session_ = std::make_unique<ViewerSession>(view, std::move(now), cfg_.session, std::move(live));
	syncLive();
	notifyIfChanged();
}

void Viewer::applyConfig(const ViewerConfig& cfg) {
	// A different "opens as" is a new wish: it is what showing the viewer opens next, over where the user last left it. The same one is
	// not (the settings come in as a whole whenever any one of them changes).
	if (cfg.openMode != cfg_.openMode) lastMode_ = cfg.openMode == Mode::Hidden ? Mode::Pip : cfg.openMode;
	cfg_.session = cfg.session;
	cfg_.openMode = cfg.openMode;
	cfg_.ui.windowButton = cfg.ui.windowButton;
	ui_.setWindowButton(cfg.ui.windowButton);
	cfg_.ui.exportButton = cfg.ui.exportButton;
	ui_.setExportButton(cfg.ui.exportButton);
	cfg_.ui.skipAfkButton = cfg.ui.skipAfkButton;
	ui_.setSkipAfkButton(cfg.ui.skipAfkButton);
	cfg_.ui.settingsButton = cfg.ui.settingsButton;
	ui_.setSettingsButton(cfg.ui.settingsButton);
	if (session_) session_->setConfig(cfg.session);
}

// The LIVE button is in the layout while the recording is being written.
void Viewer::syncLive() { ui_.setLive(session_ != nullptr && session_->liveState() != LiveState::Off); }

void Viewer::detach() {
	dropSession();
	notifyIfChanged();
}

// ---- input

bool Viewer::pointerDown(Vec2 p, double nowMs) {
	syncExportState();
	if (!visible()) return false;
	const bool taken = ui_.pointerDown(p, nowMs);
	drain();
	return taken;
}

bool Viewer::pointerMove(Vec2 p, double nowMs) {
	syncExportState();
	if (!visible()) return false;
	const bool taken = ui_.pointerMove(p, nowMs);
	drain();
	return taken;
}

bool Viewer::pointerUp(Vec2 p, double nowMs) {
	syncExportState();
	if (!visible() && !ui_.pressHeld()) return false;  // a press the panel took is the panel's until its release, even if the panel is gone by now
	const bool taken = ui_.pointerUp(p, nowMs);
	drain();
	if (taken) host_.placeSettled();  // cheap: the host saves only when the place differs
	return taken;
}

void Viewer::pointerCancel() {
	ui_.pointerCancel();
	drain();
}

bool Viewer::scroll(Vec2 p, double notches) {
	if (!visible()) return false;
	const bool taken = ui_.scroll(p, notches);
	drain();
	return taken;
}

bool Viewer::action(Action a) {
	if (a == Action::TogglePanel) {
		if (visible()) close();
		else open();
		return true;
	}
	if (!visible()) {
		if (!hotkeyFor(a).withoutViewer) return false;
		if (a == Action::AddBookmark) {
			host_.addBookmark();
			return true;
		}
		return false;
	}
	const bool known = ui_.action(a);
	drain();
	return known;
}

// ---- commands

void Viewer::drain() {
	if (!ui_.hasCommands()) return;
	for (const Command& c : ui_.takeCommands()) route(c);
}

void Viewer::route(const Command& c) {
	switch (c.cmd) {
		case Cmd::ToggleCollapse:
			if (mode() == Mode::Pip) {
				ui_.cancelGesture();
				drain();  // a scrub in progress ends here, not at the next input
				ui_.panel().toggleCollapsed();
				notifyIfChanged();
				host_.placeSettled();
			}
			break;
		case Cmd::ToggleFullscreen:
			if (mode() == Mode::Fullscreen) applyMode(Mode::Pip);
			else if (mode() == Mode::Pip) applyMode(Mode::Fullscreen);
			break;
		case Cmd::ToggleWindow: host_.requestWindow(mode() != Mode::Window); break;
		case Cmd::Close: close(); break;
		case Cmd::AddBookmark: host_.addBookmark(); break;
		case Cmd::Reload: host_.reload(); break;
		case Cmd::ExportVideo: setExportTab(true); break;
		case Cmd::ShowReplay: setExportTab(false); break;
		case Cmd::ExportPress: {
			const auto control = static_cast<ExportControl>(static_cast<int>(c.value));
			const ExportView* v = host_.exportView();
			if (ui_.exportTab() && v && exportControlEnabled(control, *v)) host_.exportPress(control);
			syncExportState();  // the press may have started or stopped a run
			break;
		}
		case Cmd::OpenSettings:
			if (cfg_.ui.settingsButton) host_.openSettings();
			break;
		default: playback(c); break;
	}
}

void Viewer::playback(const Command& c) {
	if (!session_) return;
	ViewerSession& s = *session_;
	switch (c.cmd) {
		case Cmd::TogglePlay: s.togglePlay(); break;
		case Cmd::SpeedUp: s.speedUp(); break;
		case Cmd::SlowDown: s.slowDown(); break;
		case Cmd::ResetSpeed: s.resetSpeed(); break;
		case Cmd::ToggleFit: s.toggleFit(); break;
		case Cmd::ToggleSkipAfk: {
			const std::uint64_t hiddenBefore = s.transport().skippedMs;  // pause time the playback was leaving out
			s.toggleSkipIdle();
			const bool on = s.skipIdle();
			host_.skipAfkChanged(on);
			// say what the press changed: with no long pause in the recording, nothing on screen would
			const std::uint64_t pauses = on ? s.transport().skippedMs : hiddenBefore;
			if (pauses == 0) host_.notice(on ? "Skip AFK on. This recording has no pause long enough to skip." : "Skip AFK off.");
			else host_.notice(on ? "Skip AFK on: " + formatClock(pauses) + " of pauses skipped" : "Skip AFK off: " + formatClock(pauses) + " of pauses play in real time");
			break;
		}
		case Cmd::JumpBack: s.jump(-cfg_.session.jumpMs); break;
		case Cmd::JumpForward: s.jump(cfg_.session.jumpMs); break;
		case Cmd::GoToStart: s.goToStart(); break;
		case Cmd::GoToEnd: s.goToEnd(); break;
		case Cmd::GoLive:
			if (s.liveState() == LiveState::Off) host_.notice("Not live: this recording is not being made right now.");
			else s.goLive();
			break;
		case Cmd::ToggleLoop:
			s.toggleLoop();
			host_.notice(s.loop() ? "Loop: on" : "Loop: off");
			break;
		case Cmd::PreviousBookmark: s.previousBookmark(); break;
		case Cmd::NextBookmark: s.nextBookmark(); break;
		case Cmd::CameraNext: s.cameraNext(); break;
		case Cmd::ScrubBegin: s.scrubBegin(); break;
		case Cmd::ScrubTo: s.scrubTo(c.value); break;
		case Cmd::ScrubEnd: s.scrubEnd(c.value); break;
		case Cmd::Pan: s.pan(c.a); break;
		case Cmd::Zoom: s.zoom(c.value, c.a, contentRect()); break;
		default: break;
	}
}

// ---- each frame

void Viewer::beforeFrame(double nowMs) {
	if (!session_) return;
	session_->beforeFrame(nowMs);
	syncLive();
	if (session_->liveStale() && !reloadAsked_) {  // what is shown will not grow any more: open the recording again, once
		reloadAsked_ = true;
		host_.reload();
	}
}

void Viewer::afterFrame(const view::FrameReport& r) {
	if (!session_) return;
	session_->noteFrame(r);
	syncLive();
}

Overlay Viewer::currentOverlay() const {
	Overlay o;
	if (opening_) {
		o.kind = Overlay::Kind::Loading;
		o.text = "Opening the recording";
		o.progress = opening_->progress();
	} else if (!errorText_.empty()) {
		o.kind = Overlay::Kind::Error;
		o.text = errorText_;
	} else if (session_ && session_->failed()) {
		o.kind = Overlay::Kind::Error;
		o.text = "The replay stopped: " + ellipsize(session_->failure(), 120);
	} else if (session_ && !session_->seekFailure().empty()) {
		o.kind = Overlay::Kind::Error;
		o.text = "Could not jump there: " + ellipsize(session_->seekFailure(), 120);
	} else if (!emptyText_.empty()) {
		o.kind = Overlay::Kind::Empty;
		o.text = emptyText_;
	}
	return o;
}

// While the recording grows its time line changes with every new event (everything on it is a fraction of the total), and a change
// is a redraw of the whole static part: at most this often, then.
constexpr double kLiveScrubberMs = 400.0;

void Viewer::refreshScrubber(double nowMs) {
	const Layout& L = ui_.layout();
	if (!session_ || L.track.isEmpty()) {
		if (haveScrubber_) {
			scrubber_ = ScrubberModel{};
			haveScrubber_ = false;
			++in_.scrubberRevision;
		}
		return;
	}
	const replay::ReplayEngine& e = session_->view().engine();
	const ScrubberStamp stamp = stampOf(e.timeline(), e.warp(), L.track.width());
	if (haveScrubber_ && stamp == scrubberStamp_) return;
	// Only growth (the total and the activity change; no bookmark, session or width did) of a recording that is being written waits.
	const bool growth = stamp.bookmarks == scrubberStamp_.bookmarks && stamp.sessions == scrubberStamp_.sessions && stamp.width == scrubberStamp_.width;
	if (haveScrubber_ && growth && session_->liveState() != LiveState::Off && nowMs >= scrubberBuiltAt_ && nowMs - scrubberBuiltAt_ < kLiveScrubberMs) return;
	scrubber_ = buildScrubber(e.timeline(), e.warp(), L.track.width());
	scrubberStamp_ = stamp;
	scrubberBuiltAt_ = nowMs;
	haveScrubber_ = true;
	++in_.scrubberRevision;
}

const Chrome& Viewer::chrome(double nowMs) {
	if (!visible()) {
		chrome_.clear();
		return chrome_;
	}
	syncExportState();
	in_.exportTab = ui_.exportTab();
	if (in_.exportTab) {
		const ExportView* v = host_.exportView();
		in_.exportView = v ? *v : ExportView{};
		in_.exportItems = ui_.exportItems();
		in_.exportHover = ui_.exportHover();
		in_.exportPressed = ui_.exportPressed();
	} else {
		in_.exportItems.clear();
	}
	in_.layout = ui_.layout();
	in_.mode = mode();
	in_.collapsed = collapsed();
	in_.rec = recView(rec_, nowMs);
	in_.hasSession = session_ != nullptr;
	in_.transport = session_ ? session_->transport() : TransportInfo{};
	in_.overlay = currentOverlay();
	in_.hover = ui_.hover();
	in_.pressed = ui_.pressed();
	in_.grip = ui_.hoverGrip();
	refreshScrubber(nowMs);
	in_.scrubber = haveScrubber_ ? &scrubber_ : nullptr;
	in_.scrubberX = session_ ? ui_.scrubberX() : -1.0;

	in_.tooltip.clear();
	if (ui_.pointerOnPanel() || ui_.gestureActive()) {
		if (in_.scrubberX >= 0.0 && haveScrubber_) {
			in_.tooltip = hoverText(scrubber_, session_->view().engine().warp(), in_.scrubberX);
		} else if (!ui_.gestureActive()) {
			in_.tooltip = widgetTip(in_.hover, in_);
		}
		in_.tooltipAt = ui_.pointer();
	}
	chrome_.update(in_);
	return chrome_;
}

} // namespace ltl::ui
