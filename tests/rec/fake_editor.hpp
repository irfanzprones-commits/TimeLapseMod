// TEST SCAFFOLDING: a fake Geometry Dash editor for the recorder tests.
//
// It is not a model of GD's rules; it is a model of the habits of the game that can hurt the recorder:
//   * objects live at "addresses" that are handed out again after an object is freed (the allocator
//     does this) and every object carries an identity stamp (GameObject::m_uniqueID);
//   * a handle that is read after the object was freed is counted (deadReads) - the real game would
//     read freed memory there, so the tests require 0;
//   * the same user action reaches the recorder through the same nested hook scopes the GD glue opens
//     (src/gd/hooks_editor.cpp), with the same noteTouched / noteDeleting / noteCandidate calls;
//   * undo and redo are real (they change objects) and can run through "hooked internals" or
//     "silent internals" (the game changes objects without calling any hook), because which one GD does
//     is something only a run in the game can show;
//   * "silent" actions change the editor without ANY hook, to exercise the diff / thorough-pass fallback.
#pragma once
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include "core/gdtl/state.hpp"
#include "core/gdtl/writer.hpp"
#include "core/rec/clock.hpp"
#include "core/rec/editor_model.hpp"
#include "core/rec/pipeline.hpp"
#include "core/rec/recorder.hpp"
#include "core/rec/save_string.hpp"
#include "core/rec/writer_thread.hpp"
#include "file_util.hpp"
#include "harness.hpp"
#include "rng.hpp"

namespace fake {

using namespace ltl;
using namespace ltl::gdtl;
using ltl::rec::Handle;
using ltl::rec::Hook;

struct Obj {
	std::uint64_t identity = 0;
	std::uint64_t lid = 0;  // logical id: survives delete + undo, so undo history can refer to "the same object"
	ObjectRecord rec;       // the object's state (rid unused)
};

struct Op {
	enum class K { Set, Remove, Add } k = K::Set;
	std::uint64_t lid = 0;
	ObjectRecord rec;
};
using OpList = std::vector<Op>;

inline ObjectRecord makeObject(std::uint32_t key, float x, float y) {
	ObjectRecord r;
	r.key = key;
	r.x = x;
	r.y = y;
	return r;
}

class FakeEditor final : public rec::IEditorModel {
public:
	rec::Recorder* R = nullptr;      // the recorder the "hooks" talk to (null: no hook fires)
	rec::ManualClock* clock = nullptr;

	// ---- the game ----
	std::vector<Handle> order;       // like LevelEditorLayer::m_objects
	std::unordered_map<Handle, Obj> objs;
	std::vector<Handle> selection;
	std::map<std::string, std::string> settings;
	std::vector<OpList> undoStack, redoStack;

	// ---- habits and detectors ----
	std::vector<std::size_t> freeSlots;
	std::size_t nextSlot = 0;
	std::uint64_t nextIdentity = 1000, nextLid = 1;
	std::uint64_t deadReads = 0;          // readObject / identityOf on a handle that is not live
	std::uint64_t readsWhileLocked = 0;   // reads during a playtest (the recorder must not read then)
	std::uint64_t readsWhilePaused = 0;
	std::uint64_t reads = 0;
	std::uint64_t objectCountCalls = 0;   // O(1) count checks the recorder made (it must not walk the list to count)
	LevelInfo level{"Test Level", "", ""};      // what levelInfo() says (Phase 3: the level's identity)
	std::vector<LevelInfo> others;              // what otherLevels() says
	bool locked = false;
	bool throwOnRead = false;             // fault injection
	bool failSettingsRead = false;

	// ---- the host timer the recorder arms ----
	bool timerArmed = false;
	std::uint64_t timerAt = 0;
	std::uint64_t timerArms = 0;

