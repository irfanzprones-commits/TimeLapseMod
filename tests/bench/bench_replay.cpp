// Replay-engine benchmark. NOT a unit test: it prints what the Phase 4 engine costs on the VIEWER side (the game's main thread
// while a replay is shown, or the worker thread that opens a recording), so that "a seek is bounded by the keyframe spacing",
// "50,000 objects stay playable" and "following a live recording is cheap" can be argued from numbers.
//
//   g++ -std=c++23 -O2 -DNDEBUG -pthread -Isrc -Itests/format tests/bench/bench_replay.cpp src/core/*.cpp src/core/gdtl/*.cpp
//       src/core/replay/*.cpp -o build/bench_replay && build/bench_replay
//
// What these numbers are, and are not:
//   * The recordings are generated here (a level of N objects, then edits: moves, pastes, deletes, colour changes, now and
//     then a "select all and move" and a large paste) and written with the real Writer into memory, keyframes every
//     `keyframeEvery` events like the recorder does. Reading them back goes through the real Reader and LZ4, so decoding is in
//     the numbers; the FILE SYSTEM is not (the file is in memory), and neither is anything of the game (no sprites).
//   * What the engine hands to the renderer (state + ChangeSet) is measured; what the renderer does with it is Phase 5.
//   * Timings are of this machine (single thread); run it on yours. The first rows of a section include cold caches.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#if defined(__GLIBC__)  // (defined by the C library headers above)
#include <malloc.h>
#endif
#include <memory>
#include <string>
#include <vector>
#include "core/replay/engine.hpp"
#include "core/replay/live.hpp"
#include "file_util.hpp"
#include "gen.hpp"

using namespace ltl;
using namespace ltl::gdtl;
using namespace ltl::replay;
using Clock = std::chrono::steady_clock;

namespace {

double msSince(Clock::time_point t0) { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); }

template <class R>
void must(const R& r, const char* what) {
	if (!r) {
		std::printf("\n!!! %s failed: %s\n", what, r.error().message.c_str());
		std::exit(1);
	}
}

struct Series {
	std::vector<double> v;
	void add(double x) { v.push_back(x); }
	double mean() const {
		if (v.empty()) return 0;
		double s = 0;
		for (double x : v) s += x;
		return s / static_cast<double>(v.size());
	}
	double pct(double p) const {
		if (v.empty()) return 0;
		std::vector<double> c = v;
		std::sort(c.begin(), c.end());
		return c[static_cast<std::size_t>(p * static_cast<double>(c.size() - 1))];
	}
	double max() const { return v.empty() ? 0 : *std::max_element(v.begin(), v.end()); }
	std::string str(const char* unit = "ms") const {
		char b[160];
		std::snprintf(b, sizeof b, "mean %8.3f  p50 %8.3f  p95 %8.3f  p99 %8.3f  max %8.3f %s", mean(), pct(0.5), pct(0.95), pct(0.99), max(), unit);
		return b;
	}
};

// ---- a recording ----

struct Made {
	std::shared_ptr<MemoryFileState> file;
	std::uint64_t events = 0, keyframes = 0, bytes = 0;
	std::size_t objectsAtEnd = 0;
	double generateMs = 0;
};

struct Spec {
	const char* label = "";
	std::size_t objects = 1000;
	std::uint32_t sessions = 1;
	std::uint32_t events = 20000;     // per session
	std::uint32_t keyframeEvery = 2000;
};

