// Editor lifecycle: when a recording session starts and ends, the editor's own save, the playtest.
// (The Phase 0 logging stays: it is how the scene lifetime and the three exit paths were cross-checked.)
//
// Every body goes through ltl::gd::guarded(), the original function is always called, and nothing here
// reads or changes level data: the Recorder (src/core/rec) is the only thing that reads objects.
#include <Geode/Geode.hpp>
#include <Geode/modify/EditorPauseLayer.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>

#include <chrono>

#include "gd/guard.hpp"
#include "gd/recorder_host.hpp"
#include "gd/replay_proto.hpp"
#include "gd/selftest_p5.hpp"
#include "gd/viewer_controller.hpp"

using namespace geode::prelude;
using ltl::gdtl::SessionEndReason;

namespace {

using Clock = std::chrono::steady_clock;
Clock::time_point const g_t0 = Clock::now();
double nowMs() { return std::chrono::duration<double, std::milli>(Clock::now() - g_t0).count(); }
int g_sessionSeq = 0;

// Catch-all lifetime marker (a plain CCNode, not a hook), a child of the editor layer. It logs when the
// editor scene starts running and when it is torn down. In Phase 2 it also starts the recording session
// (the scene is running: the level is loaded and the editor UI exists) and ends it if no exit hook did.
class EditorSentinel : public CCNode {
public:
	int m_seq = 0;
	int m_viewerTries = 0;
	bool m_noUI = false;
	LevelEditorLayer* m_layer = nullptr;  // compared and handed to the host, never dereferenced after the layer is gone

	static EditorSentinel* create(int seq, bool noUI, LevelEditorLayer* layer) {
		auto ret = new EditorSentinel();
		if (ret->init()) {
			ret->m_seq = seq;
			ret->m_noUI = noUI;
			ret->m_layer = layer;
			ret->autorelease();
			return ret;
		}
		delete ret;
		return nullptr;
	}

	void onEnter() override {
		CCNode::onEnter();
		ltl::gd::guarded("Sentinel::onEnter", [&] {
			log::info("[LTL] editor ENTER (scene running) seq={} noUI={} t={:.1f}ms", m_seq, m_noUI, nowMs());
			if (!m_noUI && m_layer && m_layer->m_editorUI) ltl::gd::onEditorReady(m_layer, m_layer->m_editorUI);
			// Adding children to the scene during onEnter traversal is unsafe, so defer.
			// The viewer (Phase 6): a closed viewer is an invisible node with no scheduled update; it opens on its hotkey.
			if (!m_noUI) this->scheduleOnce(schedule_selector(EditorSentinel::startViewerDeferred), 0.1f);
			if (!m_noUI && Mod::get()->getSettingValue<bool>("p0-benchmark")) {
				this->scheduleOnce(schedule_selector(EditorSentinel::startBenchmarkDeferred), 2.0f);
			}
			// Phase 5 development switch: the replay layer's self-test (a sibling overlay of the editor; it touches no level data).
			if (!m_noUI && Mod::get()->getSettingValue<bool>("p5-selftest")) {
				this->scheduleOnce(schedule_selector(EditorSentinel::startSelfTestDeferred), 2.5f);
			}
		});
	}

	// The scene may still be in a transition when this first runs (it is not "running" yet): try again a few times.
	void startViewerDeferred(float) {
		ltl::gd::guarded("Sentinel::startViewer", [&] {
			if (ltl::gd::ViewerController::ensure(this)) return;
			if (++m_viewerTries <= 40) this->scheduleOnce(schedule_selector(EditorSentinel::startViewerDeferred), 0.25f);
			else log::warn("[LTL] viewer: the editor's scene never started running; no viewer for this editor");
		});
	}

	void startBenchmarkDeferred(float) { ltl::gd::startBenchmark(); }
	void startSelfTestDeferred(float) { ltl::gd::startReplaySelfTest(); }

	void onExit() override {
		ltl::gd::guarded("Sentinel::onExit", [&] {
			log::info("[LTL] editor EXIT  (scene torn down) seq={} noUI={} t={:.1f}ms", m_seq, m_noUI, nowMs());
			// The editor is going away without an exit hook having ended the session (some other exit path):
			// close it without reading anything - the objects may already be half torn down.
			if (!m_noUI) ltl::gd::onEditorClosing(SessionEndReason::Unknown, false, m_layer);
		});
		CCNode::onExit();
	}
};

} // namespace