	// ---------------------------------------------------------------------------------------------
	// IEditorModel
	// ---------------------------------------------------------------------------------------------
	void forEachObject(FunctionRef<void(Handle, std::uint64_t)> f) override {
		for (std::size_t i = 0; i < order.size(); ++i) f(order[i], objs.at(order[i]).identity);
	}
	void forEachSelected(FunctionRef<void(Handle, std::uint64_t)> f) override {
		for (std::size_t i = 0; i < selection.size(); ++i) f(selection[i], objs.at(selection[i]).identity);
	}
	std::size_t objectCount() override { ++objectCountCalls; return order.size(); }
	std::size_t selectedCount() override { return selection.size(); }
	std::uint64_t identityOf(Handle h) override {
		auto it = objs.find(h);
		if (it == objs.end()) { ++deadReads; return 0; }
		return it->second.identity;
	}
	bool readObject(Handle h, std::string& out) override {
		if (throwOnRead) throw std::runtime_error("injected read failure");
		auto it = objs.find(h);
		if (it == objs.end()) { ++deadReads; return false; }
		++reads;
		if (locked) ++readsWhileLocked;
		if (R && R->state() == rec::Recorder::State::Paused) ++readsWhilePaused;
		out = rec::formatObjectString(it->second.rec);
		return true;
	}
	LevelInfo levelInfo() override { return level; }
	std::vector<LevelInfo> otherLevels() override { return others; }
	bool readSettings(std::string& out) override {
		if (failSettingsRead) return false;
		std::vector<SettingEntry> v;
		for (auto& [k, val] : settings) v.push_back(SettingEntry{k, val, false});
		out = rec::formatSettingsString(v);
		return true;
	}

	// ---------------------------------------------------------------------------------------------
	// raw game internals: no hooks
	// ---------------------------------------------------------------------------------------------
	Handle spawn(const ObjectRecord& r, std::uint64_t lid = 0) {
		std::size_t slot;
		if (freeSlots.empty()) {
			slot = nextSlot++;
		} else {
			slot = freeSlots.back();  // the most recently freed address is reused first, like a free list
			freeSlots.pop_back();
		}
		const Handle h = 0x100000 + slot * 0x40;
		Obj o;
		o.identity = nextIdentity++;
		o.lid = lid != 0 ? lid : nextLid++;
		o.rec = r;
		o.rec.rid = 0;
		objs[h] = std::move(o);
		order.push_back(h);
		return h;
	}
	void kill(Handle h) {
		auto it = objs.find(h);
		if (it == objs.end()) throw std::logic_error("fake editor: kill of a dead handle");
		order.erase(std::remove(order.begin(), order.end(), h), order.end());
		selection.erase(std::remove(selection.begin(), selection.end(), h), selection.end());
		freeSlots.push_back((h - 0x100000) / 0x40);
		objs.erase(it);
	}
	Handle handleOfLid(std::uint64_t lid) const {
		for (Handle h : order)
			if (objs.at(h).lid == lid) return h;
		return 0;
	}
	ObjectRecord& state(Handle h) { return objs.at(h).rec; }
	std::uint64_t lidOf(Handle h) const { return objs.at(h).lid; }

	// ---------------------------------------------------------------------------------------------
	// time and the host timer
	// ---------------------------------------------------------------------------------------------
	rec::Recorder::ArmTimerFn armFn() {
		return [this](std::uint64_t delayMs) {
			timerArmed = true;
			timerAt = clock->steadyMs() + delayMs;
			++timerArms;
		};
	}
	// Moves time forward, firing the host timer exactly when it is due.
	void advance(std::uint64_t ms) {
		std::uint64_t remaining = ms;
		while (remaining > 0) {
			std::uint64_t step = remaining;
			if (timerArmed) {
				const std::uint64_t now = clock->steadyMs();
				const std::uint64_t until = timerAt > now ? timerAt - now : 0;
				step = std::min(step, std::max<std::uint64_t>(until, 1));
			}
			if (untilOther) step = std::min(step, std::max<std::uint64_t>(untilOther(), 1));
			clock->advance(step);
			remaining -= step;
			if (timerArmed && clock->steadyMs() >= timerAt) {
				timerArmed = false;
				if (R) R->poll();
			}
			if (afterStep) afterStep();
		}
	}
	// Optional: another party with deadlines of its own, such as the writer thread's autosave. untilOther() = ms until
	// its next deadline (UINT64_MAX = none); afterStep() runs after every step of time.
	std::function<std::uint64_t()> untilOther;
	std::function<void()> afterStep;

