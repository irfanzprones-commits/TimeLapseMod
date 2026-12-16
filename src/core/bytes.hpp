// Pure logic: little-endian byte writer/reader with LEB128 varints. No GD headers.
// ByteReader never throws and never reads out of bounds: a failed read returns 0, sets a sticky
// "not ok" flag, and every later read also fails. Decoders check ok() once at the end.
#pragma once
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ltl {

using Byte = std::uint8_t;
using Bytes = std::vector<Byte>;
using ByteSpan = std::span<const Byte>;

constexpr std::uint64_t zigzagEncode(std::int64_t v) {
	return (static_cast<std::uint64_t>(v) << 1) ^ static_cast<std::uint64_t>(v >> 63);
}
constexpr std::int64_t zigzagDecode(std::uint64_t v) {
	return static_cast<std::int64_t>((v >> 1) ^ (std::uint64_t{0} - (v & 1)));
}

inline ByteSpan asBytes(std::string_view s) {
	return ByteSpan(reinterpret_cast<const Byte*>(s.data()), s.size());
}

class ByteWriter {
	Bytes buf_;
public:
	ByteWriter() = default;
	explicit ByteWriter(std::size_t reserve) { buf_.reserve(reserve); }

	void u8(std::uint8_t v) { buf_.push_back(v); }
	void u16(std::uint16_t v) { u8(static_cast<Byte>(v)); u8(static_cast<Byte>(v >> 8)); }
	void u32(std::uint32_t v) { for (int i = 0; i < 4; ++i) u8(static_cast<Byte>(v >> (8 * i))); }
	void u64(std::uint64_t v) { for (int i = 0; i < 8; ++i) u8(static_cast<Byte>(v >> (8 * i))); }
	void f32(float v) { u32(std::bit_cast<std::uint32_t>(v)); }
	void varint(std::uint64_t v) {
		while (v >= 0x80) { u8(static_cast<Byte>(v | 0x80)); v >>= 7; }
		u8(static_cast<Byte>(v));
	}
	void svarint(std::int64_t v) { varint(zigzagEncode(v)); }
	void bytes(ByteSpan s) { buf_.insert(buf_.end(), s.begin(), s.end()); }
	void string(std::string_view s) { varint(s.size()); bytes(asBytes(s)); }
	void zeros(std::size_t n) { buf_.insert(buf_.end(), n, Byte{0}); }
	void patchU32(std::size_t pos, std::uint32_t v) {
		for (int i = 0; i < 4; ++i) buf_[pos + static_cast<std::size_t>(i)] = static_cast<Byte>(v >> (8 * i));
	}

	std::size_t size() const { return buf_.size(); }
	bool empty() const { return buf_.empty(); }
	ByteSpan view() const { return ByteSpan(buf_.data(), buf_.size()); }
	const Bytes& data() const { return buf_; }
	Bytes take() { Bytes out = std::move(buf_); buf_.clear(); return out; }
	void clear() { buf_.clear(); }
};

class ByteReader {
	ByteSpan d_;
	std::size_t pos_ = 0;
	bool ok_ = true;
public:
	ByteReader() = default;
	explicit ByteReader(ByteSpan d) : d_(d) {}

	bool ok() const { return ok_; }
	void fail() { ok_ = false; }
	bool atEnd() const { return pos_ >= d_.size(); }
	std::size_t remaining() const { return ok_ ? d_.size() - pos_ : 0; }
	std::size_t position() const { return pos_; }

	std::uint8_t u8() {
		if (!ok_ || pos_ >= d_.size()) { ok_ = false; return 0; }
		return d_[pos_++];
	}
	std::uint16_t u16() {
		auto lo = u8(); auto hi = u8();
		return static_cast<std::uint16_t>(lo | (hi << 8));
	}
	std::uint32_t u32() {
		if (!ok_ || d_.size() - pos_ < 4) { ok_ = false; return 0; }
		std::uint32_t v = 0;
		for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(d_[pos_ + static_cast<std::size_t>(i)]) << (8 * i);
		pos_ += 4;
		return v;
	}
	std::uint64_t u64() {
		if (!ok_ || d_.size() - pos_ < 8) { ok_ = false; return 0; }
		std::uint64_t v = 0;
		for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(d_[pos_ + static_cast<std::size_t>(i)]) << (8 * i);
		pos_ += 8;
		return v;
	}
	float f32() { return std::bit_cast<float>(u32()); }

	// LEB128, at most 10 bytes; the 10th byte may only be 0 or 1 (no 64-bit overflow).
	// Non-minimal encodings (e.g. 0x80 0x00) are accepted.
	std::uint64_t varint() {
		if (!ok_) return 0;
		std::uint64_t result = 0;
		for (unsigned shift = 0; shift <= 63; shift += 7) {
			if (pos_ >= d_.size()) { ok_ = false; return 0; }
			const Byte b = d_[pos_++];
			if (shift == 63 && b > 1) { ok_ = false; return 0; }
			result |= static_cast<std::uint64_t>(b & 0x7F) << shift;
			if ((b & 0x80) == 0) return result;
		}
		ok_ = false;  // 10 continuation bytes
		return 0;
	}
	std::int64_t svarint() { return zigzagDecode(varint()); }

	ByteSpan bytes(std::size_t n) {
		if (!ok_ || n > d_.size() - pos_) { ok_ = false; return {}; }
		ByteSpan s = d_.subspan(pos_, n);
		pos_ += n;
		return s;
	}
	// n is read from the wire as u64, so compare before narrowing.
	ByteSpan bytes64(std::uint64_t n) {
		if (!ok_ || n > static_cast<std::uint64_t>(d_.size() - pos_)) { ok_ = false; return {}; }
		return bytes(static_cast<std::size_t>(n));
	}
	std::string string() {
		const std::uint64_t n = varint();
		ByteSpan s = bytes64(n);
		return ok_ ? std::string(reinterpret_cast<const char*>(s.data()), s.size()) : std::string();
	}
	// Reads an element count and checks that `count * minBytesEach` still fits in the input, so a
	// corrupt count can never make a decoder allocate more than the input could justify.
	std::size_t count(std::size_t minBytesEach = 1) {
		const std::uint64_t n = varint();
		if (!ok_) return 0;
		const std::size_t each = minBytesEach == 0 ? 1 : minBytesEach;
		if (n > static_cast<std::uint64_t>(remaining() / each)) { ok_ = false; return 0; }
		return static_cast<std::size_t>(n);
	}
};

inline std::string toHex(ByteSpan s) {
	static const char* digits = "0123456789abcdef";
	std::string out;
	out.reserve(s.size() * 2);
	for (Byte b : s) { out.push_back(digits[b >> 4]); out.push_back(digits[b & 15]); }
	return out;
}

} // namespace ltl
