// Pure logic: change highlights (design sec. 6.7). No GD headers.
// An object that was created, pasted, duplicated, changed or deleted in the recording lights up for a moment so the viewer sees
// WHAT is being done, not only that something moves. The tracker keeps a short list of recent changes (real time, not recording
// time: at 64x the same object may light up every frame) and turns it into coloured quads for the port each frame.
//   * created green, pasted blue, duplicated violet, modified amber, deleted red (a ghost where it was)
//   * only changes near the view are kept, at most maxActive of them (the nearest to the camera when there are more). At most
//     maxScan entries of a change set are looked at: a longer list is sampled evenly over its length (a big paste still lights up
//     where it is), except that a mass TRANSFORM (a longer list of changes that are not creations) is not highlighted at all
//   * a quad is never smaller than minPx on screen, so highlights stay visible when the level is zoomed far out
//   * a seek or a jump across a session does not light anything up (note() with a rebuild clears the list)
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include "core/gdtl/state.hpp"
#include "core/replay/changes.hpp"
#include "core/view/geometry.hpp"
#include "core/view/metrics.hpp"
#include "core/view/port.hpp"

namespace ltl::view {

struct HighlightConfig {
	bool enabled = true;
	double durationMs = 700.0;
	std::size_t maxActive = 400;
	double minPx = 4.0;
	double peakAlpha = 0.8;
	std::size_t maxScan = 1600;
};

enum class HighlightKind : std::uint8_t { Created, Pasted, Duplicated, Modified, Removed };

Rgb highlightColor(HighlightKind kind);

class HighlightTracker {
public:
	explicit HighlightTracker(const HighlightConfig& cfg = HighlightConfig{}) : cfg_(cfg) {}

	void setConfig(const HighlightConfig& cfg);
	const HighlightConfig& config() const { return cfg_; }

	// Notes what one frame changed. `st` holds the new records of the changed objects.
	void note(const replay::ChangeSet& cs, const gdtl::State& st, const IObjectMetrics& metrics, double nowMs, const Rect& relevant, Vec2 centre);
	void clear() { entries_.clear(); }
	// This frame's quads (replaces the contents of `out`); entries that have faded are dropped.
	void emit(double nowMs, double zoom, std::vector<HighlightQuad>& out);

	std::size_t active() const { return entries_.size(); }

private:
	struct Entry {
		gdtl::ObjectId rid = 0;
		HighlightKind kind = HighlightKind::Modified;
		double startMs = 0;
		double x = 0, y = 0, w = 0, h = 0, rotation = 0;
	};
	static bool makeEntry(const gdtl::ObjectRecord& rec, HighlightKind kind, const IObjectMetrics& metrics, double nowMs, Entry& out);

	HighlightConfig cfg_;
	std::vector<Entry> entries_;  // oldest first
};

} // namespace ltl::view