	// ---------------------------------------------------------------------------------------------
	// the hook layer: exactly what the glue does around each game function
	// ---------------------------------------------------------------------------------------------
	rec::Recorder::Scope scope(Hook h) { return R ? R->scope(h) : rec::Recorder::Scope{}; }
	void touched(Handle h) { if (R) R->noteTouched(h); }

	Handle apiCreate(const ObjectRecord& r, std::uint64_t lid = 0) {  // LevelEditorLayer::createObject
		auto s = scope(Hook::LayerCreateObject);
		const Handle h = spawn(r, lid);
		touched(h);
		return h;
	}
	void apiRemove(Handle h) {  // LevelEditorLayer::removeObject
		auto s = scope(Hook::LayerRemoveObject);
		if (R) R->noteDeleting(h);  // BEFORE the game frees it
		kill(h);
	}
	void selectionAboutToChange() { if (R) R->beforeSelectionChange(); }

	// ---------------------------------------------------------------------------------------------
	// user actions
	// ---------------------------------------------------------------------------------------------
	void pushUndo(OpList ops) {
		undoStack.push_back(std::move(ops));
		redoStack.clear();
	}

	// Clicking a block into the level: UI path -> LevelEditorLayer::createObject (+ one "extra" object some blocks add).
	Handle placeOne(const ObjectRecord& r, bool withExtra = false) {
		Handle h;
		OpList undo;
		{
			auto s1 = scope(Hook::UiOnCreateObject);
			auto s2 = scope(Hook::UiCreateObject);
			h = apiCreate(r);
			undo.push_back(Op{Op::K::Remove, lidOf(h), {}});
			if (withExtra) {
				ObjectRecord e = r;
				e.key += 1;
				e.x += 7.5f;
				const Handle he = apiCreate(e);
				undo.push_back(Op{Op::K::Remove, lidOf(he), {}});
			}
		}
		pushUndo(std::move(undo));
		return h;
	}

	// Pasting: createObjectsFromString makes the objects, the editor then moves them to the paste position,
	// all inside the paste scopes; the pasted objects end up selected.
	std::vector<Handle> paste(const std::vector<ObjectRecord>& recs, float dx, float dy, bool duplicate = false) {
		std::vector<Handle> made;
		OpList undo;
		{
			auto s1 = duplicate ? scope(Hook::UiOnDuplicate) : scope(Hook::UiOnPaste);
			auto s2 = duplicate ? rec::Recorder::Scope{} : scope(Hook::UiDoPasteObjects);
			auto s3 = scope(Hook::UiPasteObjects);
			{
				auto s4 = scope(Hook::LayerCreateFromString);
				for (const ObjectRecord& r : recs) {
					const Handle h = spawn(r);
					touched(h);
					made.push_back(h);
				}
			}
			for (Handle h : made) {  // positioned after creation
				state(h).x += dx;
				state(h).y += dy;
				undo.push_back(Op{Op::K::Remove, lidOf(h), {}});
			}
			selectionAboutToChange();
			selection = made;
		}
		pushUndo(std::move(undo));
		return made;
	}

	void select(std::vector<Handle> hs) {
		selectionAboutToChange();  // EditorUI::selectObject(s): Boundary hook
		selection = std::move(hs);
	}
	void deselectAll() {
		selectionAboutToChange();
		selection.clear();
	}

