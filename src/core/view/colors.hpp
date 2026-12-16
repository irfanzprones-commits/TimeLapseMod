// Pure logic: the colour of an object channel, read from the level header the recording keeps. No GD headers.
//
// GD stores the level's colour channels in the header as text: kS38 holds one entry per channel (entries separated by '|'),
// and kS29..kS37 hold the special channels one by one. An entry is "key_value_key_value_...": 1/2/3 = red/green/blue,
// 4 = player colour (-1 none, 1 = player 1, 2 = player 2), 6 = the channel id, 9 = "copy the colour of this channel".
// Everything else (opacity, blending, HSV, colour triggers' fade data) is ignored: the replay draws APPROXIMATE colours.
// Channel 0 ("the object's own default"), unknown channels and channels without a colour are white, which draws the
// object's sprite untinted.
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <string>

namespace ltl::view {

struct Rgb {
	std::uint8_t r = 255, g = 255, b = 255;
	bool operator==(const Rgb&) const = default;
};

class ColorTable {
public:
	static constexpr std::uint32_t kChannels = 1013;  // channels 0..1012 (1000..1012 are the special ones)
	static constexpr std::uint32_t kBackground = 1000;

	ColorTable();  // GD's default colours for the special channels, everything else white
	// Replaces the table with what the level header (a recording's `settings`) says. Malformed entries are skipped.
	void load(const std::map<std::string, std::string>& levelSettings);

	Rgb resolve(std::uint32_t channel) const { return channel < kChannels ? rgb_[channel] : Rgb{}; }
	Rgb background() const { return rgb_[kBackground]; }
	// Equal fingerprints mean equal tables (FNV-1a over the colours); used to notice that the level's colours changed.
	std::uint64_t fingerprint() const;

private:
	std::array<Rgb, kChannels> rgb_;
};

} // namespace ltl::view
