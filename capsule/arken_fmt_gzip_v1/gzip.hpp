#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include <optional>

// gzip (RFC 1952) byte streams. Memory-only, bounded, never throws. The archive model side
// (tar payload detection) is arken_fmt_tar_v1/tar.hpp StreamToArchive / ArchiveToStream.
namespace arken::fmt::gzip {
inline constexpr std::string_view revision = "arken-fmt-gzip-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, output_limit, expansion_limit, member_limit, allocation_failed,
    not_gzip, truncated, unsupported_method, reserved_flags, header_crc_mismatch,
    invalid_deflate_data, crc_mismatch, size_mismatch, trailing_data, invalid_option
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumExpandedBytes = 512ull * 1024 * 1024; // total over all members
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumMembers = 1'000'000;
};
struct DecompressResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;             // members concatenated
    std::string name;                         // first member's stored name as UTF-8 (UTF-8 kept, otherwise read as Latin-1); may be unsafe
    std::optional<std::int64_t> modified;     // first member's MTIME when not 0
    std::uint64_t members = 0;
    std::uint64_t commentsDropped = 0, extraFieldsDropped = 0;
    std::uint64_t laterNamesDropped = 0;      // names stored by members after the first
    std::uint64_t zeroPaddingBytes = 0;       // zero bytes after the last member (tape padding)
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecompressResult Decompress(std::span<const std::byte>, const Limits& = {}) noexcept;

struct CompressOptions {
    int level = 6;    // 0..9
    std::string name; // stored when not empty; must not contain NUL
};
struct CompressResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// One member, MTIME 0, OS 255 (unknown): the same input and options give the same bytes.
[[nodiscard]] CompressResult Compress(std::span<const std::byte>, const CompressOptions& = {}, const Limits& = {}) noexcept;

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::gzip

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_gzip_register(arken::file_conversion::v1::registry::Registry&);
