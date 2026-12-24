// Phase 6: the game's side of the viewer. One node in the scene of the editor (a sibling of the editor, never a child of anything
// of the editor's) that owns
//   * the ltl::ui::Viewer (all the logic: panel, pointer, transport, scrubber, what to draw),
//   * a ChromeNode (draws what the viewer says to draw),
//   * the ReplayLayer (the picture), created when the recording has been scanned.
//
// What it does for the game: forwards the game's input to the Viewer (src/gd/viewer_input.cpp calls the functions below),
// polls the pointer and the window size once per frame while the viewer is visible, asks the recorder host for the REC
// status and for the recording to open, and saves the panel's place. It reads and writes nothing of the editor.
//
// Cost when the viewer is closed: the node is invisible (the scene's traversal stops at it) and its update is not scheduled.
// Both come back when something shows the viewer.
//
// Lifetime: created (ensure()) by the editor lifecycle glue after the editor is up; it lives in the editor's scene and goes with
// it. When that scene stops running (onExit) the controller is "gone": it stops answering input at once, and if the scene is
// entered again it removes itself (the lifecycle glue creates a fresh one for the new session). Nothing is removed from inside
// a traversal.
//
// The interfaces the viewer and the layer call back (IViewerHost, IFrameHooks) are implemented by a small member object, not by
// the node itself: a node with several bases cannot be used with cocos2d's schedule_selector (member-function-pointer casts).
//
// The separate window (EXPERIMENTAL, off unless the "Separate window" setting is on; viewer_window.hpp): while it is open the node
// does not draw into the game's window. visit() draws the viewer (the picture and the controls, laid out for a screen as big as
// the game's) into an off-screen CCRenderTexture instead, reads the pixels back, makes them smaller when they are many, and hands
// them to the window; the window's mouse input comes back as the viewer's pointer input. Nothing of this runs while the window is
// closed.
//
// Live view and settings (Phase 7): the recording is opened together with a LiveHub, the viewer's tap of the writer thread
// (recordingSource() attaches it), so the picture goes on growing while the editor is used and the viewer follows the live edge the
// way its settings say. The hub lives as long as the picture; it is let go of when the controller goes (and a newer viewer's is never
// touched: the detach names the hub). A recording that went stale (its hub overflowed) is opened again by the viewer's own request,
// at most every 1.5 seconds, and when that keeps happening the live view is switched off for the editor session. The mod's settings
// (settings_host.hpp) configure the viewer when it is made and again whenever one of them changes; the ones that shape the picture
// itself (camera, highlights, the speed it opens at, idle skipping) take effect when the recording is opened again.
//
// Main thread only. Names no editor class (tools/check_isolation.py checks that mechanically).
#pragma once
#include <Geode/Geode.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <memory>
#include <string>
#include <vector>

#include "core/settings/settings.hpp"
#include "core/ui/hotkeys.hpp"
#include "core/ui/reopen_policy.hpp"
#include "core/ui/viewer.hpp"
#include "core/ui/window_math.hpp"
#include "gd/export_panel.hpp"
#include "gd/chrome_node.hpp"
#include "gd/replay_layer.hpp"
#include "gd/viewer_window.hpp"

namespace ltl::replay { class LiveHub; }

namespace ltl::gd {

class ViewerController final : public cocos2d::CCNode {
public:
	// The controller of the editor that is open, or nullptr (none yet, or its scene has stopped running).
	static ViewerController* current() noexcept;
	// Touch input (Android and iOS, see gd/touch_input.hpp). touchBegan says whether the viewer takes the touch.
	bool touchBegan(cocos2d::CCPoint point) noexcept;
	void touchMoved(cocos2d::CCPoint point) noexcept;
	void touchEnded(cocos2d::CCPoint point) noexcept;
	// Creates the controller in the scene `anchor` (a node of the editor) lives in; later calls return the same one. nullptr when that
	// scene is not running (yet) or the controller could not be built: the caller may try again later. Call from a deferred call, not
	// from inside onEnter / onExit.
	static ViewerController* ensure(cocos2d::CCNode* anchor) noexcept;

