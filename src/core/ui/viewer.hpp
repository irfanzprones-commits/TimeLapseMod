// Pure logic: the viewer, everything the game's side has to know about it. No GD headers.
//
//   Viewer = ViewerUi (panel, pointer) + ViewerSession (transport) + a loader + a Chrome (what to draw)
//
// The game's side (src/gd) is thin: it forwards the game's input, creates the replay layer when the loader hands over an engine,
// calls beforeFrame() / afterFrame() around the layer's frame, draws chrome().statics() / dynamics(), and implements
// IViewerHost for the few things only it can do (the recorder, the window, saving the place).
//
// Ownership: the Viewer owns the loader and the session. It does NOT own the replay engine or the ReplayView: the layer does
// (src/gd/replay_layer). The host must call detach() before it destroys the layer.
//
// Opening: startLoading(job) runs the job on a worker thread; pollLoading() hands the finished engine over once; showEmpty() /
// showError() say why there is nothing to show. While any of these is going on the picture area carries a message.
#pragma once
#include <memory>
#include <string>
#include <string_view>
#include "core/ui/async_open.hpp"
#include "core/ui/chrome.hpp"
#include "core/ui/session.hpp"
#include "core/ui/viewer_ui.hpp"

namespace ltl::ui {

// What only the game's side can do. Called on the main thread, from inside Viewer calls: they must not call back into the
// Viewer in a way that destroys it.
class IViewerHost {
public:
	virtual ~IViewerHost() = default;
	virtual void addBookmark() = 0;           // mark "now" in the recording being made
	virtual void reload() = 0;                // open the recording again (everything recorded so far)
	// ---- the FFmpeg / Export tab (only offered when the viewer config asks for the export button)
	virtual const ExportView* exportView() { return nullptr; }  // what the tab shows; read while the tab is open
	virtual void exportTabChanged(bool /*open*/) {}             // the tab was opened / closed
	virtual void exportPress(ExportControl /*control*/) {}      // an enabled control of the tab was pressed
	virtual void skipAfkChanged(bool /*on*/) {}  // the Skip AFK button was pressed: now on / off (the host keeps the choice)
	virtual void openSettings() {}            // open the mod's settings window (only offered when the viewer config asks for the button)
	virtual void requestWindow(bool on) = 0;  // put the viewer into a window of its own / back; on success the host calls setMode()
	virtual void stateChanged() = 0;          // visible / mode / collapsed / pictureWanted() changed: read them
	virtual void placeSettled() = 0;          // a move or resize ended, or the panel was collapsed: save the place
	virtual void notice(const std::string& text) = 0;  // a short message for the player ("Loop: on"): a toast
};

struct ViewerConfig {
	UiConfig ui;
	SessionConfig session;
	Mode openMode = Mode::Pip;  // what showing the viewer opens (Pip, Fullscreen or Window)
};

class Viewer {
public:
	explicit Viewer(IViewerHost& host, ViewerConfig cfg = {});
	~Viewer();
	Viewer(const Viewer&) = delete;
	Viewer& operator=(const Viewer&) = delete;

	// ---- the panel
	void setScreen(Size s);
	void open();                 // shows the viewer in the mode it was last in (the first time: ViewerConfig::openMode)
	void close();
	// Pip, Fullscreen, Window or Hidden. A mode change ends the pointer gesture in progress.
	void setMode(Mode m);
	bool visible() const { return ui_.panel().visible(); }
	Mode mode() const { return ui_.panel().mode(); }
	bool collapsed() const { return ui_.panel().collapsed(); }
	Rect frame() const { return ui_.panel().frame(); }
	Rect contentRect() const;    // where the picture goes (screen points); empty when there is none
	bool pictureWanted() const;  // the replay layer should run: visible, not collapsed, a session attached
	std::string savePlace() const { return ui_.panel().serialize(); }
	bool restorePlace(std::string_view text);
	void setWindowButton(bool on) { cfg_.ui.windowButton = on; ui_.setWindowButton(on); }
	void setExportButton(bool on) { cfg_.ui.exportButton = on; ui_.setExportButton(on); }
	void setSkipAfkButton(bool on) { cfg_.ui.skipAfkButton = on; ui_.setSkipAfkButton(on); }
	void setSettingsButton(bool on) { cfg_.ui.settingsButton = on; ui_.setSettingsButton(on); }
	// New settings while the viewer is open: what can change at runtime does (the transport's numbers, the live follow, the loop, the
	// window button). A different open mode than before is what showing the viewer opens next (the same one leaves it where the user put it).
	void applyConfig(const ViewerConfig& cfg);

