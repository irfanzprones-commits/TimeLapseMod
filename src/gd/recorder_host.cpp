#include "gd/recorder_host.hpp"

#include <Geode/Geode.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include "core/rec/clock.hpp"
#include "core/rec/flush_barrier.hpp"
#include "core/rec/messages.hpp"
#include "core/rec/writer_thread.hpp"
#include "core/replay/live.hpp"
#include "core/settings/settings.hpp"
#include "core/store/directory.hpp"
#include "core/store/session_store.hpp"
#include "core/store/uuid.hpp"
#include "gd/gd_model.hpp"
#include "gd/seh.hpp"
#include "gd/settings_host.hpp"
#include "gd/steady_clock.hpp"

using namespace geode::prelude;

namespace ltl::gd {

namespace detail {
ltl::rec::Recorder* g_recorder = nullptr;
} // namespace detail

namespace {

using ltl::rec::LogLevel;

void logTo(LogLevel level, const std::string& message) {
	switch (level) {
		case LogLevel::Info: log::info("[LTL] {}", message); break;
		case LogLevel::Warn: log::warn("[LTL] {}", message); break;
		case LogLevel::Error: log::error("[LTL] {}", message); break;
	}
}

// The storage settings: how often the recording is saved, how many recordings are kept (src/core/settings maps the mod's settings
// onto the policy of the store; the defaults are what the earlier phases were tested with).
ltl::store::SessionStoreConfig storeConfig(const ltl::settings::Settings& s) {
	ltl::store::SessionStoreConfig cfg;
	cfg.platform = "windows";
	cfg.policy = ltl::settings::storagePolicy(s);
	return cfg;
}

// ---- the host ---------------------------------------------------------------------------------------------
struct Host {
	ltl::rec::SystemClock clock;
	GdEditorModel model;
	std::filesystem::path dir;
	std::unique_ptr<ltl::store::StdDirectory> directory;  // the recordings folder; outlives the store and the writer thread
	ltl::store::SystemEntropy entropy;
	std::shared_ptr<ltl::store::SessionStore> store;
	std::unique_ptr<ltl::rec::WriterThread> writer;
	std::unique_ptr<ltl::rec::Recorder> recorder;
	std::atomic<std::uint32_t> generation{0};  // bumped whenever a queued poll() must no longer run
	LevelEditorLayer* sessionLayer = nullptr;
	bool shutDown = false;
	ltl::settings::Settings builtWith;  // the settings the store, the writer and the recorder were made from (a changed one remakes them)