	~ViewerController() override;

	// ---- input, from the game's input events. Each returns whether the viewer took the event (the game then does not see it).
	// All of them are noexcept: an exception is caught, logged, and counts as "not taken".
	bool primaryButton(bool down) noexcept;   // the left mouse button
	void otherButton(bool down) noexcept;     // any other mouse button
	bool scroll(double notches) noexcept;     // > 0: the wheel turned away from the user (zoom in)
	bool action(ltl::ui::Action a) noexcept;  // a hotkey
	bool escape() noexcept;                   // Escape: leaves fullscreen
	// The viewer covers the whole screen and everything underneath is blocked: no keys and no mouse reach the editor.
	bool modal() const noexcept;

	void update(float dt) override;
	void visit() override;  // normally the node's own; with the separate window open it draws off screen (see above)
	void onEnter() override;
	void onExit() override;

	// For the self-checks.
	ltl::ui::Viewer& viewer() { return *m_viewer; }

private:
	// What the viewer and the layer call back into.
	class Bridge final : public ltl::ui::IViewerHost, public IFrameHooks {
	public:
		explicit Bridge(ViewerController& owner) : m_(owner) {}
		void addBookmark() override { m_.hostAddBookmark(); }
		void reload() override { m_.hostReload(); }
		const ltl::ui::ExportView* exportView() override { return m_.hostExportView(); }
		void exportTabChanged(bool open) override { m_.hostExportTab(open); }
		void exportPress(ltl::ui::ExportControl control) override { m_.hostExportPress(control); }
		void openSettings() override { m_.hostOpenSettings(); }
		void skipAfkChanged(bool on) override { m_.hostSkipAfkChanged(on); }
		void requestWindow(bool on) override { m_.hostRequestWindow(on); }
		void stateChanged() override { m_.hostStateChanged(); }
		void placeSettled() override { m_.hostPlaceSettled(); }
		void notice(const std::string& text) override { m_.hostNotice(text); }
		void beforeFrame(double nowMs) override { m_.hostBeforeFrame(nowMs); }
		void afterFrame(ltl::view::FrameReport const& report) override { m_.hostAfterFrame(report); }

	private:
		ViewerController& m_;
	};

	ViewerController();
	bool setup();
	void retire();
	void removeSelf(float);

	void hostAddBookmark();
	void hostReload();
	// ---- the FFmpeg / Export tab (ExportPanel is made when the tab is first opened)
	const ltl::ui::ExportView* hostExportView();
	void hostExportTab(bool open);
	void hostExportPress(ltl::ui::ExportControl control);
	void hostOpenSettings();
	void hostSkipAfkChanged(bool on);
	void pickArea(std::function<void(std::optional<ltl::view::Rect>)> done);  // hides the viewer while the editor is shown for a drag
	void hostRequestWindow(bool on);
	void hostStateChanged();
	void hostPlaceSettled();
	void hostNotice(const std::string& text);
	void hostBeforeFrame(double nowMs);
	void hostAfterFrame(ltl::view::FrameReport const& report);

	// ---- the separate window (experimental)
	enum class WindowRequest : std::uint8_t { None, Open, Close };
	bool windowAllowed() const noexcept;   // the "Separate window" setting
	void syncWindowButton();               // the window button follows the setting (and stays while a window is open)
	void serveWindowRequest();             // update(): opens or closes the window the viewer asked for
	bool openWindow();                     // false, with a notice, when it cannot
	void closeWindow();                    // idempotent; the viewer's mode is the caller's business
	void windowClosedByUser();
	void pumpWindow(double nowMs);         // the window's input, to the viewer
	bool ensureTarget();                   // the off-screen target and the size of the picture the window shows
	void releaseTarget();
	void renderWindowFrame() noexcept;     // visit(): one pass off screen, read back, shown
	void windowFault(char const* what) noexcept;  // the window stops after an error: update() takes it down
	void handleWindowFault();

