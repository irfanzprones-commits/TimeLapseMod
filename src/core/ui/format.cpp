#include "core/ui/format.hpp"

#include <cmath>
#include <cstdio>

namespace ltl::ui {

std::string formatClock(std::uint64_t ms) {
	const std::uint64_t total = ms / 1000;
	const std::uint64_t s = total % 60;
	const std::uint64_t m = (total / 60) % 60;
	const std::uint64_t h = total / 3600;
	char buf[48];
	if (h > 0) std::snprintf(buf, sizeof buf, "%llu:%02llu:%02llu", static_cast<unsigned long long>(h), static_cast<unsigned long long>(m), static_cast<unsigned long long>(s));
	else std::snprintf(buf, sizeof buf, "%llu:%02llu", static_cast<unsigned long long>(m), static_cast<unsigned long long>(s));
	return buf;
}

std::string formatSpeed(double speed) {
	if (!(speed > 0.0) || !std::isfinite(speed)) return "?x";
	char buf[48];
	std::snprintf(buf, sizeof buf, "%.2f", speed > 99999.0 ? 99999.0 : speed);
	std::string s = buf;
	while (!s.empty() && s.back() == '0') s.pop_back();
	if (!s.empty() && s.back() == '.') s.pop_back();
	return s + "x";
}

std::string formatFit(std::uint64_t targetMs) {
	if (targetMs < 60'000) {
		char buf[32];
		std::snprintf(buf, sizeof buf, "fit %llus", static_cast<unsigned long long>(targetMs / 1000));
		return buf;
	}
	return "fit " + formatClock(targetMs);
}

namespace {

// Length of the valid UTF-8 sequence starting at s[i] (1..4), or 0 when it is not valid there.
std::size_t sequenceLength(const std::string& s, std::size_t i) {
	const auto b0 = static_cast<unsigned char>(s[i]);
	std::size_t n = 0;
	unsigned cp = 0;
	if (b0 < 0x80) return 1;
	if (b0 >= 0xC2 && b0 <= 0xDF) { n = 2; cp = b0 & 0x1F; }
	else if (b0 >= 0xE0 && b0 <= 0xEF) { n = 3; cp = b0 & 0x0F; }
	else if (b0 >= 0xF0 && b0 <= 0xF4) { n = 4; cp = b0 & 0x07; }
	else return 0;
	if (i + n > s.size()) return 0;
	for (std::size_t k = 1; k < n; ++k) {
		const auto b = static_cast<unsigned char>(s[i + k]);
		if ((b & 0xC0) != 0x80) return 0;
		cp = (cp << 6) | (b & 0x3F);
	}
	if (n == 3 && cp < 0x800) return 0;                      // overlong
	if (n == 3 && cp >= 0xD800 && cp <= 0xDFFF) return 0;    // surrogate
	if (n == 4 && (cp < 0x10000 || cp > 0x10FFFF)) return 0; // overlong / out of range
	return n;
}

} // namespace

std::size_t codePoints(const std::string& s) {
	std::size_t count = 0;
	for (std::size_t i = 0; i < s.size();) {
		const std::size_t n = sequenceLength(s, i);
		i += n == 0 ? 1 : n;
		++count;
	}
	return count;
}

std::string ellipsize(const std::string& s, std::size_t maxChars) {
	if (codePoints(s) <= maxChars) {
		// still make sure the result is valid UTF-8
		std::string ok;
		for (std::size_t i = 0; i < s.size();) {
			const std::size_t n = sequenceLength(s, i);
			if (n == 0) { ++i; continue; }
			ok.append(s, i, n);
			i += n;
		}
		return ok;
	}
	if (maxChars < 3) return std::string(maxChars, '.');
	const std::size_t keep = maxChars - 3;
	std::string out;
	std::size_t kept = 0;
	for (std::size_t i = 0; i < s.size() && kept < keep;) {
		const std::size_t n = sequenceLength(s, i);
		if (n == 0) { ++i; continue; }  // an invalid byte is dropped
		out.append(s, i, n);
		i += n;
		++kept;
	}
	return out + "...";
}

} // namespace ltl::ui
