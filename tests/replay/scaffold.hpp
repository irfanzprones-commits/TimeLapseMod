// TEST SCAFFOLDING for the Phase 4 replay engine tests. Nothing here is part of the mod.
//
//   * record():      a sim::Script written through the REAL Writer and read back through the REAL Reader
//   * Oracle:        what the state at recording time t MUST be, computed from the script alone with the independent
//                    reference model (ref::State in tests/format/sim.hpp). It never looks at the file or at the engine.
//   * stateDiff():   the first difference between two states ("" when they are equal)
//   * Mirror:        a consumer of the engine's ChangeSet, the way the Phase 5 renderer will be one; it also checks that the
//                    change set obeys its own rules (flags, "created" objects are new, "removed" objects existed...)
//   * script surgery: scripts without keyframes, cut off in the middle (a crash), ...
#pragma once
#include <bit>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include "core/replay/engine.hpp"
#include "core/replay/live.hpp"
#include "core/replay/source.hpp"
#include "file_util.hpp"
#include "harness.hpp"
#include "sim.hpp"

namespace rp {

using namespace ltl;
using namespace ltl::gdtl;
using namespace ltl::replay;

// How much thinner the big sweeps may be: 1 normally, more when the build is instrumented (sanitizers make the same sweep
// several times slower; the thin one still covers every kind of case, the full one runs in the plain builds).
inline std::size_t thin() {
#if defined(__SANITIZE_THREAD__)
	return 6;
#elif defined(__SANITIZE_ADDRESS__)
	return 3;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
	return 6;
#elif __has_feature(address_sanitizer)
	return 3;
#else
	return 1;
#endif
#else
	return 1;
#endif
}

// ---------------------------------------------------------------------------------------------
// recordings
// ---------------------------------------------------------------------------------------------

inline std::shared_ptr<const Reader> readerOf(const std::shared_ptr<MemoryFileState>& st) {
	auto r = Reader::open(std::make_unique<MemoryFile>(st));
	REQUIRE_OK(r);
	return std::make_shared<const Reader>(std::move(*r));
}

struct Recorded {
	sim::Script script;
	std::shared_ptr<MemoryFileState> file;
	std::shared_ptr<const Reader> reader;
};

// close == false leaves the file the way a crash would (everything flushed, no index, no footer).
inline Recorded record(sim::Script sc, const WriterOptions& opt = {}, bool close = true, std::uint64_t headerSeed = 1) {
	Recorded r;
	r.script = std::move(sc);
	r.file = fu::writeScript(r.script, opt, close, fu::testHeader(headerSeed));
	r.reader = readerOf(r.file);
	return r;
}

// emptyStart: the level header is empty before the first event, so every keyframe is derivable from the events (needed when
// a test removes keyframes: what is left must still tell the truth).
inline sim::Script scriptOf(std::uint64_t seed, std::uint32_t sessions, std::uint32_t events, std::uint32_t keyframeEvery, bool external = false,
	bool cosmetic = false, std::size_t maxCreate = 12, bool emptyStart = false) {
	Rng rng(seed);
	sim::ScriptOptions o;
	o.initialSettings = !emptyStart;
	o.sessions = sessions;
	o.eventsPerSession = events;
	o.keyframeEvery = keyframeEvery;
	o.externalEdits = external;
	o.cosmetic = cosmetic;
	o.maxCreate = maxCreate;
	return sim::makeScript(rng, o);
}

// The script without the keyframes `drop` selects (`session` = index of the session the keyframe belongs to).
inline sim::Script withoutKeyframes(const sim::Script& sc, const std::function<bool(const sim::Step&, std::uint32_t session)>& drop) {
	sim::Script out;
	std::uint32_t session = 0;
	bool started = false;
	for (const sim::Step& s : sc.steps) {
		if (!s.isKeyframe && std::holds_alternative<SessionStart>(s.event.payload)) {
			if (started) ++session;
			started = true;
		}
		if (s.isKeyframe && drop(s, session)) continue;
		out.steps.push_back(s);
	}
	return out;
}

// The first `keepSteps` steps only: the recording as a crash leaves it.
inline sim::Script truncated(const sim::Script& sc, std::size_t keepSteps) {
	sim::Script out;
	out.steps.assign(sc.steps.begin(), sc.steps.begin() + static_cast<std::ptrdiff_t>((std::min)(keepSteps, sc.steps.size())));
	return out;
}

// The script split by session: what each session of a file (or of a live hub) must hold. `steps`: only the first steps count.
struct ScriptSession {
	std::vector<Event> events;
	struct Kf {
		TimeMs t;
		std::uint64_t eventIndex;  // the number of events of the session before the keyframe
		KeyframeReason reason;
		const Snapshot* snapshot;
	};
	std::vector<Kf> keyframes;
	bool ended = false;
};

inline std::vector<ScriptSession> sessionsOf(const sim::Script& sc, std::size_t steps = SIZE_MAX) {
	std::vector<ScriptSession> out;
	std::size_t seen = 0;
	for (const sim::Step& s : sc.steps) {
		if (seen++ >= steps) break;
		if (!s.isKeyframe && std::holds_alternative<SessionStart>(s.event.payload)) out.emplace_back();
		ScriptSession& cur = out.back();
		if (s.isKeyframe) {
			cur.keyframes.push_back({s.t, cur.events.size(), s.reason, &s.snapshot});
		} else {
			cur.events.push_back(s.event);
			if (std::holds_alternative<SessionEnd>(s.event.payload)) cur.ended = true;
		}
	}
	return out;
}

// ---------------------------------------------------------------------------------------------
// the oracle
// ---------------------------------------------------------------------------------------------

// State at recording time t = apply, in file order, every event and every session-start keyframe whose time is <= t.
// Recording time: the sessions laid end to end; a session lasts until the last time written in it (events AND keyframes).
class Oracle {
public:
	struct Item {
		std::uint64_t rt = 0;
		const sim::Step* step = nullptr;
	};

