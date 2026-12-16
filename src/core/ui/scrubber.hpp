// Pure logic: what the time line of the viewer shows (marks for bookmarks and session starts, an activity profile) and how a
// point on it maps to a position. No GD headers.
//
// The time line is the WARPED timeline of the engine (idle stretches are short on it, see replay/warp.hpp), so a pixel is a
// stretch of playing time. Everything here is built once per timeline and track width, not per frame: the host asks
// stampOf() each frame (a few numbers compared) and rebuilds only when it changed.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "core/replay/timeline.hpp"
#include "core/replay/warp.hpp"

namespace ltl::ui {

struct ScrubberConfig {
	double minTickGapPt = 5.0;   // bookmarks closer than this are one mark with a count
	double columnPt = 2.0;       // width of a column of the activity profile
	std::size_t maxColumns = 400;
};

struct BookmarkMark {
	double x = 0.0;              // points from the left end of the track
	std::uint64_t rt = 0;        // recording time of the first bookmark of the mark
	std::string label;           // the first bookmark's label ("12 bookmarks" for a cluster)
	std::uint32_t count = 1;
	bool operator==(const BookmarkMark&) const = default;
};

struct ScrubberModel {
	double width = 0.0;                        // the track width this was built for
	double totalWarped = 0.0;
	std::uint64_t totalRecording = 0;
	std::vector<BookmarkMark> bookmarks;
	std::vector<double> sessionStarts;         // x of every session start but the first
	std::vector<std::uint8_t> activity;        // per column of columnPt: 0 = idle .. 255 = the busiest pace of the recording
	double columnWidth = 0.0;                  // width of one column in points
	bool empty() const { return totalWarped <= 0.0; }
};

// A cheap fingerprint of "has the timeline or the warp changed": the host rebuilds the model when it differs.
struct ScrubberStamp {
	std::uint64_t totalRecording = 0;
	double totalWarped = 0.0;
	std::size_t bookmarks = 0, sessions = 0, density = 0;
	double width = 0.0;
	bool operator==(const ScrubberStamp&) const = default;
};
ScrubberStamp stampOf(const replay::Timeline& tl, const replay::TimeWarp& warp, double trackWidth);

ScrubberModel buildScrubber(const replay::Timeline& tl, const replay::TimeWarp& warp, double trackWidth, const ScrubberConfig& cfg = {});

// 0..1 of the track for an x in points from its left end (clamped; NaN gives 0), and back.
double fractionAtX(double x, double width);
double xAtFraction(double fraction, double width);

// The bookmark mark within `tolerancePt` of x (the nearest), or nullptr.
const BookmarkMark* markAt(const ScrubberModel& m, double x, double tolerancePt);

// What the pointer shows when it rests on the time line: "12:34 / 1:02:03", plus " - <label>" over a bookmark.
std::string hoverText(const ScrubberModel& m, const replay::TimeWarp& warp, double x, double bookmarkTolerancePt = 4.0);

// Recording time of the next / previous bookmark relative to `rt`, if there is one. Previous skips a bookmark that is less than
// `graceMs` behind (so pressing it right after arriving at a bookmark goes on to the one before).
bool nextBookmark(const replay::Timeline& tl, std::uint64_t rt, std::uint64_t& out);
bool previousBookmark(const replay::Timeline& tl, std::uint64_t rt, std::uint64_t& out, std::uint64_t graceMs = 1000);

} // namespace ltl::ui
