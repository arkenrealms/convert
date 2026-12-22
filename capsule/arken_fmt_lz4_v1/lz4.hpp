#pragma once
#include "arken_file_conversion_v1/registry.hpp"

// LZ4 frame streams (.lz4). Memory-only, bounded, never throws. The archive model side (tar
// payload detection) is arken_fmt_tar_v1/tar.hpp StreamToArchive / ArchiveToStream.
namespace arken::fmt::lz4 {
inline constexpr std::string_view revision = "arken-fmt-lz4-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, output_limit, expansion_limit, frame_limit, allocation_failed,
    not_lz4, truncated, unsupported_version, reserved_flags, unsupported_block_size,
    header_checksum_mismatch, unsupported_dictionary, invalid_block, block_checksum_mismatch,
    content_checksum_mismatch, size_mismatch, no_data_frame, trailing_data, invalid_option
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumExpandedBytes = 512ull * 1024 * 1024; // total over all frames
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumFrames = 1'000'000;                   // skippable frames count
};
struct DecompressResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;            // data frames concatenated
    std::uint64_t frames = 0;                // data frames, legacy ones included
    std::uint64_t legacyFrames = 0;
    std::uint64_t skippableFrames = 0, skippableBytes = 0; // user data dropped
    std::uint64_t uncheckedFrames = 0;       // data frames without a block or content checksum
    std::uint64_t zeroPaddingBytes = 0;      // zero bytes after the last frame
    std::uint64_t legacySizeTrailers = 0;    // Linux kernel images: verified 4-byte size after a legacy frame
    std::uint64_t trailingBytesIgnored = 0;  // rest of a kernel boot file, admitted only after such a size
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecompressResult Decompress(std::span<const std::byte>, const Limits& = {}) noexcept;
// True when the bytes start with a frame or legacy magic number, possibly after skippable frames.
[[nodiscard]] bool LooksLikeLz4(std::span<const std::byte>) noexcept;

struct CompressOptions {
    int level = 1;               // 1 fast, 2 medium, 3..9 high compression, 10..12 optimal parsing
    std::uint32_t blockKiB = 4096; // 64, 256, 1024 or 4096
    bool linkedBlocks = false;
    bool blockChecksums = false;
};
struct CompressResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// One frame with a content checksum and, when not empty, the content size.
[[nodiscard]] CompressResult Compress(std::span<const std::byte>, const CompressOptions& = {}, const Limits& = {}) noexcept;

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::lz4

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_lz4_register(arken::file_conversion::v1::registry::Registry&);
