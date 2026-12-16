#include <cstring>
#include "harness.hpp"
#include "core/lz4_block.hpp"
#include "rng.hpp"

using namespace ltl;

namespace {

Bytes roundtrip(ByteSpan in, bool* ok = nullptr) {
	Bytes c = lz4Compress(in);
	CHECK(c.size() <= lz4MaxCompressedSize(in.size()));
	auto d = lz4Decompress(c, in.size());
	if (ok) *ok = bool(d);
	CHECK_OK(d);
	return d ? *d : Bytes{};
}

// Independent check of the LZ4 block rules: walks the compressed stream the way a reference
// decoder would and verifies the end-of-block restrictions that make the output readable by real LZ4.
void checkBlockRules(ByteSpan c, std::size_t rawSize) {
	std::size_t ip = 0, op = 0, lastMatchStart = 0;
	bool sawMatch = false, endedWithLiterals = false;
	std::size_t lastLiterals = 0;
	while (ip < c.size()) {
		const unsigned token = c[ip++];
		std::size_t lit = token >> 4;
		if (lit == 15) { unsigned b; do { b = c[ip++]; lit += b; } while (b == 255); }
		ip += lit;
		op += lit;
		if (ip == c.size()) { endedWithLiterals = true; lastLiterals = lit; break; }
		const std::size_t offset = c[ip] | (static_cast<std::size_t>(c[ip + 1]) << 8);
		ip += 2;
		CHECK(offset >= 1 && offset <= op);
		std::size_t ml = token & 15u;
		if (ml == 15) { unsigned b; do { b = c[ip++]; ml += b; } while (b == 255); }
		ml += 4;
		lastMatchStart = op;
		sawMatch = true;
		op += ml;
	}
	CHECK(endedWithLiterals);                 // the last sequence has literals only
	CHECK_EQ(op, rawSize);
	if (sawMatch) {
		CHECK(lastMatchStart + 12 <= rawSize);  // last match starts at least 12 bytes before the end
		CHECK(lastLiterals >= 5);               // and the last 5 bytes are literals
	}
}

} // namespace

TEST(lz4_hand_assembled_block_decodes) {
	// Written from the LZ4 block specification, not produced by our encoder:
	// token 0x11 = 1 literal + (match length 4+1), literal 'a', offset 1; then a final empty-literal token.
	const Byte block[] = {0x11, 'a', 0x01, 0x00, 0x00};
	auto d = lz4Decompress(ByteSpan(block), 6);
	REQUIRE_OK(d);
	CHECK(std::memcmp(d->data(), "aaaaaa", 6) == 0);
	// wrong expected sizes are refused
	CHECK_ERR(lz4Decompress(ByteSpan(block), 5), ErrorCode::Corrupt);
	CHECK_ERR(lz4Decompress(ByteSpan(block), 7), ErrorCode::Corrupt);
}

TEST(lz4_short_inputs_are_literal_only_blocks) {
	const Byte abc[] = {'a', 'b', 'c'};
	Bytes c = lz4Compress(ByteSpan(abc));
	const Byte expect[] = {0x30, 'a', 'b', 'c'};  // token: 3 literals, no match
	REQUIRE_EQ(c.size(), sizeof(expect));
	CHECK(std::memcmp(c.data(), expect, sizeof(expect)) == 0);
	CHECK_EQ(lz4Compress(ByteSpan{}).size(), 1u);  // a single zero token
	CHECK_EQ(roundtrip(ByteSpan{}).size(), 0u);
}

TEST(lz4_roundtrip_small_sizes_and_patterns) {
	Rng rng(11);
	for (std::size_t n = 0; n <= 80; ++n) {
		for (int pattern = 0; pattern < 4; ++pattern) {
			Bytes in(n);
			for (std::size_t i = 0; i < n; ++i) {
				switch (pattern) {
					case 0: in[i] = 0; break;
					case 1: in[i] = static_cast<Byte>(i % 3); break;
					case 2: in[i] = static_cast<Byte>(rng.u32()); break;
					default: in[i] = static_cast<Byte>('a' + (i / 5) % 4); break;
				}
			}
			CHECK(roundtrip(in) == in);
			checkBlockRules(lz4Compress(in), n);
		}
	}
}

