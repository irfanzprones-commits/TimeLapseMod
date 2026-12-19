// Pure logic: what a video export can be asked for, and the FFmpeg command line that does it. No GD headers.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ltl::video {

enum class Codec : std::uint8_t { H264, H265, Vp9, Av1, H264Nvenc, H264Amf, H264Qsv, kCount };
enum class Preset : std::uint8_t { Ultrafast, Veryfast, Medium, Slow, kCount };

inline constexpr std::uint64_t kToEnd = ~0ull;
struct TimeRange {
	std::uint64_t fromMs = 0, toMs = kToEnd;  // recording time, as the viewer shows it
	bool operator==(const TimeRange&) const = default;
};

// "83", "1:23", "1:02:03", "1:23.5". Nothing when it is not a time.
std::optional<std::uint64_t> parseClock(std::string_view text);

struct ParsedRanges {
	std::vector<TimeRange> ranges;  // sorted, overlaps merged; empty = the whole recording
	std::string error;              // one line; empty when the text was understood
};
// "0:34-1:23, 2:00-" - pieces to KEEP, separated by ',' or ';'. The dash may be '-' or an en / em dash; a missing start
// means the beginning and a missing end means the end.
ParsedRanges parseRanges(std::string_view text);

struct Dimensions {
	int width = 1920, height = 1080;
	bool operator==(const Dimensions&) const = default;
};
// The frame size: `limit`, or, for an area of the level with the aspect `areaAspect` (width / height, 0 = none), the largest
// size of that aspect inside `limit`. Both sides are even (the common pixel formats need that).
Dimensions outputSize(Dimensions limit, double areaAspect);

struct EncodeSpec {
	Codec codec = Codec::H264;
	Preset preset = Preset::Medium;
	int quality = 18;  // CRF / CQ / QP, lower is better
	Dimensions size;
	int fps = 60;
};
// The arguments after "ffmpeg": raw RGBA frames on standard input, bottom row first, into `output`.
std::vector<std::string> ffmpegArgs(const EncodeSpec& spec, const std::string& output);
std::string_view containerOf(Codec codec);  // the file extension, without the dot
// A file name from a level name: no characters Windows refuses, never empty.
std::string safeFileName(std::string_view name);

} // namespace ltl::video
