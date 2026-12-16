#include <limits>
#include "harness.hpp"
#include "core/bytes.hpp"
#include "core/crc32.hpp"
#include "rng.hpp"

using namespace ltl;

TEST(bytes_varint_roundtrip_edges) {
	const std::uint64_t values[] = {0, 1, 127, 128, 255, 16383, 16384, 0xFFFFFFFFull, 0x100000000ull,
		0x7FFFFFFFFFFFFFFFull, 0x8000000000000000ull, std::numeric_limits<std::uint64_t>::max()};
	for (std::uint64_t v : values) {
		ByteWriter w;
		w.varint(v);
		ByteReader r(w.view());
		CHECK_EQ(r.varint(), v);
		CHECK(r.ok());
		CHECK(r.atEnd());
	}
	ByteWriter w;
	w.varint(127);
	CHECK_EQ(w.size(), 1u);
	w.varint(128);
	CHECK_EQ(w.size(), 3u);  // 128 needs two bytes
}

TEST(bytes_zigzag_and_svarint) {
	const std::int64_t values[] = {0, 1, -1, 2, -2, 63, -64, 64, -65, std::numeric_limits<std::int64_t>::max(),
		std::numeric_limits<std::int64_t>::min()};
	for (std::int64_t v : values) {
		CHECK_EQ(zigzagDecode(zigzagEncode(v)), v);
		ByteWriter w;
		w.svarint(v);
		ByteReader r(w.view());
		CHECK_EQ(r.svarint(), v);
		CHECK(r.ok());
	}
	CHECK_EQ(zigzagEncode(0), 0u);
	CHECK_EQ(zigzagEncode(-1), 1u);
	CHECK_EQ(zigzagEncode(1), 2u);
	CHECK_EQ(zigzagEncode(-2), 3u);
}

TEST(bytes_varint_rejects_bad_input) {
	{  // eleven continuation bytes
		const Byte b[] = {0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x01};
		ByteReader r{ByteSpan(b)};
		r.varint();
		CHECK(!r.ok());
	}
	{  // tenth byte > 1 would overflow 64 bits
		const Byte b[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x02};
		ByteReader r{ByteSpan(b)};
		r.varint();
		CHECK(!r.ok());
	}
	{  // truncated
		const Byte b[] = {0x80};
		ByteReader r{ByteSpan(b)};
		r.varint();
		CHECK(!r.ok());
	}
	{  // non-minimal encodings are accepted
		const Byte b[] = {0x80, 0x00};
		ByteReader r{ByteSpan(b)};
		CHECK_EQ(r.varint(), 0u);
		CHECK(r.ok());
	}
	{  // the maximum value uses all ten bytes and is accepted
		const Byte b[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01};
		ByteReader r{ByteSpan(b)};
		CHECK_EQ(r.varint(), std::numeric_limits<std::uint64_t>::max());
		CHECK(r.ok());
	}
}

TEST(bytes_fixed_width_is_little_endian) {
	ByteWriter w;
	w.u16(0x0102);
	w.u32(0x03040506u);
	w.u64(0x0708090A0B0C0D0Eull);
	const Byte expect[] = {0x02, 0x01, 0x06, 0x05, 0x04, 0x03, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08, 0x07};
	REQUIRE_EQ(w.size(), sizeof(expect));
	for (std::size_t i = 0; i < sizeof(expect); ++i) CHECK_EQ(w.data()[i], expect[i]);
	ByteReader r(w.view());
	CHECK_EQ(r.u16(), 0x0102u);
	CHECK_EQ(r.u32(), 0x03040506u);
	CHECK_EQ(r.u64(), 0x0708090A0B0C0D0Eull);
	CHECK(r.ok());
	CHECK(r.atEnd());
}

TEST(bytes_reader_failure_is_sticky_and_safe) {
	const Byte b[] = {1, 2, 3};
	ByteReader r{ByteSpan(b)};
	CHECK_EQ(r.u8(), 1);
	CHECK_EQ(r.u32(), 0u);  // only 2 bytes left
	CHECK(!r.ok());
	CHECK_EQ(r.u8(), 0);    // stays failed, never reads again
	CHECK_EQ(r.remaining(), 0u);
	CHECK(r.bytes(1).empty());
}

TEST(bytes_strings_and_counts_are_bounds_checked) {
	{
		ByteWriter w;
		w.string("hello");
		w.string("");
		ByteReader r(w.view());
		CHECK_EQ(r.string(), std::string("hello"));
		CHECK_EQ(r.string(), std::string(""));
		CHECK(r.ok());
	}
	{  // a length that claims more bytes than exist
		ByteWriter w;
		w.varint(1000);
		w.u8('x');
		ByteReader r(w.view());
		r.string();
		CHECK(!r.ok());
	}
	{  // a huge u64 length must not be narrowed into something that fits
		ByteWriter w;
		w.varint(0x1'0000'0005ull);
		w.u8('x');
		ByteReader r(w.view());
		r.string();
		CHECK(!r.ok());
	}
	{  // count(): n * minBytesEach must fit in what is left
		ByteWriter w;
		w.varint(10);
		w.zeros(19);
		ByteReader r(w.view());
		r.count(2);  // 10 * 2 = 20 > 19
		CHECK(!r.ok());
		ByteReader r2(w.view());
		CHECK_EQ(r2.count(1), 10u);
		CHECK(r2.ok());
	}
}

TEST(crc32_matches_zlib_known_answers) {
	CHECK_EQ(crc32(ByteSpan{}), 0u);
	CHECK_EQ(crc32(asBytes("123456789")), 0xCBF43926u);  // the standard CRC-32 check value (python zlib.crc32 agrees)
	CHECK_EQ(crc32(asBytes("The quick brown fox jumps over the lazy dog")), 0x414FA339u);
	CHECK_EQ(crc32(asBytes("a")), 0xE8B7BE43u);
}

TEST(crc32_is_incremental) {
	Rng rng(7);
	Bytes data(10000);
	for (auto& b : data) b = static_cast<Byte>(rng.u32());
	const std::uint32_t whole = crc32(ByteSpan(data));
	for (std::size_t split : {std::size_t{0}, std::size_t{1}, std::size_t{4999}, std::size_t{10000}}) {
		const std::uint32_t part = crc32(ByteSpan(data).subspan(split), crc32(ByteSpan(data).first(split)));
		CHECK_EQ(part, whole);
	}
}
