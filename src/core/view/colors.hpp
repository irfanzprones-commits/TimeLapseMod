// Pure logic: the colour channels of a level, read from the header the recording keeps. No GD headers.
//
// GD stores the level's colour channels in the header as text: kS38 holds one entry per channel (entries separated by '|'),
// and kS29..kS37 hold the special channels one by one. An entry is "key_value_key_value_...": 1/2/3 = red/green/blue,
// 4 = player colour (-1 none, 1 = player 1, 2 = player 2), 5 = blending, 6 = the channel id, 7 = opacity,
// 9 = "copy the colour of this channel", 10 = the HSV shift applied to the copy, 17 = copy the opacity too.
// Channel 0 ("the object's own default"), unknown channels and channels without a colour are white.
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace ltl::view {

struct Rgb {
	std::uint8_t r = 255, g = 255, b = 255;
	bool operator==(const Rgb&) const = default;
};

// GD's HSV shift, "h a s a v a sChecked a vChecked". A checked saturation / value is added, an unchecked one multiplies.
struct Hsv {
	float h = 0.0f, s = 1.0f, v = 1.0f;
	bool addS = false, addV = false;
	bool identity() const { return h == 0.0f && s == (addS ? 0.0f : 1.0f) && v == (addV ? 0.0f : 1.0f); }
};
Hsv parseHsv(std::string_view text);  // anything unreadable gives the identity shift
using HsvFn = Rgb (*)(Rgb, const Hsv&);
Rgb shiftHsv(Rgb colour, const Hsv& shift);

struct Channel {
	Rgb rgb;
	std::uint8_t alpha = 255;
	bool blending = false;
};

// What the level header does not say: the colours of the player who is watching, and (optionally) the game's own HSV code.
struct ColorEnvironment {
	Rgb player1{125, 255, 0};
	Rgb player2{0, 255, 255};
	HsvFn hsv = nullptr;  // null: shiftHsv
};

class ColorTable {
public:
	static constexpr std::uint32_t kChannels = 1013;  // channels 0..1012 (1000..1012 are the special ones)
	static constexpr std::uint32_t kBackground = 1000;
	static constexpr std::uint32_t kLightBackground = 1007;

	ColorTable();  // GD's default colours for the special channels, everything else white
	// Replaces the table with what the level header (a recording's `settings`) says. Malformed entries are skipped.
	void load(const std::map<std::string, std::string>& levelSettings, const ColorEnvironment& env = {});

	Channel channel(std::uint32_t id) const { return id < kChannels ? channels_[id] : Channel{}; }
	Rgb resolve(std::uint32_t id) const { return channel(id).rgb; }
	Rgb background() const { return channels_[kBackground].rgb; }
	Rgb shift(Rgb colour, const Hsv& s) const { return s.identity() ? colour : (hsv_ ? hsv_ : &shiftHsv)(colour, s); }
	// Equal fingerprints mean equal tables (FNV-1a over colours, opacities and blending).
	std::uint64_t fingerprint() const;

private:
	std::array<Channel, kChannels> channels_;
	HsvFn hsv_ = nullptr;
};

} // namespace ltl::view
