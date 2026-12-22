#pragma once
#include "arken_fmt_wavpack_v1/wavpack.hpp"
#include <array>

namespace arken::fmt::wavpack::detail {
// Everything the block walk learns before a single sample is decoded.
struct Layout {
    Error error = Error::none;
    Report report;
    std::size_t firstBlock = 0, blockEnd = 0; // the contiguous run of WavPack blocks
    std::uint64_t frames = 0;
    std::uint32_t channels = 0;
    std::uint32_t containerBytes = 0;         // 1..4 stored bytes per sample
    std::uint32_t paddingBits = 0;            // low zero bits common to every audio block
    std::optional<std::uint32_t> channelMask; // as stored
    std::optional<std::array<std::uint8_t, 16>> md5;
    bool md5Declared = false;                 // the configuration says a signature was stored
    bool hybrid = false;
};
// Walks leading tags, every block, and trailing tags. Each block's framing, metadata list and
// checksum are verified, and audio blocks must cover the declared length without a gap.
[[nodiscard]] Layout Walk(std::span<const std::byte>, const Limits&) noexcept;
} // namespace arken::fmt::wavpack::detail
