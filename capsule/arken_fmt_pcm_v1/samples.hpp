#pragma once
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

// Header-only sample arithmetic shared by the PCM container capsules (arken_fmt_pcm_v1 and
// arken_fmt_au_v1): ITU-T G.711 expansion and the IEEE-float-to-integer policy. No state.
namespace arken::fmt::pcm {

// G.711 mu-law / A-law expansion to 16-bit linear PCM (the usual left-justified scale:
// mu-law peaks at 32124, A-law at 32256).
[[nodiscard]] constexpr std::int32_t MulawToLinear(std::uint8_t code) noexcept {
    const std::uint32_t u = std::uint32_t(code) ^ 0xFFu;
    const std::int32_t magnitude = std::int32_t((((u & 0x0Fu) << 3) + 0x84u) << ((u & 0x70u) >> 4)) - 0x84;
    return (u & 0x80u) ? -magnitude : magnitude;
}
[[nodiscard]] constexpr std::int32_t AlawToLinear(std::uint8_t code) noexcept {
    const std::uint32_t a = std::uint32_t(code) ^ 0x55u;
    const std::uint32_t segment = (a & 0x70u) >> 4;
    std::uint32_t magnitude = ((a & 0x0Fu) << 4) + 8u;
    if (segment != 0) magnitude = (magnitude + 0x100u) << (segment - 1);
    return (a & 0x80u) ? std::int32_t(magnitude) : -std::int32_t(magnitude);
}

// Float policy: value * 2^(bits-1), rounded to nearest (ties to even), saturated to the
// integer range. +1.0 maps to the largest positive integer and -1.0 to the smallest
// negative one. Values beyond +-1.0 (including infinities) are clipped and counted; NaN
// becomes 0 and is counted. bits is 16, 24 or 32. The result is never a lossless copy.
struct FloatCounts {
    std::uint64_t clipped = 0;
    std::uint64_t nan = 0;
};
[[nodiscard]] inline std::int32_t FloatToInteger(double value, std::uint32_t bits, FloatCounts& counts) noexcept {
    if (std::isnan(value)) {
        ++counts.nan;
        return 0;
    }
    const std::int64_t low = -(std::int64_t(1) << (bits - 1)), high = -low - 1;
    if (value > 1.0) {
        ++counts.clipped;
        return std::int32_t(high);
    }
    if (value < -1.0) {
        ++counts.clipped;
        return std::int32_t(low);
    }
    const auto rounded = std::int64_t(std::nearbyint(value * double(std::int64_t(1) << (bits - 1))));
    return std::int32_t(rounded > high ? high : rounded);
}

// Unchecked fixed-width reads: the caller has proved [at, at + width) lies inside `bytes`.
[[nodiscard]] inline std::uint64_t ReadWord(std::span<const std::byte> bytes, std::size_t at, unsigned width,
                                            bool bigEndian) noexcept {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i)
        value = (value << 8) | std::to_integer<std::uint64_t>(bytes[at + (bigEndian ? i : width - 1 - i)]);
    return value;
}
[[nodiscard]] inline double ReadFloat(std::span<const std::byte> bytes, std::size_t at, unsigned width,
                                      bool bigEndian) noexcept {
    const auto raw = ReadWord(bytes, at, width, bigEndian);
    return width == 4 ? double(std::bit_cast<float>(std::uint32_t(raw))) : std::bit_cast<double>(raw);
}
} // namespace arken::fmt::pcm
