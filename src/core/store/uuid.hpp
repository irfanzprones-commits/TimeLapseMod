// Pure logic: random UUIDs (RFC 4122 version 4) for the "timelapse id" of a level (design sec. 5).
// Randomness comes through IEntropy so tests are deterministic. No GD headers.
#pragma once
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include "core/bytes.hpp"
#include "core/gdtl/format.hpp"

namespace ltl::store {

using Uuid = gdtl::Uuid;

class IEntropy {
public:
	virtual ~IEntropy() = default;
	virtual void fill(std::span<Byte> out) = 0;
};

// std::random_device, with a time-seeded generator as the fallback when the device is unavailable.
class SystemEntropy final : public IEntropy {
public:
	void fill(std::span<Byte> out) override;
};

Uuid makeUuidV4(IEntropy& entropy);
bool isNil(const Uuid& u);
std::string toString(const Uuid& u);         // 8-4-4-4-12, lower case
std::string shortId(const Uuid& u);          // the first 8 hex digits, for file names and log lines
std::optional<Uuid> parseUuid(std::string_view text);  // accepts upper and lower case

} // namespace ltl::store
