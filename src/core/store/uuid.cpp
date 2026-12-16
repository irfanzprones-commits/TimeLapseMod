#include "core/store/uuid.hpp"

#include <algorithm>
#include <chrono>
#include <random>

namespace ltl::store {

void SystemEntropy::fill(std::span<Byte> out) {
	try {
		std::random_device rd;
		for (Byte& b : out) b = static_cast<Byte>(rd() & 0xFFu);
		return;
	} catch (...) {
	}
	const auto now = std::chrono::high_resolution_clock::now().time_since_epoch().count();
	std::mt19937_64 gen(static_cast<std::uint64_t>(now) ^ 0x9E3779B97F4A7C15ull);
	for (Byte& b : out) b = static_cast<Byte>(gen() & 0xFFu);
}

Uuid makeUuidV4(IEntropy& entropy) {
	Uuid id{};
	entropy.fill(std::span<Byte>(id.data(), id.size()));
	id[6] = static_cast<Byte>((static_cast<unsigned>(id[6]) & 0x0Fu) | 0x40u);  // version 4
	id[8] = static_cast<Byte>((static_cast<unsigned>(id[8]) & 0x3Fu) | 0x80u);  // variant 10xx
	return id;
}

bool isNil(const Uuid& u) {
	return std::all_of(u.begin(), u.end(), [](Byte b) { return b == 0; });
}

std::string toString(const Uuid& u) {
	const std::string hex = toHex(ByteSpan(u.data(), u.size()));
	return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" + hex.substr(16, 4) + "-" + hex.substr(20, 12);
}

std::string shortId(const Uuid& u) { return toHex(ByteSpan(u.data(), 4)); }

std::optional<Uuid> parseUuid(std::string_view text) {
	if (text.size() != 36) return std::nullopt;
	Uuid out{};
	std::size_t nibbles = 0;
	for (std::size_t i = 0; i < text.size(); ++i) {
		const char c = text[i];
		if (i == 8 || i == 13 || i == 18 || i == 23) {
			if (c != '-') return std::nullopt;
			continue;
		}
		unsigned v;
		if (c >= '0' && c <= '9') v = static_cast<unsigned>(c - '0');
		else if (c >= 'a' && c <= 'f') v = static_cast<unsigned>(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F') v = static_cast<unsigned>(c - 'A' + 10);
		else return std::nullopt;
		Byte& b = out[nibbles / 2];
		b = static_cast<Byte>((nibbles % 2 == 0) ? (v << 4) : (static_cast<unsigned>(b) | v));
		++nibbles;
	}
	return out;
}

} // namespace ltl::store