	// ---- what the panel says
	void setTitle(std::string title) { in_.title = std::move(title); }
	void setExportTab(bool on);  // show the FFmpeg / Export tab, or the replay again
	bool exportTab() const { return ui_.exportTab(); }
	void setRecStatus(const RecStatus& s) { rec_ = s; }
	void setCanBookmark(bool on) { in_.canBookmark = on; }

	// ---- the recording
	void startLoading(AsyncOpen::Job job);
	bool loading() const { return opening_ != nullptr; }
	// Once per frame while the viewer is visible: the finished engine, once. Null while loading, and after a failure (the message
	// is then the overlay's).
	std::unique_ptr<replay::ReplayEngine> pollLoading();
	void showEmpty(std::string text);
	void showError(std::string text);
	// The host created the layer around the engine: the viewer drives its view from now on. `live` (optional) reports on the recording
	// being written, when the engine was opened with it (see live_follow.hpp); when it says the recording is stale, the viewer asks
	// the host to reload, once.
	void attach(view::ReplayView& view, ViewerSession::NowFn now, LiveStatusFn live = {});
	void detach();
	bool hasSession() const { return session_ != nullptr; }
	ViewerSession* session() { return session_.get(); }

	// ---- input (screen points, y up; times from one monotonic clock in ms). Each returns whether the viewer took the event.
	bool pointerDown(Vec2 p, double nowMs);
	bool pointerMove(Vec2 p, double nowMs);
	bool pointerUp(Vec2 p, double nowMs);
	void pointerCancel();
	void otherButton(bool down) { ui_.otherButton(down); }  // a mouse button that is not the primary one
	bool scroll(Vec2 p, double notches);
	bool action(Action a);   // a hotkey; works while hidden only for the actions that say so (hotkeys.hpp)
	bool escape();           // leaves fullscreen; false when there was nothing to do

	// ---- each frame, while visible
	void beforeFrame(double nowMs);                // the governed seek; call before the view's frame()
	void afterFrame(const view::FrameReport& r);   // after it
	// Brings the drawing up to date and returns it.
	const Chrome& chrome(double nowMs);

	const ViewerUi& ui() const { return ui_; }
	const ScrubberModel& scrubber() const { return scrubber_; }
	const ChromeInput& chromeInput() const { return in_; }
	const Overlay& overlay() const { return in_.overlay; }

private:
	void drain();
	void dropSession();
	void route(const Command& c);
	void playback(const Command& c);
	void applyMode(Mode m);
	void notifyIfChanged();
	void refreshScrubber(double nowMs);
	void syncLive();
	Overlay currentOverlay() const;

	IViewerHost& host_;
	ViewerConfig cfg_;
	ViewerUi ui_;
	std::unique_ptr<ViewerSession> session_;
	std::unique_ptr<AsyncOpen> opening_;
	std::string emptyText_, errorText_;

	Mode lastMode_;
	RecStatus rec_;
	ChromeInput in_;
	void syncExportState();  // which controls the tab has right now
	Chrome chrome_;
	ScrubberModel scrubber_;
	ScrubberStamp scrubberStamp_;
	double scrubberBuiltAt_ = 0.0;  // when the model was last built (the host's clock, ms)
	bool haveScrubber_ = false;
	bool reloadAsked_ = false;  // the host was asked to reload because the recording went stale (once per session)

	struct Notified {
		Mode mode = Mode::Hidden;
		bool collapsed = false;
		bool picture = false;
		bool operator==(const Notified&) const = default;
	} notified_;
};

} // namespace ltl::ui
