#include "core/view/colors.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <unordered_map>
#include <vector>

namespace ltl::view {

namespace {

constexpr std::uint32_t kP1 = 1005, kP2 = 1006;

struct Entry {
	std::uint32_t channel = 0;
	Rgb rgb;
	bool hasRgb = false;
	int player = -1;
	std::uint32_t copyFrom = 0;
	std::uint8_t alpha = 255;
	bool blending = false;
	bool copyAlpha = false;
	Hsv hsv;
};

bool parseInt(std::string_view s, long long& out) {
	if (s.empty()) return false;
	const char* first = s.data();
	const char* last = s.data() + s.size();
	long long v = 0;
	const auto r = std::from_chars(first, last, v);
	if (r.ec != std::errc{} || r.ptr != last) return false;
	out = v;
	return true;
}

// strtod rather than from_chars: not every standard library we build with has the floating point overload
bool parseNumber(std::string_view s, float& out) {
	if (s.empty() || s.size() > 31) return false;
	const std::string copy(s);
	char* end = nullptr;
	const double v = std::strtod(copy.c_str(), &end);
	if (end != copy.c_str() + copy.size() || !std::isfinite(v)) return false;
	out = static_cast<float>(v);
	return true;
}

std::vector<std::string_view> split(std::string_view s, char at) {
	std::vector<std::string_view> parts;
	std::size_t from = 0;
	while (from <= s.size()) {
		const std::size_t next = s.find(at, from);
		if (next == std::string_view::npos) {
			parts.push_back(s.substr(from));
			break;
		}
		parts.push_back(s.substr(from, next - from));
		from = next + 1;
	}
	return parts;
}

std::uint8_t byteOf(long long v) { return static_cast<std::uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); }

// "1_40_2_125_3_255_..." -> Entry. False when the entry names no channel.
bool parseEntry(std::string_view s, Entry& e) {
	const std::vector<std::string_view> parts = split(s, '_');
	bool haveChannel = false;
	for (std::size_t i = 0; i + 1 < parts.size(); i += 2) {
		long long key = 0, value = 0;
		if (!parseInt(parts[i], key)) continue;
		if (key == 7) {
			float a = 1.0f;
			if (parseNumber(parts[i + 1], a)) e.alpha = static_cast<std::uint8_t>(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f);
			continue;
		}
		if (key == 10) {
			e.hsv = parseHsv(parts[i + 1]);
			continue;
		}
		if (!parseInt(parts[i + 1], value)) continue;
		switch (key) {
			case 1: e.rgb.r = byteOf(value); e.hasRgb = true; break;
			case 2: e.rgb.g = byteOf(value); e.hasRgb = true; break;
			case 3: e.rgb.b = byteOf(value); e.hasRgb = true; break;
			case 4: e.player = static_cast<int>(value); break;
			case 5: e.blending = value != 0; break;
			case 6:
				if (value >= 0 && value < static_cast<long long>(ColorTable::kChannels)) {
					e.channel = static_cast<std::uint32_t>(value);
					haveChannel = true;
				}
				break;
			case 9:
				if (value > 0 && value < static_cast<long long>(ColorTable::kChannels)) e.copyFrom = static_cast<std::uint32_t>(value);
				break;
			case 17: e.copyAlpha = value != 0; break;
			default: break;
		}
	}
	return haveChannel;
}

void parseList(std::string_view list, std::vector<Entry>& out) {
	for (const std::string_view part : split(list, '|')) {
		Entry e;
		if (!part.empty() && parseEntry(part, e)) out.push_back(e);
	}
}

std::uint8_t mix(std::uint8_t from, std::uint8_t to, double t) {
	return static_cast<std::uint8_t>(static_cast<double>(from) + (static_cast<double>(to) - static_cast<double>(from)) * t + 0.5);
}

} // namespace

Hsv parseHsv(std::string_view text) {
	const std::vector<std::string_view> p = split(text, 'a');
	Hsv out;
	if (p.size() < 3) return out;
	float h = 0, s = 1, v = 1;
	if (!parseNumber(p[0], h) || !parseNumber(p[1], s) || !parseNumber(p[2], v)) return out;
	out.h = h;
	out.s = s;
	out.v = v;
	out.addS = p.size() > 3 && p[3] == "1";
	out.addV = p.size() > 4 && p[4] == "1";
	return out;
}

