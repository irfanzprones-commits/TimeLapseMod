#include "core/video/options.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace ltl::video {

namespace {

std::string_view trim(std::string_view s) {
	while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
	while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
	return s;
}

bool wholeNumber(std::string_view s, std::uint64_t& out) {
	if (s.empty() || s.size() > 7) return false;
	const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
	return r.ec == std::errc{} && r.ptr == s.data() + s.size();
}

// finds the dash that separates start and end; `length` gets its size in bytes
std::size_t findDash(std::string_view s, std::size_t& length) {
	for (const std::string_view dash : {std::string_view("\xE2\x80\x93"), std::string_view("\xE2\x80\x94"), std::string_view("-")}) {
		if (const std::size_t at = s.find(dash); at != std::string_view::npos) {
			length = dash.size();
			return at;
		}
	}
	return std::string_view::npos;
}

} // namespace

std::optional<std::uint64_t> parseClock(std::string_view text) {
	text = trim(text);
	std::uint64_t millis = 0;
	if (const std::size_t dot = text.find('.'); dot != std::string_view::npos) {
		std::string_view frac = text.substr(dot + 1);
		if (frac.empty() || frac.size() > 3) return std::nullopt;
		std::uint64_t f = 0;
		if (!wholeNumber(frac, f)) return std::nullopt;
		for (std::size_t i = frac.size(); i < 3; ++i) f *= 10;
		millis = f;
		text = text.substr(0, dot);
	}
	std::uint64_t seconds = 0;
	int fields = 0;
	while (true) {
		const std::size_t colon = text.find(':');
		std::uint64_t v = 0;
		if (!wholeNumber(text.substr(0, colon), v)) return std::nullopt;
		if (fields > 0 && v >= 60) return std::nullopt;
		seconds = seconds * 60 + v;
		if (++fields > 3) return std::nullopt;
		if (colon == std::string_view::npos) break;
		text = text.substr(colon + 1);
	}
	return seconds * 1000 + millis;
}

ParsedRanges parseRanges(std::string_view text) {
	ParsedRanges out;
	while (!text.empty()) {
		const std::size_t sep = text.find_first_of(",;");
		const std::string_view piece = trim(text.substr(0, sep));
		text = sep == std::string_view::npos ? std::string_view{} : text.substr(sep + 1);
		if (piece.empty()) continue;
		std::size_t length = 0;
		const std::size_t at = findDash(piece, length);
		if (at == std::string_view::npos) {
			out.error = "Use start-end, for example 0:34-1:23";
			return out;
		}
		const std::string_view from = trim(piece.substr(0, at)), to = trim(piece.substr(at + length));
		TimeRange r;
		const auto a = from.empty() ? std::optional<std::uint64_t>(0) : parseClock(from);
		const auto b = to.empty() ? std::optional<std::uint64_t>(kToEnd) : parseClock(to);
		if (!a || !b) {
			out.error = "Not a time: " + std::string(!a ? from : to);
			return out;
		}
		r.fromMs = *a;
		r.toMs = *b;
		if (r.toMs <= r.fromMs) {
			out.error = "A piece must end after it starts";
			return out;
		}
		out.ranges.push_back(r);
	}
	std::sort(out.ranges.begin(), out.ranges.end(), [](const TimeRange& x, const TimeRange& y) { return x.fromMs < y.fromMs; });
	std::vector<TimeRange> merged;
	for (const TimeRange& r : out.ranges) {
		if (!merged.empty() && r.fromMs <= merged.back().toMs) merged.back().toMs = std::max(merged.back().toMs, r.toMs);
		else merged.push_back(r);
	}
	out.ranges = std::move(merged);
	return out;
}

