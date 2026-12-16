// Pure logic: LZ4 *block* codec (no frame header), written in-house so the recording library has no
// third-party dependency. The output follows the reference LZ4 block format (including the
// "last 5 bytes are literals / last match starts >= 12 bytes before the end" rules), so a real
// LZ4 library can read these blocks and this decoder can read blocks from one. No GD headers.
#pragma once
#include <cstddef>
#include "core/bytes.hpp"
#include "core/result.hpp"

namespace ltl {

inline constexpr std::size_t lz4MaxCompressedSize(std::size_t n) { return n + n / 255 + 16; }

Bytes lz4Compress(ByteSpan in);

// `rawSize` must be the exact decompressed size (the .gdtl chunk header stores it). The decoder
// never reads or writes out of bounds, whatever the input.
Result<Bytes> lz4Decompress(ByteSpan in, std::size_t rawSize);

} // namespace ltl