	void deleteSelected() {
		const std::vector<Handle> victims = selection;
		OpList undo;
		{
			auto s = scope(Hook::UiOnDeleteSelected);
			for (Handle h : victims) {
				undo.push_back(Op{Op::K::Add, lidOf(h), objs.at(h).rec});
				apiRemove(h);
			}
		}
		if (!undo.empty()) pushUndo(std::move(undo));
	}

	// A mouse drag: EditorUI::moveObject for every selected object, every frame, then quiet.
	void drag(float dx, float dy, int frames = 12, std::uint64_t frameMs = 16, bool settle = true) {
		const std::vector<Handle> sel = selection;
		OpList undo;
		for (Handle h : sel) undo.push_back(Op{Op::K::Set, lidOf(h), objs.at(h).rec});
		for (int f = 0; f < frames; ++f) {
			for (Handle h : sel) {
				auto s = scope(Hook::UiMoveObject);
				state(h).x += dx / static_cast<float>(frames);
				state(h).y += dy / static_cast<float>(frames);
			}
			advance(frameMs);
		}
		if (!undo.empty()) pushUndo(std::move(undo));
		if (settle) advance(400);
	}
	void rotateGesture(float degrees, int frames = 6, bool settle = true) {
		const std::vector<Handle> sel = selection;
		OpList undo;
		for (Handle h : sel) undo.push_back(Op{Op::K::Set, lidOf(h), objs.at(h).rec});
		for (int f = 0; f < frames; ++f) {
			auto s = scope(Hook::UiRotateObjects);
			for (Handle h : sel) state(h).rotation += degrees / static_cast<float>(frames);
			advance(16);
		}
		if (!undo.empty()) pushUndo(std::move(undo));
		if (settle) advance(400);
	}
	void scaleGesture(float factor, int frames = 5, bool settle = true) {
		const std::vector<Handle> sel = selection;
		OpList undo;
		for (Handle h : sel) undo.push_back(Op{Op::K::Set, lidOf(h), objs.at(h).rec});
		for (int f = 0; f < frames; ++f) {
			auto s = scope(Hook::UiScaleObjects);
			for (Handle h : sel) {
				state(h).scaleX *= factor;
				state(h).scaleY *= factor;
			}
			advance(16);
		}
		if (!undo.empty()) pushUndo(std::move(undo));
		if (settle) advance(400);
	}
	void flip(bool horizontal) {  // a button: Flush scope
		const std::vector<Handle> sel = selection;
		OpList undo;
		for (Handle h : sel) undo.push_back(Op{Op::K::Set, lidOf(h), objs.at(h).rec});
		{
			auto s = scope(horizontal ? Hook::UiFlipObjectsX : Hook::UiFlipObjectsY);
			for (Handle h : sel) {
				ObjectRecord& r = state(h);
				r.flags ^= horizontal ? obj_flag::kFlipX : obj_flag::kFlipY;
				if (horizontal) r.x = -r.x; else r.y = -r.y;
			}
		}
		if (!undo.empty()) pushUndo(std::move(undo));
	}
	void alignY() {
		const std::vector<Handle> sel = selection;
		if (sel.empty()) return;
		OpList undo;
		for (Handle h : sel) undo.push_back(Op{Op::K::Set, lidOf(h), objs.at(h).rec});
		{
			auto s = scope(Hook::UiAlignObjects);
			const float y = state(sel.front()).y;
			for (Handle h : sel) state(h).y = y;
		}
		pushUndo(std::move(undo));
	}
	// "Edit group" style popup: the opener is hooked, the edits afterwards are not.
	void openPopup(Hook opener = Hook::UiEditGroup) { auto s = scope(opener); }
	void popupSetGroups(const std::vector<std::int64_t>& groups, std::uint64_t thenWaitMs = 1500) {
		OpList undo;
		for (Handle h : selection) {
			undo.push_back(Op{Op::K::Set, lidOf(h), objs.at(h).rec});
			setProp(state(h), 57, groups);
		}
		if (!undo.empty()) pushUndo(std::move(undo));
		advance(thenWaitMs);
	}
	void popupSetZ(int z, std::uint64_t thenWaitMs = 1500) {
		OpList undo;
		for (Handle h : selection) {
			undo.push_back(Op{Op::K::Set, lidOf(h), objs.at(h).rec});
			state(h).zOrder = z;
		}
		if (!undo.empty()) pushUndo(std::move(undo));
		advance(thenWaitMs);
	}
	void pasteColor(std::uint32_t channel) {  // a button: Flush scope
		OpList undo;
		{
			auto s = scope(Hook::UiPasteColor);
			for (Handle h : selection) {
				undo.push_back(Op{Op::K::Set, lidOf(h), objs.at(h).rec});
				state(h).colorBase = channel;
			}
		}
		if (!undo.empty()) pushUndo(std::move(undo));
	}
	void changeSetting(const std::string& key, const std::string& value) {
		settings[key] = value;
		auto s = scope(Hook::LayerLevelSettingsUpdated);
	}

