// Pure logic: CRC-32 (IEEE 802.3, reflected, poly 0xEDB88320) - identical to zlib's crc32(), so
// external tools (python zlib.crc32) can verify .gdtl files. No GD headers.
#pragma once
#include <array>
#include <cstdint>
#include "core/bytes.hpp"

namespace ltl {

namespace detail {
inline constexpr std::array<std::uint32_t, 256> makeCrcTable() {
	std::array<std::uint32_t, 256> t{};
	for (std::uint32_t i = 0; i < 256; ++i) {
		std::uint32_t c = i;
		for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
		t[i] = c;
	}
	return t;
}
inline constexpr std::array<std::uint32_t, 256> kCrcTable = makeCrcTable();
} // namespace detail

// crc32(b, crc32(a)) == crc32(a ++ b). Start with seed 0.
inline std::uint32_t crc32(ByteSpan data, std::uint32_t seed = 0) {
	std::uint32_t c = ~seed;
	for (Byte b : data) c = detail::kCrcTable[(c ^ b) & 0xFFu] ^ (c >> 8);
	return ~c;
}

} // namespace ltl