	// `steps`: only the first steps of the script count (the recording as it was after that many steps; nothing is copied).
	explicit Oracle(const sim::Script& sc, std::size_t steps = SIZE_MAX) {
		std::uint64_t base = 0, maxT = 0;
		std::size_t seen = 0;
		for (const sim::Step& s : sc.steps) {
			if (seen++ >= steps) break;
			if (!s.isKeyframe && std::holds_alternative<SessionStart>(s.event.payload)) {
				base += maxT;
				maxT = 0;
				starts_.push_back(base);
			}
			const std::uint64_t t = s.isKeyframe ? s.t : s.event.t;
			maxT = (std::max)(maxT, t);
			if (!items_.empty()) CHECK(base + t >= items_.back().rt);  // the oracle's own premise: file order is time order
			items_.push_back(Item{base + t, &s});
			if (s.isKeyframe) keyframeTimes_.push_back(base + t);
		}
		total_ = base + maxT;
	}

	std::uint64_t total() const { return total_; }
	const std::vector<std::uint64_t>& sessionStarts() const { return starts_; }
	const std::vector<std::uint64_t>& keyframeTimes() const { return keyframeTimes_; }
	const std::vector<Item>& items() const { return items_; }

	static void apply(ref::State& st, const sim::Step& s) {
		if (s.isKeyframe) {
			if (s.reason == KeyframeReason::SessionStart) st = ref::State::fromSnapshot(s.snapshot);
		} else {
			st.apply(s.event);
		}
	}

	// A full replay from the beginning (what "random seeks match a full replay" compares against).
	ref::State stateAt(std::uint64_t rt) const {
		ref::State st;
		for (const Item& it : items_) {
			if (it.rt > rt) break;
			apply(st, *it.step);
		}
		return st;
	}

	// For a play-through: the state at non-decreasing times in one pass.
	class Cursor {
	public:
		explicit Cursor(const Oracle& o) : o_(o) {}
		const ref::State& advanceTo(std::uint64_t rt) {
			while (next_ < o_.items_.size() && o_.items_[next_].rt <= rt) {
				apply(st_, *o_.items_[next_].step);
				++next_;
			}
			return st_;
		}

