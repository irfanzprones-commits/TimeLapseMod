// TEST SCAFFOLDING ONLY (not the Phase 4 replay engine):
//  * ref::State  - a tiny reference model of "what a replay should know", used to check that the
//                  event + keyframe encoding carries enough information (keyframe + forward == full replay).
//  * sim::makeScript - a scripted editor session generator producing every event type, grouped
//                  actions, pauses, idle gaps, undo/redo markers and keyframes, deterministic per seed.
#pragma once
#include <algorithm>
#include <map>
#include <optional>
#include "core/gdtl/model.hpp"
#include "gen.hpp"

namespace ref {
using namespace ltl::gdtl;

struct State {
	ObjectId nextRid = 1;
	std::map<std::string, std::string> settings;
	std::optional<CameraState> camera;
	std::vector<ObjectId> selection;
	std::map<ObjectId, ObjectRecord> objects;

	static State fromSnapshot(const Snapshot& s) {
		State st;
		st.nextRid = s.nextRid;
		for (const SettingEntry& e : s.settings) st.settings[e.key] = e.value;
		st.camera = s.camera;
		st.selection = s.selection;
		for (const ObjectRecord& o : s.objects) st.objects[o.rid] = o;
		return st;
	}
	Snapshot toSnapshot() const {
		Snapshot s;
		s.nextRid = nextRid;
		for (auto& [k, v] : settings) s.settings.push_back(SettingEntry{k, v, false});
		s.camera = camera;
		s.selection = selection;
		for (auto& [rid, o] : objects) s.objects.push_back(o);
		return s;
	}

	static void applyProps(ObjectRecord& o, const std::vector<Prop>& changes) {
		for (const Prop& c : changes) {
			auto it = std::lower_bound(o.props.begin(), o.props.end(), c.key, [](const Prop& p, std::uint32_t k) { return p.key < k; });
			const bool present = it != o.props.end() && it->key == c.key;
			if (c.value.index() == 0) { if (present) o.props.erase(it); }
			else if (present) it->value = c.value;
			else o.props.insert(it, c);
		}
	}
	static void applyColumns(ObjectRecord& dst, const ObjectRecord& src, std::uint32_t c) {
		if (c & col::kKey) dst.key = src.key;
		if (c & col::kX) dst.x = src.x;
		if (c & col::kY) dst.y = src.y;
		if (c & col::kRotation) dst.rotation = src.rotation;
		if (c & col::kScaleX) dst.scaleX = src.scaleX;
		if (c & col::kScaleY) dst.scaleY = src.scaleY;
		if (c & col::kFlags) dst.flags = src.flags;
		if (c & col::kZLayer) dst.zLayer = src.zLayer;
		if (c & col::kZOrder) dst.zOrder = src.zOrder;
		if (c & col::kColorBase) dst.colorBase = src.colorBase;
		if (c & col::kColorDetail) dst.colorDetail = src.colorDetail;
		if (c & col::kProps) applyProps(dst, src.props);
	}

	void apply(const Event& e) {
		std::visit([&](const auto& ev) {
			using T = std::decay_t<decltype(ev)>;
			if constexpr (std::is_same_v<T, ObjectsCreated>) {
				for (const ObjectRecord& o : ev.objects) { objects[o.rid] = o; nextRid = (std::max)(nextRid, o.rid + 1); }
			} else if constexpr (std::is_same_v<T, ObjectsDeleted>) {
				for (ObjectId id : ev.ids) objects.erase(id);
			} else if constexpr (std::is_same_v<T, ObjectsTransformed> || std::is_same_v<T, ObjectsPropertyChanged>) {
				for (const ObjectRecord& rec : ev.objects) {
					auto it = objects.find(rec.rid);
					if (it != objects.end()) applyColumns(it->second, rec, ev.columns);
				}
			} else if constexpr (std::is_same_v<T, LevelSettingsChanged>) {
				for (const SettingEntry& c : ev.changes) { if (c.removed) settings.erase(c.key); else settings[c.key] = c.value; }
			} else if constexpr (std::is_same_v<T, CameraMoved>) {
				camera = CameraState{ev.x, ev.y, ev.zoom};
			} else if constexpr (std::is_same_v<T, SelectionChanged>) {
				selection = ev.ids;
			}  // everything else carries no replay state
		}, e.payload);
	}
};
} // namespace ref