// Verified: LevelEditorLayer::init(GJGameLevel*, bool) -> bool, Windows 0x3ed8e0, and the functions below
// (see tools/verify_hooks.py and docs/hook_table.md).
class $modify(LTLevelEditorLayer, LevelEditorLayer) {
	bool init(GJGameLevel* level, bool noUI) {
		if (!LevelEditorLayer::init(level, noUI)) return false;  // original first: never change its behaviour
		ltl::gd::guarded("LevelEditorLayer::init", [&] {
			int seq = ++g_sessionSeq;
			log::info("[LTL] LevelEditorLayer::init done seq={} noUI={} layer={} t={:.1f}ms",
				seq, noUI, static_cast<void*>(this), nowMs());
			if (auto sentinel = EditorSentinel::create(seq, noUI, this)) {
				sentinel->setID("sentinel"_spr);
				this->addChild(sentinel);
			}
		});
		return true;
	}

	// The editor's own save: every object is read first (the log is exact at save points), a keyframe follows.
	// What the returned bool means is not documented in the bindings, so the keyframe does not depend on it.
	bool saveLevel() {
		ltl::gd::onBeforeSave();
		bool result = LevelEditorLayer::saveLevel();
		ltl::gd::onAfterSave();
		return result;
	}

	// While a level is played the game moves objects around: recording pauses and reads nothing.
	void onPlaytest() {
		ltl::gd::onPlaytestBegin();
		LevelEditorLayer::onPlaytest();
	}

	// The editor is restored by the original first; recording resumes afterwards.
	void onStopPlaytest() {
		LevelEditorLayer::onStopPlaytest();
		ltl::gd::onPlaytestEnd();
	}
};

// Verified: EditorPauseLayer::onSaveAndExit / onExitNoSave / onExitEditor (CCObject*), Windows
// 0x182b30 / 0x182c80 / 0x182b90. The session ends BEFORE the original because the original replaces the
// scene. onExitEditor does NOT end it: the "Exit" button may only open a confirmation that can be cancelled;
// if it does leave the editor, the sentinel's onExit ends the session.
class $modify(LTEditorPauseLayer, EditorPauseLayer) {
#ifdef GEODE_IS_MOBILE
	// Phones have no Alt+T: a button in the editor's pause menu opens the viewer.
	bool init(LevelEditorLayer* layer) {
		if (!EditorPauseLayer::init(layer)) return false;
		ltl::gd::guarded("EditorPauseLayer::init", [&] {
			auto* sprite = ButtonSprite::create("Timelapse");
			sprite->setScale(0.6f);
			auto* button = CCMenuItemSpriteExtra::create(sprite, this, menu_selector(LTEditorPauseLayer::onTimelapse));
			button->setID("timelapse-button"_spr);
			auto* menu = CCMenu::create();
			menu->setID("timelapse-menu"_spr);
			auto const size = CCDirector::sharedDirector()->getWinSize();
			menu->setPosition({size.width / 2.f, size.height - 22.f});
			menu->addChild(button);
			this->addChild(menu, 10);
		});
		return true;
	}
	void onTimelapse(CCObject*) {
		ltl::gd::guarded("onTimelapse", [&] {
			if (auto* viewer = ltl::gd::ViewerController::current()) viewer->action(ltl::ui::Action::TogglePanel);
		});
	}
#endif
	void onSaveAndExit(CCObject* sender) {
		ltl::gd::guarded("onSaveAndExit", [&] {
			log::info("[LTL] editor CLOSE requested: onSaveAndExit t={:.1f}ms", nowMs());
			ltl::gd::onEditorClosing(SessionEndReason::SavedAndExited, true, m_editorLayer);
		});
		EditorPauseLayer::onSaveAndExit(sender);
	}
	void onExitNoSave(CCObject* sender) {
		ltl::gd::guarded("onExitNoSave", [&] {
			log::info("[LTL] editor CLOSE requested: onExitNoSave t={:.1f}ms", nowMs());
			ltl::gd::onEditorClosing(SessionEndReason::ExitedWithoutSaving, true, m_editorLayer);
		});
		EditorPauseLayer::onExitNoSave(sender);
	}
	void onExitEditor(CCObject* sender) {
		ltl::gd::guarded("onExitEditor", [&] { log::info("[LTL] editor CLOSE requested: onExitEditor t={:.1f}ms", nowMs()); });
		EditorPauseLayer::onExitEditor(sender);
	}
};