Rgb shiftHsv(Rgb c, const Hsv& shift) {
	const float r = c.r / 255.0f, g = c.g / 255.0f, b = c.b / 255.0f;
	const float hi = (std::max)({r, g, b}), lo = (std::min)({r, g, b}), d = hi - lo;
	float h = 0.0f;
	if (d > 0.0f) {
		if (hi == r) h = 60.0f * std::fmod((g - b) / d, 6.0f);
		else if (hi == g) h = 60.0f * ((b - r) / d + 2.0f);
		else h = 60.0f * ((r - g) / d + 4.0f);
	}
	float s = hi > 0.0f ? d / hi : 0.0f, v = hi;
	h = std::fmod(h + shift.h, 360.0f);
	if (h < 0.0f) h += 360.0f;
	s = std::clamp(shift.addS ? s + shift.s : s * shift.s, 0.0f, 1.0f);
	v = std::clamp(shift.addV ? v + shift.v : v * shift.v, 0.0f, 1.0f);
	const float chroma = v * s;
	const float x = chroma * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
	const float m = v - chroma;
	float rr = 0, gg = 0, bb = 0;
	switch (static_cast<int>(h / 60.0f) % 6) {
		case 0: rr = chroma; gg = x; break;
		case 1: rr = x; gg = chroma; break;
		case 2: gg = chroma; bb = x; break;
		case 3: gg = x; bb = chroma; break;
		case 4: rr = x; bb = chroma; break;
		default: rr = chroma; bb = x; break;
	}
	const auto byte = [](float f) { return static_cast<std::uint8_t>(std::clamp(f * 255.0f + 0.5f, 0.0f, 255.0f)); };
	return {byte(rr + m), byte(gg + m), byte(bb + m)};
}

ColorTable::ColorTable() {
	channels_.fill(Channel{});
	const auto set = [this](std::uint32_t id, Rgb rgb) { channels_[id].rgb = rgb; };
	set(1000, {40, 125, 255});   // background
	set(1001, {0, 102, 255});    // ground 1
	set(1002, {255, 255, 255});  // line
	set(1003, {255, 255, 255});  // 3D line
	set(1004, {255, 255, 255});  // object
	set(kP1, {125, 255, 0});
	set(kP2, {0, 255, 255});
	set(1009, {0, 102, 255});    // ground 2
	set(1010, {0, 0, 0});        // black
	set(1011, {255, 255, 255});  // white
	set(1012, {255, 255, 255});  // lighter
	// LBG of the default background (see load)
	set(kLightBackground, shiftHsv({40, 125, 255}, Hsv{0.0f, -0.2f, 0.0f, true, true}));
}

void ColorTable::load(const std::map<std::string, std::string>& levelSettings, const ColorEnvironment& env) {
	*this = ColorTable();
	hsv_ = env.hsv;
	channels_[kP1].rgb = env.player1;
	channels_[kP2].rgb = env.player2;
	std::vector<Entry> entries;
	// kS29..kS37: one special channel each; kS38: the list of all channels (read last, so it wins)
	for (int k = 29; k <= 37; ++k) {
		const auto it = levelSettings.find("kS" + std::to_string(k));
		if (it != levelSettings.end()) parseList(it->second, entries);
	}
	if (const auto it = levelSettings.find("kS38"); it != levelSettings.end()) parseList(it->second, entries);

	std::unordered_map<std::uint32_t, Entry> byChannel;
	for (const Entry& e : entries) byChannel[e.channel] = e;

	// the colour of a channel: its player colour, the colour it copies (shifted), or its own (copy chains are cut after 8 links)
	const std::array<Channel, kChannels> defaults = channels_;
	auto resolveOne = [&](auto&& self, std::uint32_t id, int depth) -> Channel {
		const auto it = byChannel.find(id);
		if (it == byChannel.end()) return defaults[id];
		const Entry& e = it->second;
		Channel out = defaults[id];
		out.alpha = e.alpha;
		out.blending = e.blending;
		if (e.player == 1) out.rgb = defaults[kP1].rgb;
		else if (e.player == 2) out.rgb = defaults[kP2].rgb;
		else if (e.copyFrom != 0 && e.copyFrom != id && depth < 8) {
			const Channel src = self(self, e.copyFrom, depth + 1);
			out.rgb = shift(src.rgb, e.hsv);
			if (e.copyAlpha) out.alpha = src.alpha;
		} else if (e.hasRgb) out.rgb = e.rgb;
		return out;
	};
	for (const auto& entry : byChannel) channels_[entry.first] = resolveOne(resolveOne, entry.first, 0);

	// The light background is derived, as in the game: the background with 0.2 less saturation, mixed towards player 1 the
	// darker the background is. A level header that names channel 1007 is taken at its word.
	if (byChannel.find(kLightBackground) == byChannel.end()) {
		const Rgb bg = channels_[kBackground].rgb;
		const Rgb light = shift(bg, Hsv{0.0f, -0.2f, 0.0f, true, true});
		const double v = (std::max)({bg.r, bg.g, bg.b}) / 255.0;
		const Rgb p1 = channels_[kP1].rgb;
		channels_[kLightBackground].rgb = Rgb{mix(p1.r, light.r, v), mix(p1.g, light.g, v), mix(p1.b, light.b, v)};
	}
}

std::uint64_t ColorTable::fingerprint() const {
	std::uint64_t h = 1469598103934665603ull;
	for (const Channel& c : channels_) {
		for (const std::uint8_t byte : {c.rgb.r, c.rgb.g, c.rgb.b, c.alpha, static_cast<std::uint8_t>(c.blending)}) {
			h ^= byte;
			h *= 1099511628211ull;
		}
	}
	return h;
}

} // namespace ltl::view