Made generate(const Spec& sp, std::uint64_t seed) {
	const auto t0 = Clock::now();
	Rng rng(seed);
	Made out;
	out.file = std::make_shared<MemoryFileState>();
	auto wr = Writer::create(std::make_unique<MemoryFile>(out.file), fu::testHeader(seed), {});
	must(wr, "create the writer");
	Writer& w = **wr;

	State st;
	st.settings = {{"kA13", "0"}, {"kS38", "1_40_2_125|2_0"}};
	std::vector<ObjectId> rids;
	{
		auto objs = gen::levelLike(rng, sp.objects);
		for (std::size_t i = 0; i < objs.size(); ++i) {
			objs[i].rid = i + 1;
			st.objects[objs[i].rid] = objs[i];
			rids.push_back(objs[i].rid);
		}
		st.nextRid = objs.size() + 1;
	}
	std::uint64_t actionId = 0;
	auto put = [&](TimeMs t, EventPayload p) {
		Event e{t, ++actionId, std::move(p)};
		must(w.appendEvent(e), "append an event");
		st.apply(e);
		++out.events;
	};
	auto keyframe = [&](TimeMs t, KeyframeReason r) {
		must(w.appendKeyframe(t, r, st.toSnapshot()), "append a keyframe");
		++out.keyframes;
	};
	for (std::uint32_t s = 0; s < sp.sessions; ++s) {
		SessionStart ss;
		ss.wallClockUnixMs = 1'700'000'000'000 + static_cast<std::int64_t>(s) * 86'400'000;
		ss.utcOffsetMinutes = 480;
		ss.gdVersion = 2091;
		ss.modVersion = "bench";
		put(0, ss);
		keyframe(0, KeyframeReason::SessionStart);
		TimeMs t = 0;
		for (std::uint32_t i = 0; i < sp.events; ++i) {
			t += rng.chance(0.03) ? 3000 + rng.below(90000) : rng.below(900);
			const auto roll = rng.below(10000);
			if (roll < 5500 && !rids.empty()) {  // move a few objects (now and then "select all and move")
				ObjectsTransformed m;
				m.columns = col::kX | col::kY;
				const bool all = roll < 3;
				const std::size_t n = all ? rids.size() : 1 + rng.below(12);
				for (std::size_t k = 0; k < n; ++k) {
					ObjectRecord r;
					r.rid = all ? rids[k] : rids[rng.below(rids.size())];
					if (!all && std::any_of(m.objects.begin(), m.objects.end(), [&](const ObjectRecord& o) { return o.rid == r.rid; })) continue;
					const ObjectRecord& old = st.objects.at(r.rid);
					r.x = old.x + 30.0f * static_cast<float>(rng.range(-4, 4));
					r.y = old.y + 30.0f * static_cast<float>(rng.range(-2, 2));
					m.objects.push_back(r);
				}
				put(t, std::move(m));
			} else if (roll < 7500) {  // place or paste objects
				ObjectsCreated c;
				const bool paste = roll >= 7496;  // (a few large pastes)
				c.origin = paste ? CreateOrigin::Pasted : CreateOrigin::Placed;
				const std::size_t n = paste ? 200 + rng.below(1800) : 1 + rng.below(4);
				for (std::size_t k = 0; k < n; ++k) {
					ObjectRecord r = gen::object(rng, st.nextRid + k, 0);
					c.objects.push_back(r);
					rids.push_back(r.rid);
				}
				put(t, std::move(c));
			} else if (roll < 9300 && rids.size() > 8) {  // delete a few
				ObjectsDeleted d;
				for (auto n = 1 + rng.below(8); n > 0; --n) {
					const std::size_t ix = rng.below(rids.size());
					d.ids.push_back(rids[ix]);
					rids[ix] = rids.back();
					rids.pop_back();
				}
				put(t, std::move(d));
			} else if (!rids.empty()) {  // recolour a few
				ObjectsPropertyChanged p;
				p.columns = col::kColorBase;
				for (auto n = 1 + rng.below(5); n > 0; --n) {
					ObjectRecord r;
					r.rid = rids[rng.below(rids.size())];
					if (std::any_of(p.objects.begin(), p.objects.end(), [&](const ObjectRecord& o) { return o.rid == r.rid; })) continue;
					r.colorBase = static_cast<std::uint32_t>(1 + rng.below(999));
					p.objects.push_back(r);
				}
				put(t, std::move(p));
			}
			if ((i + 1) % sp.keyframeEvery == 0) keyframe(t, KeyframeReason::Interval);
		}
		keyframe(t + 5, KeyframeReason::SessionEnd);
		put(t + 5, SessionEnd{ss.wallClockUnixMs + static_cast<std::int64_t>(t), SessionEndReason::SavedAndExited});
	}
	must(w.close(), "close the file");
	out.objectsAtEnd = st.objects.size();
	out.bytes = out.file->data.size();
	out.generateMs = msSince(t0);
	return out;
}