	bool live() const noexcept;  // the viewer is visible and working
	void setTicking(bool on);
	void syncScreen();
	void refreshStatus(double nowMs, bool force);
	void pollPointer(double nowMs);
	void beginOpen();
	void adoptEngine(std::unique_ptr<ltl::replay::ReplayEngine> engine);
	void dropPicture();
	void syncSettings();              // a setting changed: what the viewer is configured with is made again
	void dropLive() noexcept;         // lets go of the picture's live feed at the writer
	void releaseLive() noexcept;      // ... and of the one that was attached for an open that is not done
	void placePicture(bool visible);
	void fail(char const* where, char const* what) noexcept;

	Bridge m_bridge{*this};           // before m_viewer: the viewer is built around it
	std::unique_ptr<ltl::ui::Viewer> m_viewer;
	std::unique_ptr<ExportPanel> m_export;
	ChromeNode* m_chrome = nullptr;   // children are owned by the node tree
	ReplayLayer* m_layer = nullptr;

	bool m_ticking = false;           // update() is scheduled
	bool m_dirty = true;              // something changed that update() has to look at
	bool m_placeDirty = false;        // the panel's place has to be saved
	bool m_reload = false;            // open the recording (again) at the next update
	bool m_wasVisible = false;
	bool m_gone = false;              // the scene stopped running: no input, no work
	bool m_dead = false;              // too many failures: the viewer switched itself off
	int m_failures = 0;
	float m_screenW = 0.f, m_screenH = 0.f;
	double m_statusAt = -1e9;         // when the REC status was last read
	double m_lastPointerX = -1e9, m_lastPointerY = -1e9;
	std::string m_levelName;
	std::string m_title;

	// The separate window.
	std::unique_ptr<ViewerWindow> m_win;
	cocos2d::CCRenderTexture* m_rt = nullptr;      // retained; the viewer is drawn into it while the window is open
	ltl::ui::PixelSize m_rtPoints;                 // what it was made for: the game's window in points
	ltl::ui::PixelSize m_rtPixels;                 // its size in pixels (what is read back)
	ltl::ui::PixelSize m_shown;                    // the size of the picture the window shows: m_rtPixels made smaller by m_reduce
	int m_reduce = 1;
	std::vector<std::uint8_t> m_readback;          // the full-size read, when the picture is made smaller
	ltl::ui::RefreshPolicy m_refresh;              // when the window's picture is drawn again
	std::vector<WindowEvent> m_events;             // pumpWindow's scratch
	WindowRequest m_windowRequest = WindowRequest::None;
	bool m_windowFault = false;                    // an error in the off-screen pass: update() takes the window down
	std::string m_windowFaultText;
	std::string m_whyNoTarget;
	bool m_windowBroken = false;                   // after a fault the window is not offered again in this editor session
	bool m_windowButton = false;                   // what the viewer was last told about the window button

	// The live view and the settings (Phase 7).
	std::shared_ptr<ltl::replay::LiveHub> m_hub;       // the live feed of the picture that is shown (null: it is not live)
	std::shared_ptr<ltl::replay::LiveHub> m_openHub;   // the one attached for the open that is under way
	std::shared_ptr<std::atomic<bool>> m_openLive;     // that open's answer: the engine took the hub's session in
	ltl::settings::Settings m_settings;                // what the viewer was last configured from
	std::uint32_t m_settingsGen = 0;                   // settingsGeneration() when m_settings was read
	ltl::ui::ReopenPolicy m_reopen;                    // when an open may begin, and when the live view gives up (this editor session)
	bool m_reloadAuto = false;                         // the reload that is waiting is the viewer's own: the recording went stale

	// What the picture's placement was last set to (the layer is only touched when this changes).
	float m_placedX = -1e9f, m_placedY = -1e9f, m_placedW = -1.f, m_placedH = -1.f;
};

} // namespace ltl::gd
