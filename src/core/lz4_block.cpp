#include "core/lz4_block.hpp"
#include <cstdint>
#include <cstring>
#include <vector>

namespace ltl {
namespace {

constexpr std::size_t kMinMatch = 4;
constexpr std::size_t kMfLimit = 12;       // a match may not start within the last 12 bytes
constexpr std::size_t kLastLiterals = 5;   // the last 5 bytes are always literals
constexpr std::size_t kMaxOffset = 65535;
constexpr unsigned kHashLog = 16;
constexpr std::size_t kMaxMatchableInput = 0x7FFFFFFFu;  // positions are stored as u32

inline std::uint32_t read32(const Byte* p) { std::uint32_t v; std::memcpy(&v, p, 4); return v; }
inline std::uint32_t hash4(std::uint32_t v) { return (v * 2654435761u) >> (32 - kHashLog); }

void putLength(Bytes& out, std::size_t len) {
	while (len >= 255) { out.push_back(255); len -= 255; }
	out.push_back(static_cast<Byte>(len));
}

void emitSequence(Bytes& out, const Byte* lit, std::size_t litLen, std::size_t offset, std::size_t matchLen) {
	const std::size_t ml = matchLen - kMinMatch;
	const std::size_t litNibble = litLen >= 15 ? 15 : litLen;
	const std::size_t mlNibble = ml >= 15 ? 15 : ml;
	out.push_back(static_cast<Byte>((litNibble << 4) | mlNibble));
	if (litLen >= 15) putLength(out, litLen - 15);
	out.insert(out.end(), lit, lit + litLen);
	out.push_back(static_cast<Byte>(offset & 0xFF));
	out.push_back(static_cast<Byte>(offset >> 8));
	if (ml >= 15) putLength(out, ml - 15);
}

void emitLastLiterals(Bytes& out, const Byte* lit, std::size_t litLen) {
	out.push_back(static_cast<Byte>((litLen >= 15 ? 15 : litLen) << 4));
	if (litLen >= 15) putLength(out, litLen - 15);
	out.insert(out.end(), lit, lit + litLen);
}

} // namespace

Bytes lz4Compress(ByteSpan in) {
	Bytes out;
	const std::size_t n = in.size();
	out.reserve(n / 2 + 32);
	const Byte* src = in.data();
	std::size_t anchor = 0;

	if (n > kMfLimit && n <= kMaxMatchableInput) {
		std::vector<std::uint32_t> table(std::size_t{1} << kHashLog, 0);  // position + 1; 0 = empty
		const std::size_t matchLimit = n - kLastLiterals;  // a match must end at or before this
		const std::size_t lastStart = n - kMfLimit;        // a match may start at or before this
		std::size_t ip = 0;
		while (ip <= lastStart) {
			const std::uint32_t seq = read32(src + ip);
			const std::uint32_t h = hash4(seq);
			const std::size_t cand = table[h];
			table[h] = static_cast<std::uint32_t>(ip + 1);
			if (cand != 0) {
				const std::size_t ref = cand - 1;
				if (ip - ref <= kMaxOffset && read32(src + ref) == seq) {
					std::size_t mlen = kMinMatch;
					while (ip + mlen < matchLimit && src[ref + mlen] == src[ip + mlen]) ++mlen;
					std::size_t mstart = ip, rstart = ref;  // extend backwards over pending literals
					while (mstart > anchor && rstart > 0 && src[mstart - 1] == src[rstart - 1]) {
						--mstart; --rstart; ++mlen;
					}
					emitSequence(out, src + anchor, mstart - anchor, mstart - rstart, mlen);
					ip = mstart + mlen;
					anchor = ip;
					if (ip >= 2) table[hash4(read32(src + ip - 2))] = static_cast<std::uint32_t>(ip - 2 + 1);
					continue;
				}
			}
			ip += 1 + ((ip - anchor) >> 6);  // speed up over incompressible stretches
		}
	}
	emitLastLiterals(out, src + anchor, n - anchor);
	return out;
}

Result<Bytes> lz4Decompress(ByteSpan in, std::size_t rawSize) {
	const std::size_t n = in.size();
	Bytes out(rawSize);
	std::size_t ip = 0, op = 0;
	auto bad = [](const char* what) { return fail(ErrorCode::Corrupt, std::string("lz4: ") + what); };

	for (;;) {
		if (ip >= n) return bad("missing token");
		const unsigned token = in[ip++];

		std::size_t litLen = token >> 4;
		if (litLen == 15) {
			for (;;) {
				if (ip >= n) return bad("truncated literal length");
				const unsigned b = in[ip++];
				litLen += b;
				if (litLen > rawSize) return bad("literal length exceeds output size");
				if (b != 255) break;
			}
		}
		if (litLen > n - ip) return bad("literals run past the end of the input");
		if (litLen > rawSize - op) return bad("literals overflow the output");
		if (litLen != 0) std::memcpy(out.data() + op, in.data() + ip, litLen);
		ip += litLen;
		op += litLen;
		if (ip == n) break;  // the last sequence carries literals only

		if (n - ip < 2) return bad("truncated match offset");
		const std::size_t offset = static_cast<std::size_t>(in[ip]) | (static_cast<std::size_t>(in[ip + 1]) << 8);
		ip += 2;
		if (offset == 0 || offset > op) return bad("invalid match offset");

		std::size_t matchLen = token & 15u;
		if (matchLen == 15) {
			for (;;) {
				if (ip >= n) return bad("truncated match length");
				const unsigned b = in[ip++];
				matchLen += b;
				if (matchLen > rawSize) return bad("match length exceeds output size");
				if (b != 255) break;
			}
		}
		matchLen += kMinMatch;
		if (matchLen > rawSize - op) return bad("match overflows the output");

		Byte* dst = out.data() + op;
		const Byte* from = dst - offset;
		for (std::size_t i = 0; i < matchLen; ++i) dst[i] = from[i];  // forward byte copy: overlap is intentional
		op += matchLen;
	}
	if (op != rawSize) return bad("decoded size differs from the expected size");
	return out;
}

} // namespace ltl
