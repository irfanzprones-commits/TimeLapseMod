// TEST SCAFFOLDING: the whole recording stack without the game - the fake editor, the recorder, the pipeline, the
// session store and an in-memory recordings folder - driven synchronously on one thread with a manual clock.
// The folder outlives "the game": boot() starts a new game process on the same folder, crash() kills one.
#pragma once
#include <memory>
#include <optional>
#include <vector>
#include "core/store/session_store.hpp"
#include "entropy.hpp"
#include "fake_editor.hpp"
#include "file_util.hpp"
#include "memdir.hpp"
#include "recfile.hpp"

namespace stack {

using namespace ltl;
using fake::FakeEditor;
using gdtl::ObjectRecord;

// Hands messages to the pipeline on the calling thread and remembers when each one was handled and how many
// events the pipeline had appended by then (the crash tests need "what had been appended by time t").
class SpySink final : public rec::IMessageSink {
public:
	rec::Pipeline* pipeline = nullptr;
	const rec::IClock* clock = nullptr;
	bool dead = false;  // the process is gone: nothing gets through any more
	std::vector<std::pair<std::uint64_t, std::uint64_t>> handled;  // {steady ms, events appended so far}

	bool push(rec::Message&& m, bool) override {
		if (dead || !pipeline) return false;
		pipeline->process(std::move(m));
		handled.emplace_back(clock->steadyMs(), pipeline->counters().events);
		return true;
	}
	bool healthy() const override { return !dead && pipeline && !pipeline->failed(); }
	// Events the pipeline had appended by steady time `t` (inclusive).
	std::uint64_t appendedBy(std::uint64_t t) const {
		std::uint64_t n = 0;
		for (const auto& [at, events] : handled) {
			if (at > t) break;
			n = events;
		}
		return n;
	}
};

struct Crash {};  // thrown out of the editor's simulated time when the process "dies"

struct StackRig {
	rec::ManualClock clock;
	mem::MemoryDirectory dir;
	ent::CounterEntropy entropy{11};
	store::SessionStoreConfig scfg;
	rec::RecorderConfig rc;
	rec::PipelineConfig pcBase;
	std::vector<std::string> logLines;

	std::shared_ptr<store::SessionStore> storeObj;
	SpySink sink;
	std::unique_ptr<rec::Pipeline> pipeline;
	std::unique_ptr<FakeEditor> ed;
	std::unique_ptr<rec::Recorder> recorder;
	std::optional<std::uint64_t> crashAtSteadyMs;
	std::uint64_t sessionStartSteady = 0;

	StackRig() { pcBase.writer.maxEventsPerChunk = 64; }

	// A new game process on the same folder: nothing cached, a fresh editor.
	void boot() {
		recorder.reset();
		pipeline.reset();
		ed.reset();
		storeObj.reset();
		const auto log = [this](rec::LogLevel, const std::string& s) { logLines.push_back(s); };
		scfg.writer.maxEventsPerChunk = 64;
		storeObj = std::make_shared<store::SessionStore>(dir, entropy, scfg, log);
		rec::PipelineConfig pc = pcBase;
		pc.flushIntervalMs = scfg.policy.autosaveIntervalMs;
		pc.durableFlush = scfg.policy.durableAutosave;
		pipeline = std::make_unique<rec::Pipeline>(pc, storeObj, clock, log);
		sink = SpySink{};
		sink.pipeline = pipeline.get();
		sink.clock = &clock;
		newEditor();
	}

	// The editor is closed and opened again inside the same game process: the store and the pipeline stay, the
	// editor and the recorder are new.
	void newEditor() {
		const auto log = [this](rec::LogLevel, const std::string& s) { logLines.push_back(s); };
		recorder.reset();
		ed = std::make_unique<FakeEditor>();
		ed->clock = &clock;
		ed->untilOther = [this] { return pipeline ? pipeline->msUntilFlushDue() : UINT64_MAX; };
		ed->afterStep = [this] {
			if (crashAtSteadyMs && clock.steadyMs() >= *crashAtSteadyMs) {
				sink.dead = true;  // whatever the editor code does while the exception unwinds reaches nobody
				throw Crash{};
			}
			if (pipeline) pipeline->flushIfDue();
		};
		recorder = std::make_unique<rec::Recorder>(rc, *ed, sink, clock, ed->armFn(), log);
		ed->R = recorder.get();
	}