std::shared_ptr<const Reader> readerOf(const Made& m) {
	auto r = Reader::open(std::make_unique<MemoryFile>(m.file));
	must(r, "open the file");
	return std::make_shared<const Reader>(std::move(*r));
}

// ---- the sections ----

void sectionOpen(const Spec& sp, const Made& m) {
	const auto reader = readerOf(m);
	const auto t0 = Clock::now();
	auto e = ReplayEngine::createFromFile(reader);
	const double ms = msSince(t0);
	must(e, "create the engine");
	const Timeline& tl = (*e)->timeline();
	std::printf("  open (one scan of every event): %9.1f ms = %8.0f events/s | recording %.1f min, played in %.1f min (idle compression skips %.1f min), %zu gaps\n", ms,
		static_cast<double>(m.events) / (ms / 1000.0), static_cast<double>(tl.total()) / 60000.0, (*e)->warp().totalWarped() / 60000.0,
		static_cast<double>((*e)->warp().skippedMs()) / 60000.0, tl.gaps.size());
	(void)sp;
}

void sectionSeeks(const Made& m) {
	const auto reader = readerOf(m);
	auto made = ReplayEngine::createFromFile(reader);
	must(made, "create the engine");
	ReplayEngine& e = **made;
	const std::uint64_t total = e.timeline().total();
	Rng rng(5);

	auto seek = [&](std::uint64_t rt, Series& seekMs, Series& changeMs, Series& applied, Series& changed) {
		const std::uint64_t before = e.stats().eventsApplied;
		const auto t0 = Clock::now();
		must(e.seekRecording(rt), "seek");
		const double a = msSince(t0);
		const auto t1 = Clock::now();
		const ChangeSet cs = e.takeChanges();
		const double b = msSince(t1);
		seekMs.add(a);
		changeMs.add(b);
		applied.add(static_cast<double>(e.stats().eventsApplied - before));
		changed.add(cs.rebuild ? -1.0 : static_cast<double>(cs.changed.size() + cs.removed.size()));
	};

	{  // anywhere in the recording
		Series seekMs, changeMs, applied, changed;
		for (int i = 0; i < 200; ++i) seek(rng.below(total + 1), seekMs, changeMs, applied, changed);
		std::printf("  200 random seeks              seek: %s\n", seekMs.str().c_str());
		std::printf("                           takeChanges: %s   (events replayed per seek: mean %.0f, max %.0f; %llu restores from a keyframe, %llu keyframes loaded)\n",
			changeMs.str().c_str(), applied.mean(), applied.max(), static_cast<unsigned long long>(e.stats().restores), static_cast<unsigned long long>(e.stats().keyframesLoaded));
	}
	{  // the worst place for a seek: just before the next keyframe, and the best: right on one
		Series worst, best, a, c, a2, c2;
		const Timeline& tl = e.timeline();
		(void)tl;
		for (int i = 0; i < 60; ++i) {
			const std::uint64_t base = rng.below(total + 1);
			seek(base, worst, c, a, c2);  // lands anywhere; then the same place again (the keyframe is cached, nothing to replay)
			seek(base, best, c, a2, c2);
		}
		std::printf("  the same place twice       1st seek: %s\n                             2nd seek: %s\n", worst.str().c_str(), best.str().c_str());
	}
	{  // dragging the scrubber: small steps back and forth
		Series seekMs, changeMs, applied, changed;
		const std::uint64_t step = (std::max<std::uint64_t>)(total / 1000, 1);
		std::uint64_t at = total / 3;
		for (int i = 0; i < 400; ++i) {
			at = (i / 100) % 2 == 0 ? at + step : at - step;
			seek(at, seekMs, changeMs, applied, changed);
		}
		std::printf("  400 scrubber steps (0.1%%)     seek: %s   (events replayed per step: mean %.0f)\n", seekMs.str().c_str(), applied.mean());
	}
}