TEST(lz4_roundtrip_large_and_structured) {
	Rng rng(23);
	{  // zeros compress extremely well
		Bytes in(1 << 20, 0);
		Bytes c = lz4Compress(in);
		CHECK(c.size() < in.size() / 200);
		CHECK(roundtrip(in) == in);
	}
	{  // incompressible data must still round-trip, within the documented bound
		Bytes in(300000);
		for (auto& b : in) b = static_cast<Byte>(rng.u32());
		CHECK(roundtrip(in) == in);
	}
	{  // text-like data, with one block of random bytes in the middle (so some repeats are > 64 KiB apart)
		Bytes in;
		const std::string words[] = {"object", "x", "y", "rotation", "scale", "group", "color", "zorder", ",", ";"};
		auto addText = [&](std::size_t bytes) {
			const std::size_t end = in.size() + bytes;
			while (in.size() < end) { const std::string& w = words[rng.below(10)]; in.insert(in.end(), w.begin(), w.end()); }
		};
		addText(150000);
		for (int i = 0; i < 70000; ++i) in.push_back(static_cast<Byte>(rng.u32()));
		addText(150000);
		Bytes c = lz4Compress(in);
		CHECK(c.size() < in.size() * 3 / 4);
		CHECK(roundtrip(in) == in);
		checkBlockRules(c, in.size());
	}
	{  // very long literal and match runs exercise the 255-extension length bytes
		Bytes in(5000);
		for (auto& b : in) b = static_cast<Byte>(rng.u32());
		in.insert(in.end(), 70000, Byte{7});
		in.insert(in.end(), in.begin(), in.begin() + 3000);
		CHECK(roundtrip(in) == in);
		checkBlockRules(lz4Compress(in), in.size());
	}
}

TEST(lz4_random_blocks_satisfy_block_rules) {
	Rng rng(99);
	for (int iter = 0; iter < 300; ++iter) {
		const std::size_t n = rng.below(3000);
		Bytes in(n);
		const unsigned alphabet = 1 + static_cast<unsigned>(rng.below(20));
		for (auto& b : in) b = static_cast<Byte>(rng.below(alphabet));
		Bytes c = lz4Compress(in);
		checkBlockRules(c, n);
		auto d = lz4Decompress(c, n);
		REQUIRE_OK(d);
		CHECK(*d == in);
	}
}

TEST(lz4_decoder_rejects_malformed_blocks) {
	{  // empty input
		CHECK_ERR(lz4Decompress(ByteSpan{}, 0), ErrorCode::Corrupt);
	}
	{  // offset 0
		const Byte b[] = {0x10, 'a', 0x00, 0x00, 0x00};
		CHECK_ERR(lz4Decompress(ByteSpan(b), 5), ErrorCode::Corrupt);
	}
	{  // offset reaching before the start of the output
		const Byte b[] = {0x10, 'a', 0x05, 0x00, 0x00};
		CHECK_ERR(lz4Decompress(ByteSpan(b), 5), ErrorCode::Corrupt);
	}
	{  // literal run longer than the input
		const Byte b[] = {0x50, 'a', 'b'};
		CHECK_ERR(lz4Decompress(ByteSpan(b), 5), ErrorCode::Corrupt);
	}
	{  // literal run longer than the declared output
		const Byte b[] = {0x30, 'a', 'b', 'c'};
		CHECK_ERR(lz4Decompress(ByteSpan(b), 2), ErrorCode::Corrupt);
	}
	{  // match that would overflow the declared output
		const Byte b[] = {0x1F, 'a', 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x00};
		CHECK_ERR(lz4Decompress(ByteSpan(b), 10), ErrorCode::Corrupt);
	}
	{  // truncated offset
		const Byte b[] = {0x10, 'a', 0x01};
		CHECK_ERR(lz4Decompress(ByteSpan(b), 5), ErrorCode::Corrupt);
	}
	{  // endless length extension
		Bytes b(100, 0xFF);
		b[0] = 0xF0;
		CHECK_ERR(lz4Decompress(b, 1000), ErrorCode::Corrupt);
	}
}

TEST(lz4_decoder_survives_random_garbage) {
	Rng rng(5);
	for (int iter = 0; iter < 20000; ++iter) {
		Bytes in(rng.below(64));
		for (auto& b : in) b = static_cast<Byte>(rng.below(4) == 0 ? rng.u32() : (rng.below(2) ? 0xFF : 0x0F));
		const std::size_t rawSize = rng.below(300);
		auto d = lz4Decompress(in, rawSize);  // must neither crash nor touch memory out of bounds (ASan/UBSan)
		if (d) CHECK_EQ(d->size(), rawSize);
	}
}

TEST(lz4_decoder_survives_mutated_valid_blocks) {
	Rng rng(6);
	Bytes in;
	for (int i = 0; i < 6000; ++i) in.push_back(static_cast<Byte>((i * 7) % 11 + (i / 300)));
	const Bytes good = lz4Compress(in);
	for (int iter = 0; iter < 5000; ++iter) {
		Bytes c = good;
		for (auto n = 1 + rng.below(4); n > 0; --n) c[rng.below(c.size())] = static_cast<Byte>(rng.u32());
		auto d = lz4Decompress(c, in.size());
		if (d) CHECK_EQ(d->size(), in.size());
	}
}