	private:
		const Oracle& o_;
		ref::State st_;
		std::size_t next_ = 0;
	};

private:
	std::vector<Item> items_;
	std::vector<std::uint64_t> starts_, keyframeTimes_;
	std::uint64_t total_ = 0;
};

// ---------------------------------------------------------------------------------------------
// comparing
// ---------------------------------------------------------------------------------------------

inline bool sameCamera(const std::optional<CameraState>& a, const std::optional<CameraState>& b) {
	if (a.has_value() != b.has_value()) return false;
	if (!a) return true;
	const auto bits = [](float f) { return std::bit_cast<std::uint32_t>(f); };
	return bits(a->x) == bits(b->x) && bits(a->y) == bits(b->y) && bits(a->zoom) == bits(b->zoom);
}

// Works for gdtl::State and ref::State (same members). "" = equal.
template <class A, class B>
std::string stateDiff(const A& a, const B& b) {
	std::ostringstream os;
	if (a.nextRid != b.nextRid) os << "nextRid " << a.nextRid << " vs " << b.nextRid << "; ";
	if (a.settings != b.settings) os << "settings differ (" << a.settings.size() << " vs " << b.settings.size() << " keys); ";
	if (!sameCamera(a.camera, b.camera)) os << "camera differs; ";
	if (a.selection != b.selection) os << "selection differs (" << a.selection.size() << " vs " << b.selection.size() << " ids); ";
	if (a.objects.size() != b.objects.size()) os << "object count " << a.objects.size() << " vs " << b.objects.size() << "; ";
	auto i = a.objects.begin();
	auto j = b.objects.begin();
	int shown = 0;
	while (i != a.objects.end() && j != b.objects.end() && shown < 3) {
		if (i->first != j->first) {
			os << "rid " << i->first << " vs " << j->first << "; ";
			break;
		}
		if (!exactlyEqual(i->second, j->second)) {
			os << "object " << i->first << " differs; ";
			++shown;
		}
		++i;
		++j;
	}
	return os.str();
}

// ---------------------------------------------------------------------------------------------
// the consumer of a change feed
// ---------------------------------------------------------------------------------------------

inline std::uint8_t flagsNeeded(const ObjectRecord& before, const ObjectRecord& after) {
	std::uint8_t f = 0;
	if (!exactlyEqual(before, after, col::kTransform)) f = static_cast<std::uint8_t>(f | change::Transformed);
	if (!exactlyEqual(before, after, col::kProperty)) f = static_cast<std::uint8_t>(f | change::PropsChanged);
	return f;
}

struct Mirror {
	std::map<ObjectId, ObjectRecord> objects;
	std::map<std::string, std::string> settings;
	std::optional<CameraState> camera;
	std::vector<ObjectId> selection;
	std::uint64_t rebuilds = 0, deltas = 0, objectsTouched = 0;

	// Applies `cs` the way a renderer will and checks the rules of a change set. Returns "" when everything holds:
	//  * after applying it, the mirror IS the state
	//  * a removed object existed, a created one did not, a changed one carries the flags its difference needs
	std::string apply(const ChangeSet& cs, const State& now) {
		std::ostringstream os;
		if (cs.rebuild) {
			objects = now.objects;
			settings = now.settings;
			camera = now.camera;
			selection = now.selection;
			++rebuilds;
			return {};
		}
		++deltas;
		for (const ObjectRecord& r : cs.removed)
			if (objects.erase(r.rid) == 0) os << "removed " << r.rid << " which the mirror did not have; ";
		for (const ObjectChange& c : cs.changed) {
			const auto it = now.objects.find(c.rid);
			if (it == now.objects.end()) {
				os << "changed " << c.rid << " which is not in the state; ";
				continue;
			}
			if (c.flags == 0) os << "changed " << c.rid << " with no flags; ";
			const auto old = objects.find(c.rid);
			const bool had = old != objects.end();
			const bool created = (c.flags & change::Created) != 0;
			if (created && had) os << c.rid << " flagged created but the mirror had it; ";
			if (!created && !had) os << c.rid << " not flagged created but the mirror did not have it; ";
			if (had && !created) {
				const std::uint8_t need = flagsNeeded(old->second, it->second);
				if ((need & ~c.flags) != 0) os << c.rid << " changed in a way its flags do not say (" << int(c.flags) << " vs needed " << int(need) << "); ";
			}
			objects[c.rid] = it->second;
			++objectsTouched;
		}
		if (cs.settingsChanged) settings = now.settings;
		else if (settings != now.settings) os << "the settings changed without the flag; ";
		if (cs.cameraChanged) camera = now.camera;
		else if (!sameCamera(camera, now.camera)) os << "the camera changed without the flag; ";
		if (cs.selectionChanged) selection = now.selection;
		else if (selection != now.selection) os << "the selection changed without the flag; ";
		const std::string d = stateDiffToMirror(now);
		if (!d.empty()) os << "after applying, the mirror differs from the state: " << d;
		return os.str();
	}

