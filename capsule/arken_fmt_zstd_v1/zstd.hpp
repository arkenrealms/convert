#pragma once
#include "arken_file_conversion_v1/registry.hpp"

// Zstandard (RFC 8878) byte streams. Memory-only, bounded, never throws. The archive model side
// (tar payload detection) is arken_fmt_tar_v1/tar.hpp StreamToArchive / ArchiveToStream.
namespace arken::fmt::zstd {
inline constexpr std::string_view revision = "arken-fmt-zstd-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, output_limit, expansion_limit, frame_limit, window_limit, allocation_failed,
    not_zstd, truncated, legacy_format, dictionary_file, dictionary_required, reserved_flags,
    invalid_data, checksum_mismatch, no_data_frame, trailing_data, invalid_option
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumExpandedBytes = 512ull * 1024 * 1024; // total over all frames
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    // History one frame may need: the smaller of its declared window and its declared content size.
    // libzstd itself stops at 2 GiB.
    std::uint64_t maximumWindowBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumFrames = 1'000'000; // data and skippable frames together
};
struct DecompressResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;             // data frames concatenated
    std::uint64_t frames = 0;                 // data frames
    std::uint64_t framesWithoutChecksum = 0;  // data frames whose content could not be verified
    std::uint64_t skippableFrames = 0, skippableBytes = 0; // user data of skippable frames, not carried
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecompressResult Decompress(std::span<const std::byte>, const Limits& = {}) noexcept;

struct CompressOptions {
    int level = 3; // 1..19
};
struct CompressResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// One frame with content size and checksum: the same input and options give the same bytes.
[[nodiscard]] CompressResult Compress(std::span<const std::byte>, const CompressOptions& = {}, const Limits& = {}) noexcept;

// True when the bytes start with a data frame, possibly after complete skippable frames (pzstd writes one first).
[[nodiscard]] bool LooksLikeZstd(std::span<const std::byte>) noexcept;

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::zstd

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_zstd_register(arken::file_conversion::v1::registry::Registry&);
