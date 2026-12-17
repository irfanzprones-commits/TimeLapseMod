#include "gd/viewer_controller.hpp"

#include <Geode/ui/Notification.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <exception>
#include <new>
#include <thread>
#include <utility>

#include "core/rec/flush_barrier.hpp"
#include "core/replay/live.hpp"
#include "core/settings/settings.hpp"
#include "core/store/session_store.hpp"
#include "core/ui/async_open.hpp"
#include "core/ui/live_follow.hpp"
#include "gd/recorder_host.hpp"
#include "gd/settings_host.hpp"
#include "gd/steady_clock.hpp"

using namespace geode::prelude;

namespace ltl::gd {

namespace {

// The controller of the editor that is open (see viewer_controller.hpp). Main thread only.
ViewerController* s_current = nullptr;

#ifdef GEODE_IS_MOBILE
// Phones have no mouse: this invisible layer hands fingers to the viewer. It is asked before the editor's and the pause menu's
// own touch handlers, and lets through every touch the viewer does not want. CCLayer adds and removes it with the scene.
class TouchCatcher final : public CCLayer {
public:
	static TouchCatcher* create() {
		auto* ret = new (std::nothrow) TouchCatcher();
		if (ret && ret->init()) {
			ret->setTouchEnabled(true);
			ret->autorelease();
			return ret;
		}
		delete ret;
		return nullptr;
	}
	void registerWithTouchDispatcher() override {
		CCDirector::sharedDirector()->getTouchDispatcher()->addTargetedDelegate(this, -1000, true);
	}
	bool ccTouchBegan(CCTouch* t, CCEvent*) override {
		auto* c = ViewerController::current();
		return c && c->touchBegan(t->getID(), t->getLocation());
	}
	void ccTouchMoved(CCTouch* t, CCEvent*) override {
		if (auto* c = ViewerController::current()) c->touchMoved(t->getID(), t->getLocation());
	}
	void ccTouchEnded(CCTouch* t, CCEvent*) override {
		if (auto* c = ViewerController::current()) c->touchEnded(t->getID(), t->getLocation(), false);
	}
	void ccTouchCancelled(CCTouch* t, CCEvent*) override {
		if (auto* c = ViewerController::current()) c->touchEnded(t->getID(), t->getLocation(), true);
	}
};
#endif

constexpr int kSceneZ = 99990;           // above the editor and its popups: this is an overlay
constexpr int kMaxFailures = 3;          // consecutive failed frames before the viewer switches itself off
constexpr double kStatusEveryMs = 100.0; // how often the recorder's figures are read while the viewer is visible
constexpr float kFallbackW = 320.f;      // the picture's size until the panel says what it is
constexpr float kFallbackH = 180.f;
constexpr char kPlaceKey[] = "viewer-place";
constexpr int kMaxShownWidth = 1600;               // the picture handed to the window is at most this wide (it is made smaller by a whole factor)
constexpr long long kMaxTargetPixels = 12000000;   // the game's window, in the render target's pixels, may not be bigger than about 4K
constexpr int kLiveAttachWaitMs = 5000;            // how long the open waits for the writer to take the live tap before it opens the file as it is

void toast(std::string const& text, NotificationIcon icon, float seconds) noexcept {
	try {
		if (auto* n = Notification::create(text, icon, seconds)) n->show();
	} catch (...) {
	}
}

ltl::ui::RecStatus::State toUi(ltl::rec::Recorder::State s) {
	using R = ltl::rec::Recorder::State;
	switch (s) {
		case R::NoSession: return ltl::ui::RecStatus::State::NoSession;
		case R::Active: return ltl::ui::RecStatus::State::Active;
		case R::Paused: return ltl::ui::RecStatus::State::Paused;
		case R::Stopped: return ltl::ui::RecStatus::State::Stopped;
	}
	return ltl::ui::RecStatus::State::NoSession;
}

// The job the worker thread runs to open the recording of the editor that is open. It captures copies and shared pointers only:
// the recorder host may be torn down (game exit) while it runs.
//   1. wait until the writer has flushed what it was given: until the hub has heard that it is attached (the writer flushes the file
//      first) or, with no hub, until the barrier is released, so that the file holds what the recorder had written;
//   2. find the file THIS editor session writes: the store's last successful open must be newer than the one before the session;
//   3. open and scan it (the file is still being written: the reader takes what is flushed); with the hub, join the session being
//      recorded to it, so that the engine goes on with what is written from now on. `live` says whether that was done.
// The writer being too busy to take the hub within kLiveAttachWaitMs is not an error: the file is opened as it is (not live; the
// picture is then stale as soon as the hub does attach, and the viewer opens the recording again by itself).
ltl::ui::AsyncOpen::Job openJob(RecordingSource src, ltl::replay::EngineConfig cfg, std::shared_ptr<std::atomic<bool>> live) {
	return [src = std::move(src), cfg, live = std::move(live)](ltl::replay::ScanControl& ctl) -> ltl::Result<std::unique_ptr<ltl::replay::ReplayEngine>> {
		using namespace std::chrono;
		bool hubReady = false;
		if (src.live) {
			const auto giveUp = steady_clock::now() + milliseconds(kLiveAttachWaitMs);
			while (!(hubReady = src.live->status().attached)) {
				if (ctl.cancel.load()) return ltl::fail(ltl::ErrorCode::InvalidState, "cancelled");
				if (steady_clock::now() >= giveUp) break;
				std::this_thread::sleep_for(milliseconds(5));
			}
		} else if (src.barrier) {
			const auto giveUp = steady_clock::now() + seconds(5);
			while (!src.barrier->wait(milliseconds(50))) {
				if (ctl.cancel.load()) return ltl::fail(ltl::ErrorCode::InvalidState, "cancelled");
				if (steady_clock::now() >= giveUp) break;  // the writer is busy: open what the file has
			}
		}
		if (!src.store) return ltl::fail(ltl::ErrorCode::InvalidState, "there is no recording store");
		const auto report = src.store->lastOpen();
		if (report.sequence <= src.openedBefore || report.file.empty())
			return ltl::fail(ltl::ErrorCode::InvalidState, "this editor session has no recording file (see the Geometry Dash log)");
		const auto path = src.dir / report.file;
		if (hubReady) return ltl::ui::AsyncOpen::liveFileJob(path, src.live, cfg, live)(ctl);
		return ltl::ui::AsyncOpen::fileJob(path, cfg)(ctl);
	};
}

// OpenGL keeps an error flag; errors that earlier code left there must not be taken for the read-back's.
void drainGlErrors() noexcept {
	for (int i = 0; i < 16; ++i)
		if (glGetError() == GL_NO_ERROR) break;
}

// One pass off screen: the target is bound and cleared while this lives and the layer clips in the target's pixels; both are put back
// however the pass ends (the target's end() restores the projection, the viewport and the framebuffer that were bound).
class TargetPass {
public:
	TargetPass(cocos2d::CCRenderTexture& target, ReplayLayer* layer, float scaleX, float scaleY) : m_target(target), m_layer(layer) {
		m_target.beginWithClear(0.f, 0.f, 0.f, 1.f);
		if (m_layer) m_layer->setScissorScale(scaleX, scaleY);
	}
	~TargetPass() {
		if (m_layer) m_layer->setScissorScale(0.f, 0.f);
		m_target.end();
	}
	TargetPass(TargetPass const&) = delete;
	TargetPass& operator=(TargetPass const&) = delete;

private:
	cocos2d::CCRenderTexture& m_target;
	ReplayLayer* m_layer;
};

} // namespace

// ---- creation and lifetime ------------------------------------------------------------------------------------

ViewerController::ViewerController() = default;

ViewerController::~ViewerController() {
	if (s_current == this) s_current = nullptr;
	releaseLive();
	// The viewer lets go of the picture's view before the layer (a child, released by ~CCNode) goes away.
	if (m_viewer) m_viewer->detach();
	if (m_layer) m_layer->setFrameHooks(nullptr);
	m_win.reset();
	releaseTarget();
}

ViewerController* ViewerController::current() noexcept {
	return s_current && !s_current->m_gone ? s_current : nullptr;
}

ViewerController* ViewerController::ensure(cocos2d::CCNode* anchor) noexcept {
	try {
		// The scene `anchor` lives in: the root of its parent chain. (Not the director's running scene: during a transition that is
		// the transition, which is not where this editor lives.)
		CCNode* scene = anchor;
		while (scene && scene->getParent()) scene = scene->getParent();
		if (!scene || scene == anchor || !scene->isRunning()) return nullptr;

		if (s_current) {
			if (s_current->getParent() == scene && !s_current->m_gone) return s_current;
			s_current->retire();  // belongs to a scene that is going away
		}

		auto* c = new (std::nothrow) ViewerController();
		if (!c) return nullptr;
		bool ok = false;
		try {
			ok = c->setup();
		} catch (...) {
			ok = false;
		}
		if (!ok) {
			delete c;
			log::error("[LTL] viewer: could not be created");
			return nullptr;
		}
		c->autorelease();
		s_current = c;
		scene->addChild(c, kSceneZ);
		return c;
	} catch (std::exception const& e) {
		log::error("[LTL] viewer: ensure: {}", e.what());
	} catch (...) {
		log::error("[LTL] viewer: ensure: unknown exception");
	}
	return nullptr;
}

bool ViewerController::setup() {
	if (!CCNode::init()) return false;
	m_settings = settings();
	m_settingsGen = settingsGeneration();
	ltl::ui::ViewerConfig cfg = ltl::settings::viewerConfig(m_settings);
	cfg.ui.windowButton = false;  // offered only while the "Separate window" setting is on (syncWindowButton)
	m_viewer = std::make_unique<ltl::ui::Viewer>(m_bridge, cfg);
	m_viewer->setWindowButton(false);  // offered only while the "Separate window" setting is on (syncWindowButton)
	m_windowButton = false;
	m_chrome = ChromeNode::create();
	if (!m_chrome) return false;
	this->addChild(m_chrome, 1);
#ifdef GEODE_IS_MOBILE
	auto* touches = TouchCatcher::create();
	if (!touches) return false;
	this->addChild(touches);
#endif
	this->setVisible(false);  // a closed viewer costs the scene traversal one branch

	CCSize const win = CCDirector::sharedDirector()->getWinSize();
	m_screenW = win.width;
	m_screenH = win.height;
	m_viewer->setScreen({win.width, win.height});
	std::string const place = Mod::get()->getSavedValue<std::string>(kPlaceKey, std::string());
	if (!place.empty()) m_viewer->restorePlace(place);
	refreshStatus(steadyNowMs(), true);
	syncWindowButton();
	return true;
}

void ViewerController::retire() {
	if (m_gone) return;
	m_gone = true;
	if (s_current == this) s_current = nullptr;
	try {
		if (m_viewer) m_viewer->pointerCancel();
		m_win.reset();  // the window goes with the editor
		releaseTarget();
	} catch (...) {
	}
	releaseLive();  // nobody reads the feed any more
	setTicking(false);
}

void ViewerController::onEnter() {
	CCNode::onEnter();
	// A scene that was left and is entered again (a scene that was pushed over): the lifecycle glue starts a fresh viewer for the new
	// recording session, so this one goes. (Removing it here, inside the traversal, is not safe: next frame.)
	if (m_gone) this->scheduleOnce(schedule_selector(ViewerController::removeSelf), 0.f);
}

void ViewerController::onExit() {
	retire();
	CCNode::onExit();
}

void ViewerController::removeSelf(float) {
	this->removeFromParentAndCleanup(true);
}

void ViewerController::setTicking(bool on) {
	if (on == m_ticking) return;
	m_ticking = on;
	if (on) this->scheduleUpdateWithPriority(1);  // after the layer's own update (priority 0)
	else this->unscheduleUpdate();
}

// ---- the frame --------------------------------------------------------------------------------------------------

void ViewerController::update(float) {
	if (m_gone || m_dead || !m_viewer) {
		setTicking(false);
		return;
	}
	try {
		double const now = steadyNowMs();
		syncSettings();
		syncScreen();
		if (m_windowFault) handleWindowFault();
		serveWindowRequest();  // the window the viewer asked for (and with it the viewer's mode)
		pumpWindow(now);       // what happened in the window
		bool const visible = m_viewer->visible();
		if (visible && !m_wasVisible && !m_viewer->hasSession() && !m_viewer->loading()) m_reload = true;  // opening shows the recording
		m_wasVisible = visible;
		// The viewer left the window's mode by itself (its close button, a hotkey): the window goes with it.
		if (m_win && m_viewer->mode() != ltl::ui::Mode::Window) closeWindow();

		if (visible) {
			refreshStatus(now, m_dirty);
			if (m_reload && m_reopen.ready(now)) {  // (a reload that comes too soon after the last open waits)
				m_reload = false;
				beginOpen();
			}
#ifndef GEODE_IS_MOBILE
			if (!m_win) pollPointer(now);  // with the window open the pointer is the window's, not the game's
#endif
			if (auto engine = m_viewer->pollLoading()) adoptEngine(std::move(engine));
			if (m_layer && m_layer->failed()) {
				dropPicture();
				dropLive();  // there is nothing left to follow the recording
				if (!m_viewer->loading())
					m_viewer->showError("The picture stopped after an error (see the Geometry Dash log). Reload opens the recording again.");
			}
		}
		placePicture(visible);
		this->setVisible(visible);
		if (visible) {
			bool const redrawn = m_chrome->apply(m_viewer->chrome(now));
			if (m_win) {
				if (redrawn) m_refresh.activity(now);  // the controls changed (a clock, a hover): the window shows it
				m_refresh.setPlaying(m_viewer->chromeInput().transport.playing);
			}
		}

		if (m_placeDirty) {
			m_placeDirty = false;
			Mod::get()->setSavedValue<std::string>(kPlaceKey, m_viewer->savePlace());
		}
		m_dirty = false;
		m_failures = 0;
		if (!visible && m_windowRequest == WindowRequest::None) setTicking(false);  // nothing to do until something shows the viewer again
	} catch (std::exception const& e) {
		fail("update", e.what());
	} catch (...) {
		fail("update", "unknown exception");
	}
}

void ViewerController::hostBeforeFrame(double nowMs) {
	if (m_viewer) m_viewer->beforeFrame(nowMs);
}

void ViewerController::hostAfterFrame(ltl::view::FrameReport const& report) {
	if (m_viewer) m_viewer->afterFrame(report);
	if (m_win && (report.ops > 0 || report.backlog > 0)) m_refresh.activity(steadyNowMs());  // the picture changed
}

void ViewerController::syncScreen() {
	CCSize const s = CCDirector::sharedDirector()->getWinSize();
	if (s.width == m_screenW && s.height == m_screenH) return;
	m_screenW = s.width;
	m_screenH = s.height;
	m_viewer->setScreen({s.width, s.height});
	m_dirty = true;
}

void ViewerController::refreshStatus(double nowMs, bool force) {
	if (!force && nowMs - m_statusAt < kStatusEveryMs) return;
	m_statusAt = nowMs;
	RecorderStatus const s = recorderStatus();
	ltl::ui::RecStatus r;
	r.state = toUi(s.state);
	r.writerHealthy = s.writerHealthy;
	r.droppedMessages = s.droppedMessages;
	r.sessionMs = s.sessionMs;
	r.error = s.error;
	m_viewer->setRecStatus(r);
	m_viewer->setCanBookmark(s.state == ltl::rec::Recorder::State::Active || s.state == ltl::rec::Recorder::State::Paused);
	if (m_title.empty() || s.levelName != m_levelName) {
		m_levelName = s.levelName;
		m_title = m_levelName.empty() ? std::string("Timelapse") : "Timelapse: " + m_levelName;
		m_viewer->setTitle(m_title);
		if (m_win) m_win->setTitle(m_title);
	}
	syncWindowButton();
}

void ViewerController::pollPointer(double nowMs) {
	CCPoint const p = geode::cocos::getMousePos();
	if (p.x == m_lastPointerX && p.y == m_lastPointerY) return;
	m_lastPointerX = p.x;
	m_lastPointerY = p.y;
	m_viewer->pointerMove({p.x, p.y}, nowMs);
}

// ---- the picture --------------------------------------------------------------------------------------------------

void ViewerController::beginOpen() {
	double const now = steadyNowMs();
	ltl::settings::Settings const s = settings();
	// The viewer's own reloads (what it shows went stale: it will not grow any more) that come again and again, one right after the
	// other, would loop; the live view gives up for the editor session then and the recording is opened as it is (reopen_policy.hpp).
	auto const began = m_reopen.begin(now, std::exchange(m_reloadAuto, false));
	if (began.justGaveUp) {
		auto const& c = m_reopen.config();
		log::warn("[LTL] viewer: the live view went stale {} times within {} s: it is off for this editor session", c.maxAutomatic,
			static_cast<int>(c.windowMs / 1000.0));
		toast("The live view kept going out of date, so it is off for this editor session: Reload shows what has been recorded so far. "
		      "A higher \"Memory for the live view\" in the settings may help.",
			NotificationIcon::Warning, 6.f);
	}
	// The hub that carries the live feed is attached to the writer by recordingSource(); without one the recording is opened as it is.
	std::shared_ptr<ltl::replay::LiveHub> hub;
	if (began.live) hub = std::make_shared<ltl::replay::LiveHub>(ltl::settings::liveMemoryBytes(s));
	RecordingSource src = recordingSource(std::move(hub));
	if (!src.whyNot.empty()) {
		if (m_viewer->hasSession()) toast(src.whyNot, NotificationIcon::Warning, 3.f);  // keep the picture there is
		else m_viewer->showEmpty(src.whyNot);
		return;
	}
	m_openHub = src.live;  // null when the writer did not take the attach: the engine is then not live
	m_openLive = std::make_shared<std::atomic<bool>>(false);
	m_viewer->startLoading(openJob(std::move(src), ltl::settings::engineConfig(s), m_openLive));
}

void ViewerController::adoptEngine(std::unique_ptr<ltl::replay::ReplayEngine> engine) {
	dropPicture();  // the old picture (a reload) goes first: no frame is drawn from it after the new one is ready
	ltl::ui::Rect const r = m_viewer->contentRect();
	CCSize const size = r.isEmpty() ? CCSize(kFallbackW, kFallbackH) : CCSize(static_cast<float>(r.width()), static_cast<float>(r.height()));
	ReplayLayer* layer = ReplayLayer::create(std::move(engine), size, ltl::settings::viewConfig(settings()));
	if (!layer) {
		releaseLive();  // the feed that was attached for this picture has no reader now
		m_viewer->showError("The picture could not be started: the game's block sprites were not found (see the Geometry Dash log).");
		return;
	}
	layer->setFrameHooks(&m_bridge);
	this->addChild(layer, 0);
	m_layer = layer;
	m_placedW = -1.f;  // place it at the next update
	// The feed of the picture that has just been replaced was let go of at the writer when this one's was attached: only the pointer goes.
	m_hub = std::move(m_openHub);
	bool const openedLive = m_openLive && m_openLive->load();
	m_openLive.reset();
	ltl::ui::LiveStatusFn liveFn;
	if (m_hub) liveFn = [hub = m_hub, openedLive] { return ltl::ui::liveStatusOf(hub->status(), openedLive); };
	m_viewer->attach(layer->view(), [] { return steadyNowMs(); }, std::move(liveFn));
}

void ViewerController::dropLive() noexcept {
	if (m_hub) detachLiveTap(m_hub.get());
	m_hub.reset();
}

void ViewerController::releaseLive() noexcept {
	try {
		if (m_hub) detachLiveTap(m_hub.get());
		if (m_openHub && m_openHub != m_hub) detachLiveTap(m_openHub.get());
	} catch (...) {
	}
	m_hub.reset();
	m_openHub.reset();
	m_openLive.reset();
}

void ViewerController::syncSettings() {
	std::uint32_t const gen = settingsGeneration();
	if (gen == m_settingsGen) return;
	m_settingsGen = gen;
	ltl::settings::Settings const s = settings();
	if (s == m_settings) return;  // a key binding or a setting of another part changed: nothing for the viewer
	m_settings = s;
	ltl::ui::ViewerConfig cfg = ltl::settings::viewerConfig(s);
	cfg.ui.windowButton = m_windowButton;  // the window button is this controller's to decide (syncWindowButton)
	m_viewer->applyConfig(cfg);
	syncWindowButton();
	m_dirty = true;
	if (!m_gone && !m_dead) setTicking(true);
}

void ViewerController::dropPicture() {
	if (m_viewer) m_viewer->detach();  // before the layer (and the view inside it) is released
	if (m_layer) {
		m_layer->setFrameHooks(nullptr);
		m_layer->removeFromParentAndCleanup(true);
		m_layer = nullptr;
	}
}

void ViewerController::placePicture(bool visible) {
	if (!m_layer) return;
	ltl::ui::Rect const r = m_viewer->contentRect();
	bool const want = visible && m_viewer->pictureWanted() && !r.isEmpty();
	if (want) {
		float const x = static_cast<float>(r.x0), y = static_cast<float>(r.y0);
		float const w = static_cast<float>(r.width()), h = static_cast<float>(r.height());
		if (x != m_placedX || y != m_placedY || w != m_placedW || h != m_placedH) {
			m_layer->setPosition(CCPoint(x, y));
			m_layer->setViewportSize(CCSize(w, h));
			m_placedX = x;
			m_placedY = y;
			m_placedW = w;
			m_placedH = h;
		}
	}
	m_layer->setActive(want);
}

void ViewerController::fail(char const* where, char const* what) noexcept {
	try {
		log::error("[LTL] viewer: exception in {}: {}", where, what);
		if (++m_failures < kMaxFailures || m_dead) return;
		m_dead = true;
		log::error("[LTL] viewer: switched off after {} failures in a row; the editor is not affected", m_failures);
		this->setVisible(false);
		setTicking(false);
		if (m_viewer) m_viewer->pointerCancel();
		if (m_layer) m_layer->setActive(false);
	} catch (...) {
	}
}

// ---- input ------------------------------------------------------------------------------------------------------------

bool ViewerController::live() const noexcept {
	return !m_gone && !m_dead && m_viewer && m_viewer->visible();
}

bool ViewerController::modal() const noexcept {
	return live() && m_viewer->mode() == ltl::ui::Mode::Fullscreen;
}

#ifdef GEODE_IS_MOBILE
bool ViewerController::touchBegan(int id, CCPoint p) noexcept {
	try {
		if (!live()) return false;
		if (m_touchId != -1) return modal();  // a second finger: ignored, and kept from the editor when fullscreen
		syncScreen();
		bool const taken = m_viewer->pointerDown({p.x, p.y}, steadyNowMs()) || modal();
		if (taken) m_touchId = id;
		return taken;
	} catch (std::exception const& e) {
		fail("touchBegan", e.what());
	} catch (...) {
		fail("touchBegan", "unknown exception");
	}
	return false;
}

void ViewerController::touchMoved(int id, CCPoint p) noexcept {
	try {
		if (id == m_touchId && live()) m_viewer->pointerMove({p.x, p.y}, steadyNowMs());
	} catch (...) {
		fail("touchMoved", "exception");
	}
}

void ViewerController::touchEnded(int id, CCPoint p, bool cancelled) noexcept {
	try {
		if (id != m_touchId) return;
		m_touchId = -1;
		if (!m_viewer) return;
		double const now = steadyNowMs();
		if (cancelled) m_viewer->pointerCancel();
		else m_viewer->pointerUp({p.x, p.y}, now);
		m_viewer->pointerMove({-1e6, -1e6}, now);  // a lifted finger hovers over nothing
	} catch (...) {
		fail("touchEnded", "exception");
	}
}
#endif

bool ViewerController::primaryButton(bool down) noexcept {
	try {
		if (!live()) return false;
		if (m_win && down) return false;  // with the window open the pointer is the window's; the release of an earlier press still comes through
		syncScreen();
		CCPoint const p = geode::cocos::getMousePos();
		double const now = steadyNowMs();
		bool const taken = down ? m_viewer->pointerDown({p.x, p.y}, now) : m_viewer->pointerUp({p.x, p.y}, now);
		return taken || (down && modal());
	} catch (std::exception const& e) {
		fail("primaryButton", e.what());
	} catch (...) {
		fail("primaryButton", "unknown exception");
	}
	return false;
}

void ViewerController::otherButton(bool down) noexcept {
	try {
		if (live() && !(m_win && down)) m_viewer->otherButton(down);
	} catch (...) {
	}
}

bool ViewerController::scroll(double notches) noexcept {
	try {
		if (!live() || m_win) return false;  // the game's wheel is not the window's
		syncScreen();
		CCPoint const p = geode::cocos::getMousePos();
		bool const taken = m_viewer->scroll({p.x, p.y}, notches);
		return taken || modal();
	} catch (std::exception const& e) {
		fail("scroll", e.what());
	} catch (...) {
		fail("scroll", "unknown exception");
	}
	return false;
}

bool ViewerController::action(ltl::ui::Action a) noexcept {
	try {
		if (m_gone || m_dead || !m_viewer) return false;
		syncSettings();  // a setting changed since the last frame (the viewer was hidden): the hotkey acts on the new ones
		syncScreen();
		bool const took = m_viewer->action(a);
		if (took) {
			m_dirty = true;
			setTicking(true);
		}
		return took;
	} catch (std::exception const& e) {
		fail("action", e.what());
	} catch (...) {
		fail("action", "unknown exception");
	}
	return false;
}

bool ViewerController::escape() noexcept {
	try {
		return live() && m_viewer->escape();
	} catch (...) {
		return false;
	}
}

// ---- what the viewer and the layer call back (through m_bridge) ----

void ViewerController::hostAddBookmark() {
	std::uint32_t const n = ltl::gd::addBookmark();
	if (n != 0) toast("Bookmark " + std::to_string(n) + " added", NotificationIcon::Success, 1.2f);
	else toast("No bookmark was added: this editor session is not being recorded.", NotificationIcon::Warning, 2.5f);
}

void ViewerController::hostReload() {
	m_reload = true;  // done by update(): reading the recording is not something to do inside a click
	if (m_viewer && m_viewer->session() && m_viewer->session()->liveStale()) m_reloadAuto = true;  // what is shown went out of date
	m_dirty = true;
	setTicking(true);
}

void ViewerController::hostNotice(const std::string& text) {
	toast(text, NotificationIcon::None, 1.4f);
}

void ViewerController::hostRequestWindow(bool on) {
	m_windowRequest = on ? WindowRequest::Open : WindowRequest::Close;  // served by update(): not something to do inside a click
	m_dirty = true;
	if (!m_gone && !m_dead) setTicking(true);
}

void ViewerController::hostStateChanged() {
	m_dirty = true;
	if (m_win) m_refresh.activity(steadyNowMs());
	if (!m_gone && !m_dead) setTicking(true);
}

void ViewerController::hostPlaceSettled() {
	m_placeDirty = true;
	m_dirty = true;
	if (m_win) m_refresh.activity(steadyNowMs());
	if (!m_gone && !m_dead) setTicking(true);
}


// ---- the separate window (experimental) --------------------------------------------------------------------------------------
// The flow: the viewer asks (requestWindow) -> update() serves the request (openWindow / closeWindow, then the viewer's mode) ->
// while the window is open update() pumps its input into the viewer and feeds the refresh policy, and visit() draws the viewer
// off screen when the policy says it is due -> a fault in that pass (an exception, a GL error) takes the window down and it is not
// offered again in this editor session.

bool ViewerController::windowAllowed() const noexcept {
	return settings().separateWindow;  // (never throws; read from Geode again only after a change)
}

void ViewerController::syncWindowButton() {
	bool const want = !m_windowBroken && (windowAllowed() || m_win != nullptr);  // while a window is open the way back must be there
	if (want == m_windowButton) return;
	m_windowButton = want;
	m_viewer->setWindowButton(want);
	m_dirty = true;
}

void ViewerController::serveWindowRequest() {
	WindowRequest const req = std::exchange(m_windowRequest, WindowRequest::None);
	if (req == WindowRequest::None) return;
	if (req == WindowRequest::Open) {
		if (m_win) return;
		// Asked to open the viewer in a window and it cannot: it opens in the game instead (a visible viewer stays where it is).
		if (!openWindow() && !m_viewer->visible()) m_viewer->setMode(ltl::ui::Mode::Pip);
		return;
	}
	// Close: from the window button the viewer is still in the window's mode and goes back into the game; from its close button
	// it is hidden already and stays so.
	bool const backToGame = m_viewer->mode() == ltl::ui::Mode::Window;
	closeWindow();
	if (backToGame) m_viewer->setMode(ltl::ui::Mode::Pip);
}

bool ViewerController::openWindow() {
	if (m_win) return true;
	if (!windowAllowed()) {
		toast("The separate window is off. Turn on \"Separate window\" in the settings of Level Timelapse (experimental).", NotificationIcon::Warning, 4.f);
		return false;
	}
	if (m_windowBroken) {
		toast("The separate window stopped after an error and stays off until the game is restarted (see the Geometry Dash log).", NotificationIcon::Warning, 4.f);
		return false;
	}
	if (!ensureTarget()) {
		std::string const why = m_whyNoTarget.empty() ? std::string("the off-screen picture could not be made") : m_whyNoTarget;
		log::warn("[LTL] viewer: the separate window could not be started: {}", why);
		toast("The separate window could not be started: " + why, NotificationIcon::Error, 4.f);
		return false;
	}
	std::string why;
	std::unique_ptr<ViewerWindow> win = ViewerWindow::open(m_title.empty() ? std::string("Timelapse") : m_title, m_shown, why);
	if (!win) {
		releaseTarget();
		log::warn("[LTL] viewer: the separate window could not be opened: {}", why);
		toast("The separate window could not be opened: " + why, NotificationIcon::Error, 4.f);
		return false;
	}
	m_win = std::move(win);
	m_refresh = ltl::ui::RefreshPolicy{};
	m_refresh.invalidate();           // the first picture
	m_placedW = -1.f;                 // the picture is placed again, for the window's layout
	m_viewer->setWindowButton(true);  // the way back into the game
	m_windowButton = true;
	m_viewer->setMode(ltl::ui::Mode::Window);
	log::info("[LTL] viewer: separate window open (target {}x{} px, shown at {}x{}, made smaller by {})", m_rtPixels.w, m_rtPixels.h, m_shown.w,
	          m_shown.h, m_reduce);
	return true;
}

void ViewerController::closeWindow() {
	if (!m_win) return;
	m_win.reset();
	releaseTarget();
	m_events.clear();
	m_placedW = -1.f;                          // placed again for the layout it goes back to
	m_lastPointerX = m_lastPointerY = -1e9;    // the game's pointer is the viewer's again: the next poll tells where it is
	m_dirty = true;
	setTicking(true);                          // update() finishes the change
}

void ViewerController::windowClosedByUser() {
	closeWindow();
	m_viewer->setMode(ltl::ui::Mode::Hidden);  // reported with setMode, as the viewer expects; it asks for nothing more
}

void ViewerController::pumpWindow(double nowMs) {
	if (!m_win) return;
	m_events.clear();
	m_win->pump(m_events);
	bool closed = !m_win->alive();  // destroyed from outside
	for (WindowEvent const& e : m_events) {
		ltl::ui::Vec2 const p{e.fx * m_screenW, e.fy * m_screenH};
		switch (e.kind) {
			case WindowEvent::Kind::Down: m_viewer->pointerDown(p, nowMs); break;
			case WindowEvent::Kind::Up: m_viewer->pointerUp(p, nowMs); break;
			case WindowEvent::Kind::Move: m_viewer->pointerMove(p, nowMs); break;
			case WindowEvent::Kind::Leave: m_viewer->pointerMove({-1.0e4, -1.0e4}, nowMs); break;  // nothing is under it any more
			case WindowEvent::Kind::Cancel: m_viewer->pointerCancel(); break;
			case WindowEvent::Kind::Wheel: m_viewer->scroll(p, e.notches); break;
			case WindowEvent::Kind::OtherDown: m_viewer->otherButton(true); break;
			case WindowEvent::Kind::OtherUp: m_viewer->otherButton(false); break;
			case WindowEvent::Kind::Close: closed = true; break;
		}
		m_refresh.activity(nowMs);
	}
	if (closed) windowClosedByUser();
}

bool ViewerController::ensureTarget() {
	CCSize const win = CCDirector::sharedDirector()->getWinSize();
	ltl::ui::PixelSize const points{(std::max)(1, static_cast<int>(std::lround(win.width))), (std::max)(1, static_cast<int>(std::lround(win.height)))};
	if (m_rt && m_rtPoints == points) return true;  // (a changed window size makes a new target)
	releaseTarget();
	m_whyNoTarget.clear();
	// The target covers exactly the game's window (in points), so that what the game's drawing maps onto it is the whole viewer.
	CCRenderTexture* rt = CCRenderTexture::create(points.w, points.h);
	CCSprite* sprite = rt ? rt->getSprite() : nullptr;
	CCTexture2D* texture = sprite ? sprite->getTexture() : nullptr;
	if (!texture) {
		m_whyNoTarget = "the game did not make the off-screen picture";
		return false;
	}
	CCSize const px = texture->getContentSizeInPixels();
	ltl::ui::PixelSize const pixels{static_cast<int>(std::lround(px.width)), static_cast<int>(std::lround(px.height))};
	if (pixels.empty() || static_cast<long long>(pixels.w) * pixels.h > kMaxTargetPixels) {
		m_whyNoTarget = "the game window is too big for it (" + std::to_string(pixels.w) + " x " + std::to_string(pixels.h) + " pixels)";
		return false;
	}
	int const reduce = ltl::ui::reduceFactor(pixels.w, kMaxShownWidth);
	ltl::ui::PixelSize const shown = ltl::ui::reducedSize(pixels, reduce);
	if (shown.empty()) {
		m_whyNoTarget = "the picture cannot be made smaller";
		return false;
	}
	rt->retain();
	m_rt = rt;
	m_rtPoints = points;
	m_rtPixels = pixels;
	m_shown = shown;
	m_reduce = reduce;
	if (reduce > 1) m_readback.assign(static_cast<std::size_t>(pixels.w) * static_cast<std::size_t>(pixels.h) * 4, 0);
	m_refresh.invalidate();
	return true;
}

void ViewerController::releaseTarget() {
	if (m_rt) {
		m_rt->release();
		m_rt = nullptr;
	}
	m_rtPoints = {};
	m_rtPixels = {};
	m_shown = {};
	m_reduce = 1;
	std::vector<std::uint8_t>().swap(m_readback);
}

void ViewerController::visit() {
	if (!m_win) {
		CCNode::visit();
		return;
	}
	// The window is open: nothing of the viewer is drawn into the game's own window.
	if (m_gone || m_dead || !this->isVisible()) return;
	renderWindowFrame();
}

void ViewerController::renderWindowFrame() noexcept {
	try {
		double const start = steadyNowMs();
		if (!m_refresh.due(start)) return;  // nothing moves, or it is too soon after the last picture
		if (!m_win || !m_win->alive()) return;
		if (!ensureTarget()) {
			windowFault(m_whyNoTarget.empty() ? "the off-screen picture could not be made" : m_whyNoTarget.c_str());
			return;
		}
		std::uint8_t* const out = m_win->pixels(m_shown);
		if (!out) return;
		std::uint8_t* const readTo = m_reduce > 1 ? m_readback.data() : out;
		CCSize const win = CCDirector::sharedDirector()->getWinSize();
		float const scaleX = win.width > 0.f ? static_cast<float>(m_rtPixels.w) / win.width : 0.f;
		float const scaleY = win.height > 0.f ? static_cast<float>(m_rtPixels.h) / win.height : 0.f;

		bool readOk = false;
		{
			TargetPass pass(*m_rt, m_layer, scaleX, scaleY);
			CCNode::visit();  // the viewer: the picture and the controls, into the target
			drainGlErrors();
			glReadPixels(0, 0, m_rtPixels.w, m_rtPixels.h, GL_BGRA, GL_UNSIGNED_BYTE, readTo);  // the target's framebuffer is bound until `pass` ends
			readOk = glGetError() == GL_NO_ERROR;
		}
		if (!readOk) {
			windowFault("reading the picture back from the graphics card failed");
			return;
		}
		if (m_reduce > 1) ltl::ui::reduceBgra(m_readback.data(), m_rtPixels, m_reduce, out);
		m_win->present();
		m_refresh.drawn(start, steadyNowMs() - start);
	} catch (std::exception const& e) {
		windowFault(e.what());
	} catch (...) {
		windowFault("unknown exception");
	}
}

void ViewerController::windowFault(char const* what) noexcept {
	try {
		log::error("[LTL] viewer: separate window: {}", what);
		m_windowFault = true;      // the draw phase only notes it; update() takes the window down
		m_windowBroken = true;
		m_windowFaultText = what;
	} catch (...) {
	}
}

void ViewerController::handleWindowFault() {
	m_windowFault = false;
	bool const backToGame = m_viewer->mode() == ltl::ui::Mode::Window;
	closeWindow();
	if (backToGame) m_viewer->setMode(ltl::ui::Mode::Pip);
	syncWindowButton();
	toast("The separate window stopped: " + m_windowFaultText + ". The viewer is back in the game.", NotificationIcon::Error, 5.f);
}

} // namespace ltl::gd