	static void setProp(ObjectRecord& r, std::uint32_t key, PropValue v) {
		auto it = std::lower_bound(r.props.begin(), r.props.end(), key, [](const Prop& p, std::uint32_t k) { return p.key < k; });
		if (it != r.props.end() && it->key == key) it->value = std::move(v);
		else r.props.insert(it, Prop{key, std::move(v)});
	}

	// ---- undo / redo through the real history ----
	void undo(bool hookedInternals) { history(undoStack, redoStack, Hook::UiUndo, Hook::LayerUndo, hookedInternals); }
	void redo(bool hookedInternals) { history(redoStack, undoStack, Hook::UiRedo, Hook::LayerRedo, hookedInternals); }

	void save() {
		if (R) R->beforeSave();
		if (R) R->afterSave();
	}

	// The game moves objects while a level is played and puts them back when the playtest stops.
	void playtest(std::uint64_t ms) {
		if (R) R->onPlaytestBegin();
		locked = true;
		std::vector<std::pair<Handle, ObjectRecord>> saved;
		for (Handle h : order) saved.emplace_back(h, objs.at(h).rec);
		for (Handle h : order) state(h).x += 12345.0f;
		advance(ms);
		for (auto& [h, r] : saved) state(h) = r;
		locked = false;
		if (R) R->onPlaytestEnd();
	}

	// ---------------------------------------------------------------------------------------------
	// silent actions: the editor changes with no hook at all
	// ---------------------------------------------------------------------------------------------
	void silentMove(Handle h, float dx, float dy) { state(h).x += dx; state(h).y += dy; }
	void silentSet(Handle h, const ObjectRecord& r) { state(h) = r; state(h).rid = 0; }
	void silentDelete(Handle h) { kill(h); }
	Handle silentCreate(const ObjectRecord& r) { return spawn(r); }
	void silentSetting(const std::string& key, const std::string& value) { settings[key] = value; }

