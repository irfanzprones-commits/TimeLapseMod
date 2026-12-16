// TEST SCAFFOLDING: deterministic randomness for the storage tests.
#pragma once
#include <cstdint>
#include <vector>
#include "core/store/uuid.hpp"

namespace ent {

// A different, repeatable sequence of bytes for every seed (splitmix64).
class CounterEntropy final : public ltl::store::IEntropy {
public:
	explicit CounterEntropy(std::uint64_t seed = 1) : s_(seed) {}
	void fill(std::span<ltl::Byte> out) override {
		for (ltl::Byte& b : out) {
			if (left_ == 0) {
				s_ += 0x9E3779B97F4A7C15ull;
				std::uint64_t z = s_;
				z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
				z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
				cur_ = z ^ (z >> 31);
				left_ = 8;
			}
			b = static_cast<ltl::Byte>(cur_ & 0xFF);
			cur_ >>= 8;
			--left_;
		}
	}
private:
	std::uint64_t s_;
	std::uint64_t cur_ = 0;
	int left_ = 0;
};

// Hands out the given blocks one fill() call at a time; when they run out, the last block is repeated.
class SequenceEntropy final : public ltl::store::IEntropy {
public:
	explicit SequenceEntropy(std::vector<ltl::Bytes> blocks) : blocks_(std::move(blocks)) {}
	void fill(std::span<ltl::Byte> out) override {
		const ltl::Bytes& b = blocks_[(std::min)(at_, blocks_.size() - 1)];
		++at_;
		for (std::size_t i = 0; i < out.size(); ++i) out[i] = b[i % b.size()];
	}
	std::size_t calls() const { return at_; }
private:
	std::vector<ltl::Bytes> blocks_;
	std::size_t at_ = 0;
};

} // namespace ent
