// Pure logic: SHA-256 (FIPS 180-4), written out so the recorder needs no crypto library. No GD headers.
// Used for the level fingerprint (design sec. 5). Not used for anything that needs to resist an attacker.
#pragma once
#include <array>
#include <cstdint>
#include <string_view>
#include "core/bytes.hpp"

namespace ltl::store {

using Sha256Digest = std::array<Byte, 32>;

class Sha256 {
public:
	Sha256() { reset(); }
	void reset();
	void update(ByteSpan data);
	void update(std::string_view s) { update(asBytes(s)); }
	// Pads and returns the digest. The object must be reset() before it is used again.
	Sha256Digest finish();

private:
	void block(const Byte* p);
	std::array<std::uint32_t, 8> h_{};
	std::array<Byte, 64> buf_{};
	std::size_t used_ = 0;
	std::uint64_t total_ = 0;
};

Sha256Digest sha256(ByteSpan data);
inline Sha256Digest sha256(std::string_view s) { return sha256(asBytes(s)); }

} // namespace ltl::store
