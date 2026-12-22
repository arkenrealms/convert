#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

// Brotli compressed streams (RFC 7932, .br). A stream carries no magic number, name, time or
// checksum: decoding proves structure and termination only. Memory-only, bounded.
namespace arken::fmt::brotli {
inline constexpr std::string_view revision = "arken-fmt-brotli-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, truncated, corrupt, trailing_data, window_limit, expansion_limit, work_limit,
    stream_limit, dictionary_required, framed_stream, invalid_quality, output_limit, encoder_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;   // compressed (Decode) or plain (Encode) input
    std::uint64_t maximumOutputBytes = 512ull * 1024 * 1024;  // plain (Decode) or compressed (Encode) output
    // Largest admitted sliding window. RFC 7932 windows never exceed 16 MiB; "large window"
    // streams declare up to 1 GiB. The decoder allocates only what the declared data needs.
    std::uint64_t maximumWindowBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumWorkBytes = 1536ull * 1024 * 1024;   // live codec memory excluding input and output
    std::uint64_t maximumStreams = 1'000'000;                 // concatenated decoding only
};
struct DecodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    std::uint32_t windowBits = 0;        // largest declared window, 10..30
    bool largeWindow = false;            // a stream used the large-window extension
    std::uint64_t streams = 0;
    std::uint64_t metadataBlocks = 0;    // skipped (non-content) metadata meta-blocks
    std::uint64_t metadataBytes = 0;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// One complete stream filling the whole source; with `concatenated`, one or more back to back.
// Output is bounded while it is produced, so a small limit stops a high-ratio stream early.
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, bool concatenated = false, const Limits& = {}) noexcept;
// One RFC 7932 stream: quality 0..11, window 2^22, generic mode. Deterministic.
[[nodiscard]] EncodeResult Encode(std::span<const std::byte>, int quality = 9, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::brotli

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_brotli_register(arken::file_conversion::v1::registry::Registry&);