	// The user opens the level in the editor.
	bool open(const LevelInfo& level, const std::vector<LevelInfo>& others, const std::vector<ObjectRecord>& objects) {
		ed->level = level;
		ed->others = others;
		for (const ObjectRecord& o : objects) ed->spawn(o);
		ed->settings["kA2"] = "1";
		sessionStartSteady = clock.steadyMs();
		return recorder->beginSession();
	}
	// The user closes it (with or without saving).
	void close(bool save) {
		if (save) ed->save();
		recorder->endSession(save ? gdtl::SessionEndReason::SavedAndExited : gdtl::SessionEndReason::ExitedWithoutSaving);
	}
	// The game process dies on the spot. A power cut also takes what only the operating system's cache held.
	void crash(bool powerCut) {
		sink.dead = true;
		recorder.reset();
		pipeline.reset();
		if (powerCut) dir.powerLoss();
		else dir.crashProcess();
	}
	std::vector<ObjectRecord> objects() const {
		std::vector<ObjectRecord> v;
		for (fake::Handle h : ed->order) {
			ObjectRecord r = ed->objs.at(h).rec;
			r.rid = 0;
			v.push_back(r);
		}
		return v;
	}
	void advance(std::uint64_t ms) { ed->advance(ms); }
};

// The state a replay reaches at the end of the LAST session of a recording: that session's start keyframe plus
// every event after it.
inline gdtl::State replayLastSession(mem::MemoryDirectory& dir, const std::string& file) {
	auto r = rf::open(dir, file);
	REQUIRE_OK(r);
	CHECK_OK(r->verify());
	const auto events = fu::allEvents(*r);
	std::optional<gdtl::Keyframe> start;
	for (std::uint32_t chunk : r->keyframeChunks()) {
		auto kf = r->readKeyframe(chunk);
		REQUIRE_OK(kf);
		if (kf->reason == gdtl::KeyframeReason::SessionStart) start = *kf;
	}
	REQUIRE(start.has_value());
	gdtl::State st = gdtl::State::fromSnapshot(start->snapshot);
	for (std::size_t i = static_cast<std::size_t>(start->eventSeq); i < events.size(); ++i) st.apply(events[i]);
	return st;
}

// One deterministic editing session: the same seed gives the same actions (and, with the manual clock, the same
// timing) every time. Stops when the actions run out or the rig throws Crash.
inline void scenario(StackRig& rig, std::uint64_t seed, int actions) {
	Rng r(seed);
	FakeEditor& ed = *rig.ed;
	// the fake editor keeps a handle in the selection after undo removed its object; the real editor does not
	const auto pruneSelection = [&ed] {
		auto& sel = ed.selection;
		sel.erase(std::remove_if(sel.begin(), sel.end(), [&ed](fake::Handle h) { return ed.objs.count(h) == 0; }), sel.end());
	};
	for (int a = 0; a < actions; ++a) {
		switch (r.below(9)) {
			case 0: case 1:
				ed.placeOne(fake::makeObject(static_cast<std::uint32_t>(1 + r.below(20)), static_cast<float>(r.range(0, 5000)), static_cast<float>(r.range(0, 600))));
				break;
			case 2:
				if (!ed.order.empty()) {
					const fake::Handle first = ed.order[r.below(ed.order.size())];
					fake::Handle second = ed.order[r.below(ed.order.size())];
					if (second == first) ed.select({first});
					else ed.select({first, second});
				}
				break;
			case 3:
				pruneSelection();
				ed.drag(static_cast<float>(r.range(-90, 90)), static_cast<float>(r.range(-30, 30)), 5, 16, r.chance(0.5));
				break;
			case 4: pruneSelection(); ed.deleteSelected(); break;
			case 5: ed.undo(r.chance(0.5)); pruneSelection(); break;
			case 6: if (r.chance(0.3)) ed.save(); break;
			default: ed.advance(static_cast<std::uint64_t>(r.range(1, 2500))); break;
		}
	}
}

} // namespace stack
