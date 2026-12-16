#include "core/ui/window_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace ltl::ui {

namespace {

// Averaging is done with a multiplication by the reciprocal instead of a division (the picture has millions of pixels, four
// bytes each): for a numerator below 2^16 and a divisor of at most 256, floor(x * ceil(2^32 / n) / 2^32) is exactly x / n
// (the error is below 2^-16, the fraction of x / n is at most 1 - 1/n and 1/n is at least 2^-8). The largest numerator is
// 255 * n + n / 2 = 65408 for n = 256 (factor 16). Hence the limit.
constexpr int kMaxFactor = 16;

} // namespace

int reduceFactor(int srcWidth, int maxWidth) {
	if (srcWidth <= 0 || maxWidth <= 0 || srcWidth <= maxWidth) return 1;
	// the smallest f with floor(srcWidth / f) <= maxWidth, that is f > srcWidth / (maxWidth + 1)
	return static_cast<int>(static_cast<long long>(srcWidth) / (static_cast<long long>(maxWidth) + 1) + 1);
}

PixelSize reducedSize(PixelSize src, int factor) {
	if (factor < 1 || factor > kMaxFactor || src.empty()) return {};
	const PixelSize r{src.w / factor, src.h / factor};
	return r.empty() ? PixelSize{} : r;
}

void reduceBgra(const std::uint8_t* src, PixelSize srcSize, int factor, std::uint8_t* dst) {
	const PixelSize out = reducedSize(srcSize, factor);
	if (out.empty() || !src || !dst) return;
	const std::size_t srcStride = static_cast<std::size_t>(srcSize.w) * 4;
	if (factor == 1) {
		std::memcpy(dst, src, srcStride * static_cast<std::size_t>(srcSize.h));
		return;
	}
	const std::uint32_t n = static_cast<std::uint32_t>(factor) * static_cast<std::uint32_t>(factor);
	const std::uint32_t half = n / 2;
	const std::uint64_t recip = ((std::uint64_t{1} << 32) + n - 1) / n;
	const std::size_t step = static_cast<std::size_t>(factor) * 4;  // bytes from one block to the next along a row
	for (int oy = 0; oy < out.h; ++oy) {
		const std::uint8_t* blockRow = src + static_cast<std::size_t>(oy) * static_cast<std::size_t>(factor) * srcStride;
		std::uint8_t* o = dst + static_cast<std::size_t>(oy) * static_cast<std::size_t>(out.w) * 4;
		for (int ox = 0; ox < out.w; ++ox, o += 4, blockRow += step) {
			std::uint32_t b = 0, g = 0, r = 0, a = 0;
			const std::uint8_t* rowStart = blockRow;
			for (int fy = 0; fy < factor; ++fy, rowStart += srcStride) {
				const std::uint8_t* p = rowStart;
				for (int fx = 0; fx < factor; ++fx, p += 4) {
					b += p[0];
					g += p[1];
					r += p[2];
					a += p[3];
				}
			}
			o[0] = static_cast<std::uint8_t>(((b + half) * recip) >> 32);
			o[1] = static_cast<std::uint8_t>(((g + half) * recip) >> 32);
			o[2] = static_cast<std::uint8_t>(((r + half) * recip) >> 32);
			o[3] = static_cast<std::uint8_t>(((a + half) * recip) >> 32);
		}
	}
}

ClientRect fitInside(PixelSize picture, PixelSize client) {
	if (picture.empty() || client.empty()) return {};
	const double sx = static_cast<double>(client.w) / picture.w;
	const double sy = static_cast<double>(client.h) / picture.h;
	const double s = (std::min)(sx, sy);
	ClientRect r;
	r.w = picture.w * s;
	r.h = picture.h * s;
	r.x = (client.w - r.w) / 2.0;
	r.y = (client.h - r.h) / 2.0;
	return r;
}

Fraction clientToPicture(PixelSize picture, PixelSize client, double clientX, double clientY) {
	const ClientRect r = fitInside(picture, client);
	if (r.empty()) return {};
	return {(clientX - r.x) / r.w, 1.0 - (clientY - r.y) / r.h};
}

PixelSize defaultClientSize(PixelSize picture, int minWidth) {
	if (picture.empty()) return {};
	if (picture.w >= minWidth) return picture;
	const double s = static_cast<double>(minWidth) / picture.w;
	return {minWidth, (std::max)(1, static_cast<int>(std::lround(picture.h * s)))};
}

void RefreshPolicy::activity(double nowMs) {
	activeUntilMs_ = (std::max)(activeUntilMs_, nowMs + cfg_.settleMs);
}

bool RefreshPolicy::moving(double nowMs) const {
	return forced_ || playing_ || nowMs < activeUntilMs_;
}

bool RefreshPolicy::due(double nowMs) const {
	return moving(nowMs) && nowMs - lastDrawMs_ >= intervalMs_;
}

void RefreshPolicy::drawn(double nowMs, double costMs) {
	lastDrawMs_ = nowMs;
	forced_ = false;
	if (!(costMs > 0.0)) costMs = 0.0;
	costMs_ = haveCost_ ? costMs_ + (costMs - costMs_) * cfg_.smoothing : costMs;
	haveCost_ = true;
	const double want = cfg_.costShare > 0.0 ? costMs_ / cfg_.costShare : cfg_.maxIntervalMs;
	intervalMs_ = (std::min)(cfg_.maxIntervalMs, (std::max)(cfg_.minIntervalMs, want));
}

} // namespace ltl::ui
