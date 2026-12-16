// Pure logic: the texts of the viewer (times, speeds, shortened names). No GD headers.
#pragma once
#include <cstdint>
#include <string>

namespace ltl::ui {

// A time as the scrubber and the controls show it: "0:07", "12:34", "1:02:03" (whole seconds, rounded down).
std::string formatClock(std::uint64_t ms);

// "0.25x", "0.5x", "1x", "16x", "64x". At most two decimals, no trailing zeros; NaN, infinity and non-positive values give "?x".
std::string formatSpeed(double speed);

// What the fit-to-duration button says: "fit 30s", "fit 2:00".
std::string formatFit(std::uint64_t targetMs);

// `s` cut to at most `maxChars` characters (code points, not bytes) with "..." at the end when something was removed.
// Input that is not valid UTF-8 is cut at byte level after the offending byte is dropped, so the result is always valid UTF-8.
// maxChars < 3 gives the first maxChars dots.
std::string ellipsize(const std::string& s, std::size_t maxChars);

// Number of code points of valid UTF-8 (invalid bytes count one each).
std::size_t codePoints(const std::string& s);

} // namespace ltl::ui