	// What the viewer shows (all on the main thread). Times are steadyNowMs() (gd/steady_clock.hpp).
	double sessionStartMs = 0;          // when this editor session began recording
	double pausedSince = 0;             // when the playtest paused the recording (0 = not paused by it)
	double pausedTotal = 0;             // the sum of the pauses that have ended
	std::uint32_t bookmarks = 0;        // bookmarks added in this editor session
	std::uint64_t openedBefore = 0;     // store->lastOpen().sequence before this session opened its file
	std::string levelName;              // the open level's name when the session began
};

// Intentionally never freed: the writer thread is joined in shutdownRecorder(), and nothing may run
// destructors of mod globals while the game is still tearing itself down.
Host* g_host = nullptr;
bool g_offLogged = false;  // "recording is off in the settings" has been logged for this stretch of editor sessions

void pollIfCurrent(std::uint32_t generation) noexcept {
	Host* h = g_host;
	if (!h || h->shutDown || h->generation.load(std::memory_order_acquire) != generation || !h->recorder) return;
	h->recorder->poll();
}

// The Recorder asks for a poll() about `delayMs` from now. The writer thread owns the timer; when it fires
// it only hands the call to the game's main thread (queueInMainThread is the thread-safe entry point).
void armTimer(std::uint64_t delayMs) {
	Host* h = g_host;
	if (!h || !h->writer || h->shutDown) return;
	const std::uint32_t generation = h->generation.load(std::memory_order_acquire);
	h->writer->setTimer(delayMs, [generation] {
		queueInMainThread([generation] { pollIfCurrent(generation); });
	});
}

bool build(Host& h, const ltl::settings::Settings& s) {
	h.recorder.reset();
	detail::g_recorder = nullptr;
	if (h.writer) h.writer->stop();
	h.writer.reset();
	h.store.reset();
	h.builtWith = s;

	const ltl::store::SessionStoreConfig storeCfg = storeConfig(s);
	const ltl::rec::PipelineConfig pipelineCfg = ltl::settings::pipelineConfig(s);
	ltl::rec::WriterThreadConfig threadCfg;
	threadCfg.onThreadStart = [] { lowerCurrentThreadPriority(); };  // recording yields to the game's own threads
	h.store = std::make_shared<ltl::store::SessionStore>(*h.directory, h.entropy, storeCfg, &logTo);
	h.writer = std::make_unique<ltl::rec::WriterThread>(threadCfg, pipelineCfg, h.store, h.clock, &logTo);
	if (!h.writer->start()) {
		h.writer.reset();
		h.store.reset();
		return false;
	}
	ltl::rec::RecorderConfig cfg = ltl::settings::recorderConfig(s);
	cfg.gdVersion = 2091;
	cfg.modVersion = Mod::get()->getVersion().toVString();
	h.recorder = std::make_unique<ltl::rec::Recorder>(cfg, h.model, *h.writer, h.clock, &armTimer, &logTo);
	return true;
}

// The host, made at the first editor session that is recorded. It has no writer and no recorder yet: onEditorReady() makes them (build())
// when it finds none, and so tries again at the next editor session if the thread could not be started this time.
Host* ensureHost() {
	if (g_host) return g_host->shutDown ? nullptr : g_host;
	auto* h = new Host();
	h->dir = std::filesystem::path(Mod::get()->getSaveDir().native()) / "recordings";
	h->directory = std::make_unique<ltl::store::StdDirectory>(h->dir);
	g_host = h;
	return h;
}

// What the mod cost the editor thread during the session, read off the Recorder's own meters. This line is how
// "no measurable editor slowdown" is checked in the game: the hook figure is the whole cost of a hooked call
// that did not read anything (sampled: every 64th call is timed), the edit figure is one read-and-send of what
// a user action touched (it includes the game's own getSaveString calls), the pass figure is a thorough pass
// (every object read; runs before the editor saves, when the session ends and after a manual resume).
void logSessionSummary(const ltl::rec::RecorderStats& st) {
	const auto us = [](double ns) { return ns / 1000.0; };
	const auto ms = [](double ns) { return ns / 1'000'000.0; };
	log::info("[LTL] recording ended. Editor-thread cost: {} hook calls timed (mean {:.0f} ns, p95 <= {} ns, max {} ns); "
		"{} edit reads (mean {:.1f} us, p95 <= {:.1f} us, max {:.1f} us); {} thorough passes (mean {:.2f} ms, max {:.2f} ms).",
		st.hookCost.count(), st.hookCost.meanNs(), st.hookCost.percentileNs(95), st.hookCost.maxNs(),
		st.flushCost.count(), us(st.flushCost.meanNs()), us(static_cast<double>(st.flushCost.percentileNs(95))), us(static_cast<double>(st.flushCost.maxNs())),
		st.thoroughCost.count(), ms(st.thoroughCost.meanNs()), ms(static_cast<double>(st.thoroughCost.maxNs())));
	log::info("[LTL] recording ended. Counts: {} objects read, {} unchanged (not written), {} sent; the hooks missed {} objects that thorough passes repaired; "
		"{} whole-list membership scans ({} new, {} gone; {} skipped because the object counts agreed); {} messages dropped; {} exceptions caught{}",
		st.objectsRead, st.objectsUnchanged, st.objectsSent, st.thoroughFound, st.membershipScans, st.membershipNew, st.membershipGone,
		st.membershipSkipped, st.droppedMessages, st.exceptions, st.stopped ? "; the recorder STOPPED itself (see the log above)" : "");
}

} // namespace

// ---- hooks' helpers ---------------------------------------------------------------------------------------

// A plain bounded loop over the array's own storage, the way gd_model.cpp reads arrays: CCArrayExt (the Geode
// helper) would retain the array for the length of the loop, which this hook has no reason to do. The handles
// are the same numbers forEachObject() produces (static_cast to GameObject*), so they compare equal in the registry.
void touchedAll(cocos2d::CCArray* gameObjects) noexcept {
	auto* r = detail::g_recorder;
	if (!r || !gameObjects) return;
	try {
		ccArray* data = gameObjects->data;
		if (!data) return;
		const unsigned count = data->num;
		for (unsigned i = 0; i < count; ++i) {
			auto* object = static_cast<GameObject*>(data->arr[i]);
			if (object) r->noteTouched(reinterpret_cast<ltl::rec::Handle>(object));
		}
	} catch (...) {
	}
}

void undoCandidates(bool redo) noexcept {
	Host* h = g_host;
	auto* r = detail::g_recorder;
	if (!h || !r || !r->active()) return;
	try {
		h->model.forEachUndoCandidate(redo, [r](ltl::rec::Handle handle) { r->noteCandidate(handle); });
	} catch (...) {
		// a fault while reading the undo stack: the candidates are only hints; the scans still run
	}
}

// ---- lifecycle --------------------------------------------------------------------------------------------

void onEditorReady(LevelEditorLayer* layer, EditorUI* ui) noexcept {
	try {
		if (!layer || !ui) return;
		const ltl::settings::Settings s = settings();
		Host* const open = g_host;
		const bool recording = open && open->recorder && open->recorder->sessionOpen();
		if (recording && open->sessionLayer == layer) return;  // already recording this editor (the switch does not stop a session that runs)
		// "Record my edits" is off: nothing is recorded and the recordings folder is not touched (the writer thread is not even started
		// while no editor session has been recorded yet).
		if (!s.recordEnabled) {
			if (recording) {
				open->recorder->endSession(ltl::gdtl::SessionEndReason::Unknown, false);  // a session that was never closed
				open->model.detach();
				open->sessionLayer = nullptr;
				open->generation.fetch_add(1, std::memory_order_acq_rel);
			}
			if (!g_offLogged) log::info("[LTL] recording is off in the settings (\"Record my edits\"): this editor session is not recorded");
			g_offLogged = true;
			return;
		}
		g_offLogged = false;
		Host* h = ensureHost();
		if (!h) return;
		if (h->recorder && h->recorder->sessionOpen()) h->recorder->endSession(ltl::gdtl::SessionEndReason::Unknown, false);  // a session that was never closed
		// A failed writer or a recorder that switched itself off stays off until the next editor session, which gets a fresh start; so does
		// one whose settings have changed since it was made (how often it saves, how many recordings are kept, when it pauses itself),
		// and so does a host that has none yet (the first session, or one whose thread could not be started last time).
		if (!h->writer || !h->recorder || !h->writer->healthy() || h->recorder->state() == ltl::rec::Recorder::State::Stopped || !(h->builtWith == s)) {
			if (!build(*h, s)) {
				log::error("[LTL] could not start the recorder thread: this editor session is not recorded");
				return;
			}
		}
		h->generation.fetch_add(1, std::memory_order_acq_rel);
		h->model.attach(layer, ui);
		detail::g_recorder = h->recorder.get();
		h->sessionLayer = layer;
		// The viewer finds this session's file by the store's open counter: remember it before the session opens its file
		// (the writer thread does that after beginSession() has queued the start, so this is always the value from before).
		h->openedBefore = h->store ? h->store->lastOpen().sequence : 0;
		h->bookmarks = 0;
		h->pausedSince = 0;
		h->pausedTotal = 0;
		h->levelName.clear();
		h->sessionStartMs = steadyNowMs();
		if (!h->recorder->beginSession()) {
			h->model.detach();
			h->sessionLayer = nullptr;
			log::warn("[LTL] recording could not start for this editor session");
			return;
		}
		log::info("[LTL] recording started: {} objects", h->recorder->registrySize());
		try {
			h->levelName = h->model.levelInfo().name;  // for the viewer's title; the model guards its own reads
		} catch (...) {
		}
		if (const std::size_t shared = h->model.sharedIdsCleared())
			log::info("[LTL] {} level(s) of the level list carry the same level id as another level: that id is not used for them (the name and the objects are)", shared);
	} catch (const std::exception& e) {
		log::error("[LTL] onEditorReady: {}", e.what());
	} catch (...) {
		log::error("[LTL] onEditorReady: unknown exception");
	}
}

void onEditorClosing(ltl::gdtl::SessionEndReason reason, bool readFinalState, const void* layer) noexcept {
	try {
		Host* h = g_host;
		if (!h || !h->recorder) return;
		if (layer && h->sessionLayer != layer) return;  // not the editor this session belongs to
		const auto state = h->recorder->state();
		if (state == ltl::rec::Recorder::State::NoSession) return;
		h->recorder->endSession(reason, readFinalState);
		h->model.detach();
		h->sessionLayer = nullptr;
		h->generation.fetch_add(1, std::memory_order_acq_rel);
		logSessionSummary(h->recorder->stats());
	} catch (const std::exception& e) {
		log::error("[LTL] onEditorClosing: {}", e.what());
	} catch (...) {
		log::error("[LTL] onEditorClosing: unknown exception");
	}
}

void onBeforeSave() noexcept {
	if (auto* r = detail::g_recorder) r->beforeSave();
}
void onAfterSave() noexcept {
	if (auto* r = detail::g_recorder) r->afterSave();
}
void onPlaytestBegin() noexcept {
	auto* r = detail::g_recorder;
	if (!r) return;
	r->onPlaytestBegin();
	// Only the viewer's session clock reads these: it does not count the time the playtest paused the recording.
	if (Host* h = g_host; h && r->state() == ltl::rec::Recorder::State::Paused && h->pausedSince == 0) h->pausedSince = steadyNowMs();
}
void onPlaytestEnd() noexcept {
	auto* r = detail::g_recorder;
	if (!r) return;
	r->onPlaytestEnd();
	if (Host* h = g_host; h && h->pausedSince != 0 && r->state() != ltl::rec::Recorder::State::Paused) {
		h->pausedTotal += steadyNowMs() - h->pausedSince;
		h->pausedSince = 0;
	}
}

// ---- the viewer's questions ----------------------------------------------------------------------------------

RecorderStatus recorderStatus() noexcept {
	RecorderStatus s;
	try {
		Host* h = g_host;
		if (!h || h->shutDown) return s;
		if (!h->recorder || !h->writer) {
			s.writerHealthy = false;  // the recorder could not be started at all; with no session this reads "not recording"
			return s;
		}
		const auto& rec = *h->recorder;
		s.state = rec.state();
		s.writerHealthy = h->writer->healthy();
		const auto& st = rec.stats();
		s.droppedMessages = st.droppedMessages;
		s.error = st.lastError;
		if (s.error.empty() && !s.writerHealthy && s.state != ltl::rec::Recorder::State::NoSession)
			s.error = "the writer thread stopped (see the Geometry Dash log)";
		s.levelName = h->levelName;
		if (rec.sessionOpen()) {
			const double end = (s.state == ltl::rec::Recorder::State::Paused && h->pausedSince != 0) ? h->pausedSince : steadyNowMs();
			const double ms = end - h->sessionStartMs - h->pausedTotal;
			s.sessionMs = ms > 0.0 ? static_cast<std::uint64_t>(ms) : 0;
		}
	} catch (...) {
	}
	return s;
}

std::uint32_t addBookmark() noexcept {
	try {
		Host* h = g_host;
		if (!h || h->shutDown || !h->recorder || !h->recorder->sessionOpen()) return 0;
		const std::uint32_t n = h->bookmarks + 1;
		h->recorder->bookmark("Bookmark " + std::to_string(n));  // writes what is pending first, then the bookmark
		if (!h->recorder->sessionOpen()) return 0;                // the recorder stopped itself while doing it
		h->bookmarks = n;
		return n;
	} catch (...) {
		return 0;
	}
}

RecordingSource recordingSource(std::shared_ptr<ltl::replay::LiveHub> live) noexcept {
	RecordingSource out;
	try {
		Host* h = g_host;
		const bool sessionOpen = h && !h->shutDown && h->recorder && h->recorder->sessionOpen();
		if (!sessionOpen && !settings().recordEnabled) {
			out.whyNot = "Recording is turned off in the settings (\"Record my edits\"), so this editor session has nothing to show. "
			             "The setting takes effect when the editor is opened.";
			return out;
		}
		if (!h || h->shutDown || !h->recorder || !h->writer || !h->store) {
			out.whyNot = "Recording is off: the recorder could not be started (see the Geometry Dash log).";
			return out;
		}
		if (!sessionOpen) {
			out.whyNot = h->recorder->state() == ltl::rec::Recorder::State::Stopped
				? "The recorder stopped itself in this editor session (see the Geometry Dash log), so there is nothing to show."
				: "This editor session is not being recorded.";
			return out;
		}
		h->recorder->beforeSelectionChange();  // hand the writer what the recorder is still holding back
		out.dir = h->dir;
		out.store = h->store;
		out.openedBefore = h->openedBefore;
		// The hub is its own barrier: the writer flushes the file before it tells the hub that it is attached. A refused attach (the
		// writer gave up) falls back to the plain flush request, whose refusal in turn leaves the file as it is.
		if (live && h->writer->push(ltl::rec::Message{ltl::rec::msg::AttachTap{live}}, false)) out.live = std::move(live);
		else out.barrier = ltl::rec::requestFlush(*h->writer);
	} catch (...) {
		out.whyNot = "The recording could not be reached (an error was caught; see the Geometry Dash log).";
	}
	return out;
}

void detachLiveTap(const ltl::rec::ILiveTap* tap) noexcept {
	try {
		Host* h = g_host;
		if (!h || h->shutDown || !h->writer || !tap) return;
		h->writer->push(ltl::rec::Message{ltl::rec::msg::DetachTap{tap}}, false);  // refused: the writer is gone and has no tap left either
	} catch (...) {
	}
}

void shutdownRecorder() noexcept {
	try {
		Host* h = g_host;
		if (!h || h->shutDown) return;
		h->shutDown = true;
		detail::g_recorder = nullptr;  // hooks stop talking to the recorder first
		h->generation.fetch_add(1, std::memory_order_acq_rel);
		if (h->recorder && h->recorder->sessionOpen()) h->recorder->endSession(ltl::gdtl::SessionEndReason::GameClosed, false);
		h->model.detach();
		if (h->writer) h->writer->stop();  // drains, ends an open session, closes the file, joins the thread
		log::info("[LTL] recorder shut down");
	} catch (...) {
	}
}

} // namespace ltl::gd