	// ---------------------------------------------------------------------------------------------
	// expected state
	// ---------------------------------------------------------------------------------------------
	// Every object as its canonical save string, sorted: the editor's "final object list" without ids.
	std::vector<std::string> canonicalObjects() const {
		std::vector<std::string> v;
		for (Handle h : order) {
			ObjectRecord r = objs.at(h).rec;
			r.rid = 0;
			auto parsed = rec::parseObjectString(rec::formatObjectString(r));
			v.push_back(rec::formatObjectString(*parsed));
		}
		std::sort(v.begin(), v.end());
		return v;
	}

private:
	void history(std::vector<OpList>& from, std::vector<OpList>& to, Hook uiHook, Hook layerHook, bool hooked) {
		auto s1 = scope(uiHook);  // EditorUI::undoLastAction / redoLastAction
		if (from.empty()) return;
		OpList ops = std::move(from.back());
		from.pop_back();
		if (R) {  // LevelEditorLayer::undoLastAction collects what the entry refers to before running it
			for (const Op& op : ops)
				if (const Handle h = handleOfLid(op.lid)) R->noteCandidate(h);
		}
		OpList inverse;
		{
			auto s2 = scope(layerHook);
			for (const Op& op : ops) {
				const Handle h = handleOfLid(op.lid);
				switch (op.k) {
					case Op::K::Set:
						if (h == 0) break;
						inverse.push_back(Op{Op::K::Set, op.lid, objs.at(h).rec});
						state(h) = op.rec;
						state(h).rid = 0;
						break;
					case Op::K::Remove:
						if (h == 0) break;
						inverse.push_back(Op{Op::K::Add, op.lid, objs.at(h).rec});
						if (hooked) apiRemove(h); else kill(h);
						break;
					case Op::K::Add:
						inverse.push_back(Op{Op::K::Remove, op.lid, {}});
						if (hooked) apiCreate(op.rec, op.lid); else spawn(op.rec, op.lid);
						break;
				}
			}
		}
		std::reverse(inverse.begin(), inverse.end());
		to.push_back(std::move(inverse));
	}
};

// ---------------------------------------------------------------------------------------------
// the rig: fake editor + recorder + pipeline + in-memory file, driven synchronously
// ---------------------------------------------------------------------------------------------

// Hands messages to the pipeline on the calling thread (deterministic). Can refuse droppable messages
// (overload) or report itself unhealthy.
class DirectSink final : public rec::IMessageSink {
public:
	rec::Pipeline* pipeline = nullptr;
	int refuseDroppable = 0;
	bool unhealthy = false;
	std::uint64_t pushed = 0, refused = 0;
	std::vector<std::size_t> typeCounts = std::vector<std::size_t>(8, 0);

	bool push(rec::Message&& m, bool droppable) override {
		if (unhealthy) return false;
		if (droppable && refuseDroppable > 0) {
			--refuseDroppable;
			++refused;
			return false;
		}
		++pushed;
		++typeCounts[m.index()];
		pipeline->process(std::move(m));
		return true;
	}
	bool healthy() const override { return !unhealthy && !(pipeline && pipeline->failed()); }
};

struct Rig {
	rec::ManualClock clock;
	std::shared_ptr<MemoryFileState> file = std::make_shared<MemoryFileState>();
	DirectSink sink;
	std::unique_ptr<rec::Pipeline> pipeline;
	FakeEditor ed;
	std::unique_ptr<rec::Recorder> recorder;
	std::vector<std::string> logLines;

	explicit Rig(rec::PipelineConfig pc = {}, rec::RecorderConfig rc = {}) {
		auto st = file;
		pipeline = std::make_unique<rec::Pipeline>(
			pc,
			[st](const ltl::rec::SessionParams&) -> Result<std::unique_ptr<Writer>> {
				WriterOptions wo;
				wo.maxEventsPerChunk = 64;  // small chunks so tests cross chunk boundaries
				return Writer::create(std::make_unique<MemoryFile>(st), fu::testHeader(), wo);
			},
			clock, [this](rec::LogLevel, const std::string& s) { logLines.push_back(s); });
		sink.pipeline = pipeline.get();
		ed.clock = &clock;
		recorder = std::make_unique<rec::Recorder>(rc, ed, sink, clock, ed.armFn(), [this](rec::LogLevel, const std::string& s) { logLines.push_back(s); });
		ed.R = recorder.get();
	}

