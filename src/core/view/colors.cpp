#include "core/view/colors.hpp"

#include <charconv>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ltl::view {

namespace {

constexpr std::uint32_t kP1 = 1005, kP2 = 1006, kLightBackground = 1007;

struct Entry {
	std::uint32_t channel = 0;
	Rgb rgb;
	bool hasRgb = false;
	int player = -1;
	std::uint32_t copyFrom = 0;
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

std::uint8_t byteOf(long long v) { return static_cast<std::uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); }

// "1_40_2_125_3_255_..." -> Entry. False when the entry names no channel.
bool parseEntry(std::string_view s, Entry& e) {
	std::vector<std::string_view> parts;
	std::size_t from = 0;
	while (from <= s.size()) {
		const std::size_t at = s.find('_', from);
		if (at == std::string_view::npos) {
			parts.push_back(s.substr(from));
			break;
		}
		parts.push_back(s.substr(from, at - from));
		from = at + 1;
	}
	bool haveChannel = false;
	for (std::size_t i = 0; i + 1 < parts.size(); i += 2) {
		long long key = 0, value = 0;
		if (!parseInt(parts[i], key) || !parseInt(parts[i + 1], value)) continue;
		switch (key) {
			case 1: e.rgb.r = byteOf(value); e.hasRgb = true; break;
			case 2: e.rgb.g = byteOf(value); e.hasRgb = true; break;
			case 3: e.rgb.b = byteOf(value); e.hasRgb = true; break;
			case 4: e.player = static_cast<int>(value); break;
			case 6:
				if (value >= 0 && value < static_cast<long long>(ColorTable::kChannels)) {
					e.channel = static_cast<std::uint32_t>(value);
					haveChannel = true;
				}
				break;
			case 9:
				if (value > 0 && value < static_cast<long long>(ColorTable::kChannels)) e.copyFrom = static_cast<std::uint32_t>(value);
				break;
			default: break;
		}
	}
	return haveChannel;
}

void parseList(std::string_view list, std::vector<Entry>& out) {
	std::size_t from = 0;
	while (from < list.size()) {
		std::size_t at = list.find('|', from);
		if (at == std::string_view::npos) at = list.size();
		Entry e;
		if (at > from && parseEntry(list.substr(from, at - from), e)) out.push_back(e);
		from = at + 1;
	}
}

std::uint8_t mix(std::uint8_t a, std::uint8_t b, double t) {
	return static_cast<std::uint8_t>(static_cast<double>(a) + (static_cast<double>(b) - static_cast<double>(a)) * t + 0.5);
}

} // namespace

ColorTable::ColorTable() {
	rgb_.fill(Rgb{});
	rgb_[1000] = Rgb{40, 125, 255};   // background
	rgb_[1001] = Rgb{0, 102, 255};    // ground 1
	rgb_[1002] = Rgb{255, 255, 255};  // line
	rgb_[1003] = Rgb{255, 255, 255};  // 3D line
	rgb_[1004] = Rgb{255, 255, 255};  // object
	rgb_[kP1] = Rgb{125, 255, 0};     // player 1
	rgb_[kP2] = Rgb{0, 255, 255};     // player 2
	rgb_[kLightBackground] = Rgb{mix(40, 255, 0.3), mix(125, 255, 0.3), mix(255, 255, 0.3)};
	rgb_[1009] = Rgb{0, 102, 255};    // ground 2
	rgb_[1010] = Rgb{0, 0, 0};        // black
	rgb_[1011] = Rgb{255, 255, 255};  // white
	rgb_[1012] = Rgb{255, 255, 255};  // lighter
}

void ColorTable::load(const std::map<std::string, std::string>& levelSettings) {
	*this = ColorTable();
	std::vector<Entry> entries;
	// kS29..kS37: one special channel each; kS38: the list of all channels (read last, so it wins)
	for (int k = 29; k <= 37; ++k) {
		const auto it = levelSettings.find("kS" + std::to_string(k));
		if (it != levelSettings.end()) parseList(it->second, entries);
	}
	{
		const auto it = levelSettings.find("kS38");
		if (it != levelSettings.end()) parseList(it->second, entries);
	}
	std::unordered_map<std::uint32_t, Entry> byChannel;
	for (const Entry& e : entries) byChannel[e.channel] = e;

	// the colour of a channel: its player colour, the colour it copies, or its own (copy chains are cut after 8 links)
	const std::array<Rgb, kChannels> defaults = rgb_;
	auto resolveOne = [&](auto&& self, std::uint32_t channel, int depth) -> Rgb {
		const auto it = byChannel.find(channel);
		if (it == byChannel.end()) return defaults[channel];
		const Entry& e = it->second;
		if (e.player == 1) return defaults[kP1];
		if (e.player == 2) return defaults[kP2];
		if (e.copyFrom != 0 && e.copyFrom != channel && depth < 8) return self(self, e.copyFrom, depth + 1);
		return e.hasRgb ? e.rgb : defaults[channel];
	};
	for (const auto& [channel, e] : byChannel) {
		(void)e;
		rgb_[channel] = resolveOne(resolveOne, channel, 0);
	}
	// the light background follows the background unless the level sets it
	if (byChannel.find(kLightBackground) == byChannel.end()) {
		const Rgb bg = rgb_[kBackground];
		rgb_[kLightBackground] = Rgb{mix(bg.r, 255, 0.3), mix(bg.g, 255, 0.3), mix(bg.b, 255, 0.3)};
	}
}

std::uint64_t ColorTable::fingerprint() const {
	std::uint64_t h = 1469598103934665603ull;
	for (const Rgb& c : rgb_) {
		for (const std::uint8_t byte : {c.r, c.g, c.b}) {
			h ^= byte;
			h *= 1099511628211ull;
		}
	}
	return h;
}

} // namespace ltl::view