// What a restore (the expensive part of a seek) is made of, piece by piece.
void sectionSeekParts(const Made& m) {
	const auto reader = readerOf(m);
	std::vector<std::size_t> kf;
	for (std::size_t i = 0; i < reader->index().chunks.size(); ++i)
		if (reader->index().chunks[i].is(ChunkType::Keyframe)) kf.push_back(i);
	if (kf.size() < 3) return;
	const std::size_t pick = kf[kf.size() / 2];
	auto first = reader->readKeyframe(kf.front());
	must(first, "read a keyframe");
	const State base = State::fromSnapshot(first->snapshot);
	Series payload, decode, build, buildOld, diff, destroy, reason;
	std::size_t objects = 0;
	for (int rep = 0; rep < 7; ++rep) {
		auto t0 = Clock::now();
		auto raw = reader->readChunkPayload(pick);
		payload.add(msSince(t0));
		must(raw, "read a chunk");
		t0 = Clock::now();
		auto r = reader->readKeyframe(pick);
		decode.add(msSince(t0));  // (this includes the payload read above)
		must(r, "read a keyframe");
		t0 = Clock::now();
		auto kr = reader->readKeyframeReason(pick);
		reason.add(msSince(t0));
		must(kr, "read a keyframe reason");
		t0 = Clock::now();
		State st = State::fromSnapshot(r->snapshot);
		build.add(msSince(t0));
		objects = st.objects.size();
		t0 = Clock::now();
		{  // the way State::fromSnapshot used to insert (a search of the tree per object), for comparison
			State old;
			for (const ObjectRecord& o : r->snapshot.objects) old.objects[o.rid] = o;
			buildOld.add(msSince(t0));
		}
		t0 = Clock::now();
		ChangeSet cs;
		diffStates(base, st, cs);
		diff.add(msSince(t0));
		t0 = Clock::now();
		{
			State dead = std::move(st);
		}
		destroy.add(msSince(t0));
	}
	auto best = [](const Series& s) { return *std::min_element(s.v.begin(), s.v.end()); };
	std::printf("  a restore of a keyframe with %zu objects (best of 7): read+verify+unpack %.2f ms, + decode %.2f ms (reason only: %.2f ms), State::fromSnapshot %.2f ms (inserting by search, the old way: %.2f ms), diffStates %.2f ms, freeing the old state %.2f ms\n", objects,
		best(payload), best(decode) - best(payload), best(reason), best(build), best(buildOld), best(diff), best(destroy));
}

void sectionPlay(const Made& m) {
	const auto reader = readerOf(m);
	auto made = ReplayEngine::createFromFile(reader);
	must(made, "create the engine");
	ReplayEngine& e = **made;
	for (const double speed : {1.0, 8.0, 64.0}) {
		for (const double from : {0.0, 0.5}) {
			must(e.seekFraction(from), "seek");
			(void)e.takeChanges();
			e.clock().setSpeed(speed);
			e.clock().play();
			Series tickMs, changesMs, events, changed;
			const std::uint64_t applied0 = e.stats().eventsApplied;
			std::uint64_t rebuilds = 0;
			const double pos0 = e.clock().position();
			for (int f = 0; f < 1500 && !e.clock().atEnd(); ++f) {
				const std::uint64_t before = e.stats().eventsApplied;
				const auto t0 = Clock::now();
				must(e.tick(16), "tick");
				const double a = msSince(t0);
				const auto t1 = Clock::now();
				const ChangeSet cs = e.takeChanges();
				const double b = msSince(t1);
				tickMs.add(a);
				changesMs.add(b);
				events.add(static_cast<double>(e.stats().eventsApplied - before));
				changed.add(static_cast<double>(cs.changed.size() + cs.removed.size()));
				if (cs.rebuild) ++rebuilds;
			}
			std::printf("  play %4.0fx from %3.0f%%  tick: %s\n", speed, from * 100, tickMs.str().c_str());
			std::printf("                     takeChanges: %s\n", changesMs.str().c_str());
			std::printf("                     per frame: events mean %.1f max %.0f; objects changed mean %.1f max %.0f; rebuilds %llu; played %.1f s of the warped timeline, %llu events\n", events.mean(),
				events.max(), changed.mean(), changed.max(), static_cast<unsigned long long>(rebuilds), (e.clock().position() - pos0) / 1000.0,
				static_cast<unsigned long long>(e.stats().eventsApplied - applied0));
		}
	}
}