	void fill(int n, std::uint64_t seed = 7) {
		Rng r(seed);
		for (int i = 0; i < n; ++i)
			ed.spawn(makeObject(static_cast<std::uint32_t>(1 + r.below(30)), 15.0f + 30.0f * static_cast<float>(r.below(500)), 15.0f + 30.0f * static_cast<float>(r.below(40))));
		ed.settings["kA2"] = "1";
		ed.settings["kS38"] = "1_40_2_125";
	}
};

// ---------------------------------------------------------------------------------------------
// reading a finished recording back
// ---------------------------------------------------------------------------------------------

struct Replay {
	State finalState;                 // the first keyframe's snapshot + every event after it
	std::vector<Event> events;        // every event of the file
	std::vector<Keyframe> keyframes;
	std::uint64_t firstKeyframeSeq = 0;
	bool ok = false;
};

inline Replay replayFile(const std::shared_ptr<MemoryFileState>& file) {
	Replay out;
	MemoryFile mf(file);
	auto r = Reader::open(mf);
	REQUIRE_OK(r);
	CHECK_OK(r->verify());
	out.events = fu::allEvents(*r);
	for (std::uint32_t chunk : r->keyframeChunks()) {
		auto kf = r->readKeyframe(chunk);
		REQUIRE_OK(kf);
		out.keyframes.push_back(*kf);
	}
	REQUIRE(!out.keyframes.empty());
	out.firstKeyframeSeq = out.keyframes.front().eventSeq;
	out.finalState = State::fromSnapshot(out.keyframes.front().snapshot);
	for (std::size_t i = static_cast<std::size_t>(out.firstKeyframeSeq); i < out.events.size(); ++i) out.finalState.apply(out.events[i]);
	out.ok = true;
	return out;
}

inline std::vector<std::string> canonicalObjects(const State& st) {
	std::vector<std::string> v;
	for (const auto& [rid, rec] : st.objects) {
		ObjectRecord r = rec;
		r.rid = 0;
		v.push_back(rec::formatObjectString(r));
	}
	std::sort(v.begin(), v.end());
	return v;
}

// Checks the Phase 2 "done when": the recording replays to exactly the editor's final object list (and
// level header), and that every keyframe + the events after it gives the same state (seek exactness).
// Returns the replay for further checks. Call after recorder.endSession().
inline Replay checkReplayMatchesEditor(Rig& rig, const char* what = "") {
	Replay rp = replayFile(rig.file);
	if (!rp.ok) return rp;
	const auto expected = rig.ed.canonicalObjects();
	const auto got = canonicalObjects(rp.finalState);
	if (expected != got) {
		std::string msg = std::string("replayed object list differs from the editor's ") + what + ": editor " + std::to_string(expected.size()) +
			" objects, replay " + std::to_string(got.size());
		std::vector<std::string> onlyEditor, onlyReplay;
		std::set_difference(expected.begin(), expected.end(), got.begin(), got.end(), std::back_inserter(onlyEditor));
		std::set_difference(got.begin(), got.end(), expected.begin(), expected.end(), std::back_inserter(onlyReplay));
		if (!onlyEditor.empty()) msg += " | only in editor: " + onlyEditor.front();
		if (!onlyReplay.empty()) msg += " | only in replay: " + onlyReplay.front();
		th::report(__FILE__, __LINE__, msg);
	}
	CHECK(expected == got);
	CHECK(rp.finalState.settings == rig.ed.settings);
	// keyframe seek: starting from ANY keyframe must reach the same final state
	for (const Keyframe& kf : rp.keyframes) {
		State st = State::fromSnapshot(kf.snapshot);
		for (std::size_t i = static_cast<std::size_t>(kf.eventSeq); i < rp.events.size(); ++i) st.apply(rp.events[i]);
		if (canonicalObjects(st) != got || st.settings != rp.finalState.settings) {
			th::report(__FILE__, __LINE__, "keyframe at t=" + std::to_string(kf.t) + " (eventSeq " + std::to_string(kf.eventSeq) + ") does not lead to the same final state");
			break;
		}
	}
	CHECK_EQ(rig.ed.deadReads, 0u);
	return rp;
}

template <class T>
std::size_t countEvents(const std::vector<Event>& events) {
	std::size_t n = 0;
	for (const Event& e : events)
		if (std::holds_alternative<T>(e.payload)) ++n;
	return n;
}

} // namespace fake
