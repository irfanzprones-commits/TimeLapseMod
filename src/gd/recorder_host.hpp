// The mod's one Recorder, the writer thread behind it, and the thin API the hooks use. Main thread only,
// except where a function says otherwise.
//
// Design rule for every function here: a failure in mod code must never reach the game. All of them are
// noexcept, and the hooks call nothing else.
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include "core/gdtl/model.hpp"
#include "core/rec/recorder.hpp"

class LevelEditorLayer;
class EditorUI;
namespace cocos2d { class CCArray; }
namespace ltl::rec { class FlushBarrier; class ILiveTap; }
namespace ltl::replay { class LiveHub; }
namespace ltl::store { class SessionStore; }

namespace ltl::gd {

namespace detail {
// The active recorder, or nullptr before the first editor session / after shutdown. Read by every hook.
extern ltl::rec::Recorder* g_recorder;
} // namespace detail

// ---- what the hooks use ---------------------------------------------------------------------------
// A scope for the hooked game function `h`; an empty scope (does nothing) when nothing is recorded.
inline ltl::rec::Recorder::Scope openScope(ltl::rec::Hook h) noexcept {
	auto* r = detail::g_recorder;
	return r ? r->scope(h) : ltl::rec::Recorder::Scope{};
}
// The selection is about to change (the Hook id is only there so tools/verify_hooks.py can check the call site).
inline void boundary(ltl::rec::Hook) noexcept {
	if (auto* r = detail::g_recorder) r->beforeSelectionChange();
}
// A game object the running action created or touched (argument or result of the hooked function).
inline void touched(const void* gameObject) noexcept {
	auto* r = detail::g_recorder;
	if (r && gameObject) r->noteTouched(reinterpret_cast<ltl::rec::Handle>(gameObject));
}
// The game is about to delete this object: call BEFORE the original function.
inline void deleting(const void* gameObject) noexcept {
	auto* r = detail::g_recorder;
	if (r && gameObject) r->noteDeleting(reinterpret_cast<ltl::rec::Handle>(gameObject));
}
// Every object of an array the hooked function returned (pasted / created objects).
void touchedAll(cocos2d::CCArray* gameObjects) noexcept;
// Before the game runs an undo / redo: remember which objects it may touch.
void undoCandidates(bool redo) noexcept;

// ---- editor lifecycle (editor_lifecycle.cpp) ----------------------------------------------------------
// The editor is up and running: start a recording session for it. Idempotent for the same layer.
void onEditorReady(LevelEditorLayer* layer, EditorUI* ui) noexcept;
// The editor is going away (or was asked to): end the session. readFinalState = false when the editor may
// already be half torn down, so nothing is read. `layer`, when given, must be the editor layer the session
// belongs to; a call about some other editor layer (a stale scene, a layer opened without UI) is ignored.
void onEditorClosing(ltl::gdtl::SessionEndReason reason, bool readFinalState, const void* layer = nullptr) noexcept;
void onBeforeSave() noexcept;
void onAfterSave() noexcept;
void onPlaytestBegin() noexcept;
void onPlaytestEnd() noexcept;

// Game exit ($on_game(Exiting)): ends the session, drains the writer, closes the file, joins the thread.
void shutdownRecorder() noexcept;

// ---- what the viewer asks of the recorder (viewer_controller.cpp) -------------------------------------------
// Main thread only. Nothing here reads the editor: the figures are the Recorder's and the writer's own.

// What the REC indicator shows.
struct RecorderStatus {
	ltl::rec::Recorder::State state = ltl::rec::Recorder::State::NoSession;
	bool writerHealthy = true;         // false once the writer thread latched a failure (or is gone)
	std::uint64_t droppedMessages = 0; // edits the writer queue refused (the recorder caught up with a full pass)
	std::uint64_t sessionMs = 0;       // time recorded in this editor session (a playtest pause does not count)
	std::string error;                 // why recording stopped, when it did
	std::string levelName;             // the open level's name when the session began ("" = unknown)
};
RecorderStatus recorderStatus() noexcept;

// The bookmark button: puts "Bookmark N" (N counts per editor session) into the recording at this moment. Returns N, or 0
// when nothing is being recorded (no session, or the recorder stopped itself).
std::uint32_t addBookmark() noexcept;

// What the viewer needs to open the recording of the editor that is open now. `whyNot` is empty when there is one.
// recordingSource() hands the writer what the recorder still holds and asks it to flush before the file is read:
//  * with a `live` hub: the hub is attached as the writer's live tap (core/rec/live_tap.hpp). The writer flushes the file when it attaches
//    and then tells the hub where things stand (live->status().attached), so the worker thread waits for that before it reads the file,
//    and the hub goes on to be fed everything that is written after. `live` in the result is the hub when the writer took the attach,
//    null when it refused (it has given up) or none was given;
//  * without one: a flush barrier (core/rec/flush_barrier.hpp) the worker waits on. `barrier` is null when the writer refused the
//    request: the file is then what it is.
// `openedBefore` is the store's open counter before this editor session opened its file: the report of the open that belongs to this
// session has a higher `sequence`.
struct RecordingSource {
	std::string whyNot;
	std::filesystem::path dir;
	std::shared_ptr<ltl::store::SessionStore> store;
	std::shared_ptr<ltl::rec::FlushBarrier> barrier;
	std::shared_ptr<ltl::replay::LiveHub> live;
	std::uint64_t openedBefore = 0;
};
RecordingSource recordingSource(std::shared_ptr<ltl::replay::LiveHub> live = nullptr) noexcept;

// Lets go of `tap` (a hub that recordingSource() attached): the writer stops feeding it and tells it that its feed is over. Only that
// tap: when another one was attached since, it stays. Harmless when `tap` is not attached, or the writer is gone.
void detachLiveTap(const ltl::rec::ILiveTap* tap) noexcept;

} // namespace ltl::gd
