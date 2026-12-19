#include "core/view/look.hpp"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string_view>

namespace ltl::view {

namespace {

// The save-string keys this reads out of a record's generic properties.
constexpr std::uint32_t kText = 31, kBaseHsvOn = 41, kDetailHsvOn = 42, kBaseHsv = 43, kDetailHsv = 44, kNoGlow = 96,
                        kWarpX = 131, kWarpY = 132;
constexpr std::uint32_t kLighterChannel = 1012;

const gdtl::PropValue* find(const gdtl::ObjectRecord& r, std::uint32_t key) {
	for (const gdtl::Prop& p : r.props)
		if (p.key == key) return &p.value;
	return nullptr;
}

double numberOf(const gdtl::PropValue* v, double fallback) {
	if (!v) return fallback;
	if (const auto* i = std::get_if<std::int64_t>(v)) return static_cast<double>(*i);
	if (const auto* f = std::get_if<float>(v)) return std::isfinite(*f) ? static_cast<double>(*f) : fallback;
	if (const auto* s = std::get_if<std::string>(v)) {
		char* end = nullptr;
		const double d = std::strtod(s->c_str(), &end);
		return !s->empty() && end == s->c_str() + s->size() && std::isfinite(d) ? d : fallback;
	}
	return fallback;
}

const std::string* textOf(const gdtl::ObjectRecord& r, std::uint32_t key) {
	const gdtl::PropValue* v = find(r, key);
	return v ? std::get_if<std::string>(v) : nullptr;
}

Paint paintOf(std::uint32_t channel, const gdtl::ObjectRecord& rec, const ColorTable& colors, std::uint32_t hsvOn, std::uint32_t hsvKey) {
	Paint p;
	if (channel != 0 && channel < ColorTable::kChannels) {
		const Channel c = colors.channel(channel);
		p.color = c.rgb;
		p.alpha = c.alpha;
		p.blend = c.blending;
		p.tint = true;
	}
	if (p.tint && numberOf(find(rec, hsvOn), 0.0) != 0.0) {
		if (const std::string* s = textOf(rec, hsvKey)) p.color = colors.shift(p.color, parseHsv(*s));
	}
	return p;
}

std::uint32_t channelOfInt(const std::map<std::string, std::string>& m, const char* key) {
	const auto it = m.find(key);
	if (it == m.end()) return 0;
	std::uint32_t v = 0;
	const auto r = std::from_chars(it->second.data(), it->second.data() + it->second.size(), v);
	return r.ec == std::errc{} ? v : 0;
}

} // namespace

Look lookOf(const gdtl::ObjectRecord& rec, const ColorTable& colors, const ObjectTraits& traits) {
	Look look;
	const std::uint32_t baseChannel = rec.colorBase != 0 ? rec.colorBase : traits.defaultBase;
	const std::uint32_t detailChannel = rec.colorDetail != 0 ? rec.colorDetail : traits.defaultDetail;
	look.base = paintOf(baseChannel, rec, colors, kBaseHsvOn, kBaseHsv);
	look.detail = paintOf(detailChannel, rec, colors, kDetailHsvOn, kDetailHsv);
	// "lighter": a lighter shade of whatever the base came out as
	if (detailChannel == kLighterChannel && look.base.tint) {
		const auto up = [](std::uint8_t c) { return static_cast<std::uint8_t>(c + (255 - c) / 2); };
		look.detail.color = {up(look.base.color.r), up(look.base.color.g), up(look.base.color.b)};
	}

	// glow: always additive, fades with the base colour, switched off per object
	look.glow.blend = true;
	look.glow.alpha = static_cast<std::uint8_t>(static_cast<float>(look.base.alpha) * (traits.glowOpacity < 0.0f ? 0.0f : (traits.glowOpacity > 1.0f ? 1.0f : traits.glowOpacity)) + 0.5f);
	if (numberOf(find(rec, kNoGlow), 0.0) != 0.0) look.glow.alpha = 0;
	if (!traits.glowKeepsColor) {
		if (traits.glowIsLbg) {
			look.glow.color = colors.resolve(ColorTable::kLightBackground);
			look.glow.tint = true;
		} else if (look.base.tint) {
			look.glow.color = look.base.color;
			look.glow.tint = true;
		}
	}

	look.rotationX = static_cast<float>(numberOf(find(rec, kWarpX), rec.rotation));
	look.rotationY = static_cast<float>(numberOf(find(rec, kWarpY), rec.rotation));
	look.zLayer = rec.zLayer != 0 ? rec.zLayer : (traits.defaultZLayer != 0 ? traits.defaultZLayer : 3);
	look.zOrder = rec.zOrder != 0 ? rec.zOrder : traits.defaultZOrder;
	if (rec.key == kTextObjectKey) {
		if (const std::string* s = textOf(rec, kText)) {
			std::string decoded = decodeBase64(*s);
			if (!decoded.empty()) look.text = std::make_shared<const std::string>(std::move(decoded));
		}
	}
	return look;
}

std::string decodeBase64(std::string_view in) {
	std::string out;
	std::uint32_t bits = 0;
	int have = 0;
	for (const char c : in) {
		int v = -1;
		if (c >= 'A' && c <= 'Z') v = c - 'A';
		else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
		else if (c >= '0' && c <= '9') v = c - '0' + 52;
		else if (c == '-' || c == '+') v = 62;
		else if (c == '_' || c == '/') v = 63;
		else break;
		bits = (bits << 6) | static_cast<std::uint32_t>(v);
		have += 6;
		if (have >= 8) {
			have -= 8;
			out.push_back(static_cast<char>((bits >> have) & 0xFF));
		}
	}
	return out;
}

LevelArt levelArt(const std::map<std::string, std::string>& settings) {
	LevelArt art;
	const auto pick = [&](const char* key, int fallback, int hi) {
		const std::uint32_t v = channelOfInt(settings, key);
		return v >= 1 && v <= static_cast<std::uint32_t>(hi) ? static_cast<int>(v) : fallback;
	};
	art.background = pick("kA6", 1, 59);
	art.ground = pick("kA7", 1, 22);
	art.line = pick("kA17", 1, 3);
	art.font = pick("kA18", 0, 59);
	return art;
}

} // namespace ltl::view
