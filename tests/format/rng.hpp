// Deterministic PRNG for tests (xorshift64*): the same seed gives the same data on every platform.
#pragma once
#include <cstdint>

struct Rng {
	std::uint64_t s;
	explicit Rng(std::uint64_t seed) : s(seed ? seed : 0x9E3779B97F4A7C15ull) {}
	std::uint64_t next() { s ^= s >> 12; s ^= s << 25; s ^= s >> 27; return s * 0x2545F4914F6CDD1Dull; }
	std::uint32_t u32() { return static_cast<std::uint32_t>(next() >> 32); }
	std::uint64_t below(std::uint64_t n) { return n ? next() % n : 0; }
	int range(int lo, int hi) { return lo + static_cast<int>(below(static_cast<std::uint64_t>(hi - lo + 1))); }  // inclusive
	bool chance(double p) { return static_cast<double>(next() >> 11) / 9007199254740992.0 < p; }
};