Dimensions outputSize(Dimensions limit, double areaAspect) {
	double w = std::max(limit.width, 16), h = std::max(limit.height, 16);
	if (areaAspect > 0.0 && std::isfinite(areaAspect)) {
		if (areaAspect > w / h) h = w / areaAspect;
		else w = h * areaAspect;
	}
	const auto even = [](double v) { return std::max(16, static_cast<int>(v / 2.0 + 0.5) * 2); };
	return {even(w), even(h)};
}

std::vector<std::string> ffmpegArgs(const EncodeSpec& spec, const std::string& output) {
	std::vector<std::string> a = {"-hide_banner", "-loglevel", "error", "-y",
		"-f", "rawvideo", "-pixel_format", "rgba",
		"-video_size", std::to_string(spec.size.width) + "x" + std::to_string(spec.size.height),
		"-framerate", std::to_string(spec.fps), "-i", "-",
		// rows come bottom row first; the colours are converted the way every player assumes for HD video (BT.709, limited range) and
		// the file says so, so that what is seen is what the replay drew
		"-vf", "vflip,scale=out_color_matrix=bt709:out_range=tv", "-an",
		"-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709", "-color_range", "tv"};
	const auto add = [&a](std::initializer_list<std::string> more) { a.insert(a.end(), more); };
	const std::string q = std::to_string(std::clamp(spec.quality, 0, 51));
	const int p = std::clamp(static_cast<int>(spec.preset), 0, 3);
	const char* x26x[] = {"ultrafast", "veryfast", "medium", "slow"};
	const char* pixels = "yuv420p";
	switch (spec.codec) {
		case Codec::H265: add({"-c:v", "libx265", "-preset", x26x[p], "-crf", q, "-tag:v", "hvc1"}); break;
		case Codec::Vp9: {
			const char* cpu[] = {"5", "4", "2", "1"};
			add({"-c:v", "libvpx-vp9", "-crf", q, "-b:v", "0", "-deadline", "good", "-cpu-used", cpu[p], "-row-mt", "1"});
			break;
		}
		case Codec::Av1: {
			const char* speed[] = {"12", "10", "8", "5"};
			add({"-c:v", "libsvtav1", "-preset", speed[p], "-crf", q});
			break;
		}
		case Codec::H264Nvenc: {
			const char* nv[] = {"p1", "p3", "p4", "p6"};
			add({"-c:v", "h264_nvenc", "-preset", nv[p], "-rc", "vbr", "-cq", q, "-b:v", "0"});
			break;
		}
		case Codec::H264Amf: {
			const char* amf[] = {"speed", "speed", "balanced", "quality"};
			add({"-c:v", "h264_amf", "-quality", amf[p], "-rc", "cqp", "-qp_i", q, "-qp_p", q});
			break;
		}
		case Codec::H264Qsv: {
			const char* qsv[] = {"veryfast", "veryfast", "medium", "slow"};
			add({"-c:v", "h264_qsv", "-preset", qsv[p], "-global_quality", q});
			pixels = "nv12";
			break;
		}
		case Codec::H264:
		case Codec::kCount: add({"-c:v", "libx264", "-preset", x26x[p], "-crf", q}); break;
	}
	add({"-pix_fmt", pixels});
	if (containerOf(spec.codec) == "mp4") add({"-movflags", "+faststart"});
	a.push_back(output);
	return a;
}

std::string_view containerOf(Codec codec) { return codec == Codec::Vp9 ? "webm" : "mp4"; }

std::string safeFileName(std::string_view name) {
	std::string out;
	for (const char c : name) {
		const auto u = static_cast<unsigned char>(c);
		if (u < 32 || std::string_view("<>:\"/\\|?*%").find(c) != std::string_view::npos) out.push_back('_');
		else out.push_back(c);
		if (out.size() >= 80) break;
	}
	// do not cut a UTF-8 character in half
	while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0x80) != 0 && name.size() > out.size() &&
	       (static_cast<unsigned char>(name[out.size()]) & 0xC0) == 0x80)
		out.pop_back();
	while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
	return out.empty() ? "level" : out;
}

} // namespace ltl::video