void sectionWarp(const Made& m) {
	const auto reader = readerOf(m);
	auto made = ReplayEngine::createFromFile(reader);
	must(made, "create the engine");
	ReplayEngine& e = **made;
	WarpConfig off = e.config().warp;
	off.idleCompression = false;
	off.adaptive = false;
	WarpConfig idle = e.config().warp;
	WarpConfig adaptive = idle;
	adaptive.adaptive = true;
	Series a, b, c;
	for (int i = 0; i < 20; ++i) {
		auto t0 = Clock::now();
		e.setWarpConfig(off);
		a.add(msSince(t0));
		t0 = Clock::now();
		e.setWarpConfig(idle);
		b.add(msSince(t0));
		t0 = Clock::now();
		e.setWarpConfig(adaptive);
		c.add(msSince(t0));
	}
	std::printf("  changing the warp (the position stays): none %.3f ms, idle compression %.3f ms, adaptive speed %.3f ms (best of 20: %.3f / %.3f / %.3f)\n", a.mean(), b.mean(), c.mean(),
		*std::min_element(a.v.begin(), a.v.end()), *std::min_element(b.v.begin(), b.v.end()), *std::min_element(c.v.begin(), c.v.end()));
}

// A live recording of the first session: the hub is fed what the pipeline's writer thread would hand over.
void sectionLive(const Spec& sp, const Made& m) {
	const auto reader = readerOf(m);
	auto fs = FileSession::open(reader, 0);
	must(fs, "open the session");
	std::vector<Event> events;
	must((*fs)->readEvents(0, UINT64_MAX, events), "read the events");
	auto start = (*fs)->loadKeyframe(0);
	must(start, "load the start keyframe");
	struct Kf { std::uint64_t at; TimeMs t; std::shared_ptr<const Snapshot> snap; };
	std::vector<Kf> kfs;
	for (std::size_t i = 1; i < (*fs)->keyframeCount(); ++i) {
		const KeyframeInfo k = (*fs)->keyframe(i);
		auto s = (*fs)->loadKeyframe(i);
		must(s, "load a keyframe");
		kfs.push_back(Kf{k.eventIndex, k.t, *s});
	}

#if defined(__GLIBC__) && defined(__GLIBC_PREREQ)
#if __GLIBC_PREREQ(2, 33)
	{  // what a keyframe the hub keeps really costs in memory: a copy of the level (what the pipeline hands to the tap), measured on the heap
		const State level = State::fromSnapshot(**start);
		const std::size_t before = mallinfo2().uordblks;
		auto copy = std::make_shared<const Snapshot>(level.toSnapshot());
		const std::size_t after = mallinfo2().uordblks;
		std::printf("  a keyframe held by the hub (%zu objects): %.2f MB on the heap = %.0f bytes per object (the hub's own estimate, 160 bytes per object, is about twice that)\n", copy->objects.size(),
			static_cast<double>(after - before) / 1048576.0, static_cast<double>(after - before) / static_cast<double>(copy->objects.size()));
	}
#endif
#endif

	// ingest: the writer thread's side
	auto hub = std::make_shared<LiveHub>(std::uint64_t{4} << 30);
	hub->onAttach({});
	hub->onSession(0);
	std::size_t nextKf = 0;
	const auto t0 = Clock::now();
	for (std::size_t i = 0; i < events.size(); ++i) {
		hub->onEvent(events[i]);
		if (i == 0) hub->onKeyframe(0, KeyframeReason::SessionStart, *start);
		while (nextKf < kfs.size() && kfs[nextKf].at == i + 1) {
			hub->onKeyframe(kfs[nextKf].t, KeyframeReason::Interval, kfs[nextKf].snap);
			++nextKf;
		}
	}
	const double ingestMs = msSince(t0);
	const LiveHub::Status st = hub->status();
	std::printf("  live hub: %zu events + %zu keyframes ingested in %.2f ms (%.0f ns per event); it holds %.1f MB by its own estimate (the default bound is 256 MB)\n", events.size(), kfs.size() + 1,
		ingestMs, ingestMs * 1e6 / static_cast<double>(events.size()), static_cast<double>(st.approxBytes) / 1048576.0);

	// reading the live session like a file session
	{
		auto live = hub->session();
		std::vector<Event> back;
		const auto t1 = Clock::now();
		must(live->readEvents(0, UINT64_MAX, back), "read live events");
		const double ms = msSince(t1);
		std::printf("  live session read back: %zu events in %.2f ms (%.0f ns per event)\n", back.size(), ms, ms * 1e6 / static_cast<double>(back.size()));
	}

	// following it: an engine over the live session takes in what arrives. The first half is there, the rest arrives in batches.
	{
		auto hub2 = std::make_shared<LiveHub>(std::uint64_t{4} << 30);
		hub2->onAttach({});
		hub2->onSession(0);
		const std::size_t half = events.size() / 2;
		std::size_t kf2 = 0;
		auto feed = [&](std::size_t from, std::size_t to) {
			for (std::size_t i = from; i < to; ++i) {
				hub2->onEvent(events[i]);
				if (i == 0) hub2->onKeyframe(0, KeyframeReason::SessionStart, *start);
				while (kf2 < kfs.size() && kfs[kf2].at == i + 1) {
					hub2->onKeyframe(kfs[kf2].t, KeyframeReason::Interval, kfs[kf2].snap);
					++kf2;
				}
			}
		};
		feed(0, half);
		const auto t2 = Clock::now();
		auto e = ReplayEngine::create({hub2->session()});
		const double openMs = msSince(t2);
		must(e, "create the engine over the hub");
		Series forced, plain;
		const std::size_t batch = 200;
		for (std::size_t at = half; at + batch <= events.size() && at < half + 40 * batch; at += batch) {
			feed(at, at + batch);
			const auto t3 = Clock::now();
			auto r = (*e)->refresh(true);
			forced.add(msSince(t3));
			must(r, "refresh");
			feed(at, at);  // (nothing new: the cost of looking)
			const auto t4 = Clock::now();
			auto r2 = (*e)->refresh(false);
			plain.add(msSince(t4));
			must(r2, "refresh");
		}
		std::printf("  following a live session of %zu events: open %.1f ms; refresh(force) after %zu new events: %s\n", half, openMs, batch, forced.str().c_str());
		std::printf("                                          refresh when nothing is new:     %s\n", plain.str().c_str());
	}
	(void)sp;
}

} // namespace

int main() {
	std::printf("Phase 4 replay-engine benchmark (in-memory file; run on your machine for real numbers)\n");
	const Spec specs[] = {
		{"a level that starts with 1,000 objects, 20k edits", 1000, 1, 20000, 2000},
		{"a level that starts with 50,000 objects, 2 sessions of 20k edits", 50000, 2, 20000, 2000},
		{"a level that starts with 200,000 objects, 6k edits", 200000, 1, 6000, 2000},
	};
	for (const Spec& sp : specs) {
		std::printf("\n== %s\n", sp.label);
		const Made m = generate(sp, 42);
		std::printf("  recording: %llu events, %llu keyframes, %.1f MB on disk, %zu objects at the end (generated in %.1f s)\n", static_cast<unsigned long long>(m.events),
			static_cast<unsigned long long>(m.keyframes), static_cast<double>(m.bytes) / 1048576.0, m.objectsAtEnd, m.generateMs / 1000.0);
		sectionOpen(sp, m);
		sectionSeeks(m);
		sectionSeekParts(m);
		sectionPlay(m);
		sectionWarp(m);
		if (sp.sessions == 1 || sp.objects == 50000) sectionLive(sp, m);
	}
	return 0;
}
