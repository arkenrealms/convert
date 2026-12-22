#pragma once
#include "arken_format_contract_v1/registry.hpp"

// bzip2 byte streams. Memory-only, bounded, never throws. The archive model side (tar payload
// detection) is arken_fmt_tar_v1/tar.hpp StreamToArchive / ArchiveToStream.
namespace arken::fmt::bzip2 {
inline constexpr std::string_view revision = "arken-fmt-bzip2-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, output_limit, expansion_limit, stream_limit, allocation_failed,
    not_bzip2, unsupported_version, truncated, corrupt_data, trailing_data, invalid_option
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumExpandedBytes = 512ull * 1024 * 1024; // total over all streams
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumStreams = 1'000'000;
};
struct DecompressOptions {
    bool ignoreTrailingData = false; // accept (and count) bytes after the last stream, as the bzip2 tool does
};
struct DecompressResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;         // streams concatenated
    std::uint64_t streams = 0;
    std::uint64_t zeroPaddingBytes = 0;   // zero bytes after the last stream (tape padding)
    std::uint64_t trailingBytesIgnored = 0;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecompressResult Decompress(std::span<const std::byte>, const DecompressOptions& = {}, const Limits& = {}) noexcept;

struct CompressResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// One stream with blocks of level * 100,000 bytes (1..9): the same input and level give the same bytes,
// and the same bytes as the bzip2 1.0.x command.
[[nodiscard]] CompressResult Compress(std::span<const std::byte>, int level = 9, const Limits& = {}) noexcept;

// True when the bytes start with a stream header followed by a block or end-of-stream marker.
[[nodiscard]] bool LooksLikeBzip2(std::span<const std::byte>) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::bzip2

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_bzip2_register(arken::file_conversion::v1::registry::Registry&);
