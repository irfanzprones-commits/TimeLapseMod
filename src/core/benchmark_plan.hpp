// Pure logic: Phase 0 benchmark scenario plan + CSV formatting. No GD headers.
#pragma once
#include <cstdio>
#include <string>
#include <vector>
#include "core/frame_stats.hpp"

namespace ltl {

enum class Mode { Baseline, SpritesA, BoxesC };

struct Scenario {
	Mode mode = Mode::Baseline;
	int objects = 0;
	int detailLayers = 1;  // A only: 1 = main sprite, 2 = main + detail sprite per object
	bool onScreen = true;  // false = objects parked outside the view (no culling in P0)
};

inline const char* modeName(Mode m) {
	switch (m) {
		case Mode::Baseline: return "baseline";
		case Mode::SpritesA: return "A_sprites";
		case Mode::BoxesC:   return "C_boxes";
	}
	return "?";
}

inline int spriteCount(const Scenario& s) {
	switch (s.mode) {
		case Mode::Baseline: return 0;
		case Mode::SpritesA: return s.objects * s.detailLayers;
		case Mode::BoxesC:   return s.objects;
	}
	return 0;
}

inline std::string scenarioName(const Scenario& s) {
	if (s.mode == Mode::Baseline) return "baseline";
	char buf[64];
	std::snprintf(buf, sizeof buf, "%s_d%d_%d_%s", modeName(s.mode),
		s.mode == Mode::SpritesA ? s.detailLayers : 1, s.objects, s.onScreen ? "on" : "off");
	return buf;
}

// baseline first, then for each count: A(1 layer), A(2 layers), C, A(1 layer, off-screen)
inline std::vector<Scenario> buildPlan(const std::vector<int>& counts) {
	std::vector<Scenario> p;
	p.push_back({Mode::Baseline, 0, 1, true});
	for (int c : counts) {
		p.push_back({Mode::SpritesA, c, 1, true});
		p.push_back({Mode::SpritesA, c, 2, true});
		p.push_back({Mode::BoxesC,   c, 1, true});
		p.push_back({Mode::SpritesA, c, 1, false});
	}
	return p;
}

struct ResultRow {
	Scenario scenario;
	double buildMs = 0;
	Summary frame;  // frame time (dt between updates), ms
	Summary visit;  // CPU time of the replay layer's visit() incl. glFinish, ms
};

inline std::string csvHeader() {
	return "scenario,mode,objects,detail_layers,on_screen,sprites,build_ms,build_ms_per_1k_sprites,"
	       "frame_n,frame_mean_ms,frame_p50_ms,frame_p95_ms,frame_p99_ms,frame_max_ms,"
	       "visit_mean_ms,visit_p50_ms,visit_p95_ms,visit_p99_ms,visit_max_ms\n";
}

inline std::string csvRow(const ResultRow& r) {
	int sprites = spriteCount(r.scenario);
	double per1k = sprites > 0 ? r.buildMs / (sprites / 1000.0) : 0.0;
	char buf[512];
	std::snprintf(buf, sizeof buf,
		"%s,%s,%d,%d,%d,%d,%.3f,%.3f,%zu,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f\n",
		scenarioName(r.scenario).c_str(), modeName(r.scenario.mode), r.scenario.objects,
		r.scenario.detailLayers, r.scenario.onScreen ? 1 : 0, sprites, r.buildMs, per1k,
		r.frame.n, r.frame.mean, r.frame.p50, r.frame.p95, r.frame.p99, r.frame.max,
		r.visit.mean, r.visit.p50, r.visit.p95, r.visit.p99, r.visit.max);
	return buf;
}

} // namespace ltl
