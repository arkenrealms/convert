#pragma once
#include "arken_fmt_mp4_v1/mp4.hpp"

namespace arken::fmt::mp4::internal {
enum class Companding : std::uint32_t { none, ulaw, alaw };
// How uncompressed samples are stored, derived from the sample entry only.
struct PcmLayout {
    bool pcm = false;              // an uncompressed or companded codec at all
    Error error = Error::none;     // why it cannot be decoded
    std::uint32_t width = 0;       // container bytes per channel, 0 when unknown
    std::uint32_t bits = 0;        // significant bits
    bool bigEndian = false, isSigned = true, alignedHigh = false;
    Companding companding = Companding::none;
    std::uint32_t frameBytes = 0;  // all channels, 0 when unknown
};
[[nodiscard]] PcmLayout DescribePcm(const SampleEntry&) noexcept;
// value * to / from, rounded to nearest; saturates. 0 when from is 0.
[[nodiscard]] std::uint64_t Rescale(std::uint64_t value, std::uint64_t to, std::uint64_t from) noexcept;
} // namespace arken::fmt::mp4::internal