namespace sim {
using namespace ltl::gdtl;

struct Step {
	bool isKeyframe = false;
	Event event;                                   // when !isKeyframe
	TimeMs t = 0;                                  // keyframe time
	KeyframeReason reason = KeyframeReason::Manual;
	Snapshot snapshot;                             // keyframe contents
};

struct Script {
	std::vector<Step> steps;
	ref::State finalState;
	std::uint64_t eventCount = 0;
	std::uint32_t sessions = 0;
	std::uint32_t keyframes = 0;
};

struct ScriptOptions {
	std::uint32_t sessions = 2;
	std::uint32_t eventsPerSession = 150;
	bool cosmetic = false;
	std::uint32_t keyframeEvery = 40;
	std::size_t maxCreate = 25;
	bool idleGaps = true;
	bool randomKeyframes = true;  // extra EditorSave / Resume keyframes (test coverage); off in benchmarks
	bool pauses = true;
	// Phase 4: between sessions the level is edited OUTSIDE the recorder (another editor, a restored backup): the next
	// session starts from a level that differs from where the previous one ended. Its start keyframe carries the new level.
	bool externalEdits = false;
	// false: the level header is empty before the first event (so that a replay of the events alone, without any keyframe,
	// reaches the same level as a replay from a keyframe; the recordings that lose their keyframes in tests need that).
	bool initialSettings = true;
};

inline Script makeScript(Rng& rng, const ScriptOptions& o) {
	Script sc;
	ref::State st;
	if (o.initialSettings) st.settings = {{"kA13", "0"}, {"kS38", "1_40_2_125|2_0"}, {"kA6", "0"}};
	std::uint64_t actionId = 0;

	auto pushEvent = [&](TimeMs t, std::uint64_t action, EventPayload p) {
		Step s; s.event = Event{t, action, std::move(p)};
		st.apply(s.event);
		sc.steps.push_back(std::move(s));
		++sc.eventCount;
	};
	auto pushKeyframe = [&](TimeMs t, KeyframeReason r) {
		Step s; s.isKeyframe = true; s.t = t; s.reason = r; s.snapshot = st.toSnapshot();
		sc.steps.push_back(std::move(s));
		++sc.keyframes;
	};
	auto pickIds = [&](std::size_t maxCount) {
		std::vector<ObjectId> ids;
		for (auto& [rid, obj] : st.objects) if (rng.chance(0.15)) ids.push_back(rid);
		if (ids.empty() && !st.objects.empty()) ids.push_back(std::next(st.objects.begin(), static_cast<std::ptrdiff_t>(rng.below(st.objects.size())))->first);
		while (ids.size() > maxCount) ids.erase(ids.begin() + static_cast<std::ptrdiff_t>(rng.below(ids.size())));
		return ids;
	};
	auto create = [&](TimeMs t, std::uint64_t action) {
		ObjectsCreated c;
		c.origin = static_cast<CreateOrigin>(rng.below(3));
		const auto n = 1 + rng.below(o.maxCreate);
		float baseX = gen::floatOfKind(rng, 0);
		for (std::uint64_t i = 0; i < n; ++i) {
			ObjectRecord rec = gen::object(rng, st.nextRid + i, 0);
			rec.x = baseX + 30.0f * static_cast<float>(i);
			c.objects.push_back(std::move(rec));
		}
		pushEvent(t, action, std::move(c));
	};
	auto cosmeticEvent = [&](TimeMs t, std::uint64_t action) {
		switch (rng.below(5)) {
			case 0: pushEvent(t, action, CameraMoved{gen::floatOfKind(rng, 2), gen::floatOfKind(rng, 2), 0.25f + static_cast<float>(rng.below(8)) * 0.25f}); break;
			case 1: { SelectionChanged s; s.ids = pickIds(30); pushEvent(t, action, std::move(s)); break; }
			case 2: pushEvent(t, action, CursorMoved{gen::floatOfKind(rng, 1), gen::floatOfKind(rng, 1)}); break;
			case 3: pushEvent(t, action, MouseClick{gen::floatOfKind(rng, 1), gen::floatOfKind(rng, 1), static_cast<std::uint8_t>(rng.below(3)), rng.chance(0.5)}); break;
			default: pushEvent(t, action, LayerChanged{rng.range(-1, 5), 30.0f / static_cast<float>(1 + rng.below(4)), 1.0f}); break;
		}
	};
	auto oneEdit = [&](TimeMs t, std::uint64_t action) {
		const auto roll = rng.below(100);
		if (st.objects.empty() || roll < 24) { create(t, action); return; }
		if (roll < 32) { ObjectsDeleted d; d.ids = pickIds(20); pushEvent(t, action, std::move(d)); return; }
		if (roll < 58) {
			ObjectsTransformed tr;
			const auto ids = pickIds(40);
			const auto op = rng.below(4);
			tr.columns = op == 0 ? (col::kX | col::kY) : op == 1 ? (col::kX | col::kY | col::kRotation) : op == 2 ? (col::kScaleX | col::kScaleY) : (col::kFlags | col::kX);
			const float dx = rng.chance(0.7) ? 30.0f * static_cast<float>(rng.range(-5, 5)) : gen::floatOfKind(rng, 2) / 100.0f;
			for (ObjectId id : ids) {
				const ObjectRecord& cur = st.objects[id];
				ObjectRecord rec; rec.rid = id;
				rec.x = cur.x + dx; rec.y = cur.y + (op == 0 ? 15.0f : 0.0f);
				rec.rotation = op == 1 ? cur.rotation + 90.0f : cur.rotation;
				rec.scaleX = op == 2 ? cur.scaleX * 1.5f : cur.scaleX; rec.scaleY = op == 2 ? cur.scaleY * 1.5f : cur.scaleY;
				rec.flags = op == 3 ? (cur.flags ^ obj_flag::kFlipX) : cur.flags;
				tr.objects.push_back(std::move(rec));
			}
			pushEvent(t, action, std::move(tr));
			return;
		}
		if (roll < 74) {
			ObjectsPropertyChanged pc;
			const auto ids = pickIds(40);
			pc.columns = col::kProps;
			if (rng.chance(0.3)) pc.columns |= col::kZLayer;
			if (rng.chance(0.3)) pc.columns |= col::kColorBase;
			Prop change{static_cast<std::uint32_t>(1 + rng.below(12)), gen::propValue(rng)};
			for (ObjectId id : ids) {
				ObjectRecord rec; rec.rid = id;
				rec.props = {change};
				rec.zLayer = rng.range(-3, 5); rec.colorBase = static_cast<std::uint32_t>(rng.range(0, 999));
				pc.objects.push_back(std::move(rec));
			}
			pushEvent(t, action, std::move(pc));
			return;
		}
		if (roll < 80) {
			LevelSettingsChanged ls;
			static const char* keys[] = {"kA13", "kA6", "kS38", "kA2", "kA3", "kS29"};
			for (auto n = 1 + rng.below(3); n > 0; --n) ls.changes.push_back(SettingEntry{keys[rng.below(6)], gen::text(rng, 24), rng.chance(0.15)});
			pushEvent(t, action, std::move(ls));
			return;
		}
		if (roll < 86) { pushEvent(t, action, rng.chance(0.5) ? EventPayload{UndoApplied{1 + static_cast<std::uint32_t>(rng.below(3))}} : EventPayload{RedoApplied{1}}); return; }
		if (roll < 89) { pushEvent(t, action, Bookmark{gen::text(rng, 16)}); return; }
		if (o.cosmetic) { cosmeticEvent(t, action); return; }
		create(t, action);
	};

	for (std::uint32_t s = 0; s < o.sessions; ++s) {
		TimeMs t = 0;
		SessionStart ss;
		ss.wallClockUnixMs = 1'700'000'000'000 + static_cast<std::int64_t>(s) * 86'400'000;
		ss.utcOffsetMinutes = 420; ss.gdVersion = 2091; ss.modVersion = "0.1.0";
		if (o.cosmetic) ss.recordingFlags = rec_flag::kCinematic | rec_flag::kCamera | rec_flag::kSelection | rec_flag::kCursor | rec_flag::kClicks | rec_flag::kLayer;
		pushEvent(0, 0, ss);
		if (o.externalEdits && s > 0 && !st.objects.empty()) {
			std::vector<ObjectId> rids;
			for (auto& [rid, obj] : st.objects) rids.push_back(rid);
			for (ObjectId rid : rids) {
				const auto roll = rng.below(10);
				if (roll == 0) st.objects.erase(rid);
				else if (roll == 1) { st.objects[rid].x += 30.0f; st.objects[rid].rotation = 90.0f; }
				else if (roll == 2) st.objects[rid].colorBase = static_cast<std::uint32_t>(1 + rng.below(900));
			}
			for (auto n = rng.below(4); n > 0; --n) {
				ObjectRecord rec = gen::object(rng, st.nextRid, 0);
				st.objects[rec.rid] = rec;
				st.nextRid = rec.rid + 1;
			}
			st.settings["kA13"] = gen::text(rng, 10);
		}
		pushKeyframe(0, KeyframeReason::SessionStart);
		++sc.sessions;
		bool paused = false;
		for (std::uint32_t i = 0; i < o.eventsPerSession; ++i) {
			t += (o.idleGaps && rng.chance(0.04)) ? 3000 + rng.below(90000) : rng.below(900);
			if (o.pauses && rng.chance(0.03) && !paused) {
				pushEvent(t, 0, RecordingPaused{ss.wallClockUnixMs + static_cast<std::int64_t>(t), PauseReason::Playtest});
				t += 20000 + rng.below(100000);  // time passes while paused; no edits are recorded
				pushEvent(t, 0, RecordingResumed{ss.wallClockUnixMs + static_cast<std::int64_t>(t)});
				pushKeyframe(t, KeyframeReason::Resume);
				continue;
			}
			if (rng.chance(0.2)) {  // a multi-event action: one user gesture, several events, same action id
				const std::uint64_t a = ++actionId;
				for (auto n = 2 + rng.below(3); n > 0; --n) { oneEdit(t, a); t += rng.below(3); }
			} else {
				oneEdit(t, 0);
			}
			if ((i + 1) % o.keyframeEvery == 0) pushKeyframe(t, KeyframeReason::Interval);
			else if (o.randomKeyframes && rng.chance(0.01)) pushKeyframe(t, KeyframeReason::EditorSave);
		}
		pushKeyframe(t + 5, KeyframeReason::SessionEnd);
		pushEvent(t + 5, 0, SessionEnd{ss.wallClockUnixMs + static_cast<std::int64_t>(t), SessionEndReason::SavedAndExited});
	}
	sc.finalState = st;
	return sc;
}

} // namespace sim