	std::string stateDiffToMirror(const State& now) const {
		struct View {
			const std::map<ObjectId, ObjectRecord>& objects;
			const std::map<std::string, std::string>& settings;
			const std::optional<CameraState>& camera;
			const std::vector<ObjectId>& selection;
			ObjectId nextRid;
		};
		const View v{objects, settings, camera, selection, now.nextRid};
		return stateDiff(now, v);
	}
};

// ---------------------------------------------------------------------------------------------
// helpers for the tests
// ---------------------------------------------------------------------------------------------

template <class T>
void shuffle(std::vector<T>& v, Rng& r) {
	for (std::size_t i = v.size(); i > 1; --i) std::swap(v[i - 1], v[static_cast<std::size_t>(r.below(i))]);
}

// Times worth seeking to: the edges of the recording and of every session, times of events and keyframes with a little jitter
// around them, and uniformly random times. Includes times beyond the end (the engine clamps them).
inline std::vector<std::uint64_t> seekTargets(const Oracle& o, Rng& rng, std::size_t n) {
	std::vector<std::uint64_t> v = {0, 1, o.total(), o.total() > 0 ? o.total() - 1 : 0, o.total() + 7};
	for (std::uint64_t s : o.sessionStarts()) {
		v.push_back(s);
		v.push_back(s + 1);
		if (s > 0) v.push_back(s - 1);
	}
	const auto& items = o.items();
	while (v.size() < n && !items.empty()) {
		switch (rng.below(4)) {
			case 0: v.push_back(rng.below(o.total() + 1)); break;
			case 1: v.push_back(items[rng.below(items.size())].rt); break;
			case 2: {
				const std::uint64_t t = items[rng.below(items.size())].rt;
				v.push_back(t + rng.below(3));
				if (t > 0) v.push_back(t - 1);
				break;
			}
			default:
				if (!o.keyframeTimes().empty()) v.push_back(o.keyframeTimes()[rng.below(o.keyframeTimes().size())]);
				break;
		}
	}
	shuffle(v, rng);
	return v;
}

inline std::unique_ptr<ReplayEngine> engineOf(const Recorded& r, const EngineConfig& cfg = {}) {
	auto e = ReplayEngine::createFromFile(r.reader, cfg);
	REQUIRE_OK(e);
	return std::move(*e);
}

// Seeks the engine to `rt` and compares its state with the oracle's full replay. "" = they agree, else what went wrong
// (use as CHECK_EQ(rp::seekDiff(...), "") so a failure shows the message and the line of the test).
inline std::string seekDiff(ReplayEngine& e, const Oracle& o, std::uint64_t rt) {
	const auto r = e.seekRecording(rt);
	if (!r) return "seek to " + std::to_string(rt) + " failed: " + describe(r.error());
	const std::string d = stateDiff(e.state(), o.stateAt(rt));
	if (!d.empty()) return "at " + std::to_string(rt) + " ms the engine differs from a full replay: " + d;
	return {};
}

} // namespace rp
