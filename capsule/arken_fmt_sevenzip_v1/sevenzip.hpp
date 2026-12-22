#pragma once
#include "arken_file_conversion_v1/models/archive.hpp"
#include "arken_file_conversion_v1/registry.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// 7z archives over the archive model, on the public-domain LZMA SDK. Memory-only, bounded,
// never throws. See NOTES.md for the profile.
namespace arken::fmt::sevenzip {
inline constexpr std::string_view revision = "arken-fmt-sevenzip-v1-r1";
using Archive = arken::file_conversion::v1::models::Archive;

enum class Error : std::uint32_t {
    none, source_limit, not_sevenzip, truncated, unsupported_version, invalid_checksum, invalid_header,
    unsupported_header, header_limit, entry_limit, model_limit, method_memory_limit, encrypted,
    unsupported_method, unsupported_coder_graph, corrupt_data, missing_name, anti_item, unsafe_path,
    dot_segment_path, invalid_path_encoding, path_limit, duplicate_path, path_conflict,
    invalid_link_target, invalid_entry, time_range, invalid_level, output_limit, allocation_failed, internal_error
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // all folders expanded, plus names and entry records
    std::uint64_t maximumEntries = 1'000'000;               // also bounds folders and packed streams
    std::uint64_t maximumHeaderBytes = 256ull * 1024 * 1024; // decoded header (also bounded by maximumModelBytes)
    std::uint64_t maximumMethodMemoryBytes = 1024ull * 1024 * 1024; // PPMd model memory asked for by a coder
};
struct ReadStatistics {
    std::uint64_t files = 0, directories = 0, symlinks = 0, folders = 0, dataBytes = 0;
    std::string methods;                         // distinct content methods, first use order: "LZMA2+BCJ"
    std::uint64_t specialEntriesSkipped = 0;     // Unix devices, FIFOs, sockets
    std::uint64_t reparsePointsAsFiles = 0;      // Windows reparse points without a Unix mode: kept as plain files
    std::uint64_t entriesWithoutChecksum = 0;    // non-empty entries that carry no CRC, theirs or their folder's
    std::uint64_t windowsAttributesDropped = 0;  // entries with read-only, hidden or system and no Unix mode
    std::uint64_t creationTimesDropped = 0, accessTimesDropped = 0;
    std::uint64_t subsecondTimesRounded = 0;     // mtime floored to seconds
    std::uint64_t propertiesDropped = 0;         // comment, start position and unknown header properties
    std::uint64_t unnamedEntries = 0;            // no stored names: one entry is called "data", several "data-1", "data-2", ...
    std::uint64_t trailingBytesIgnored = 0;      // bytes after the header
};
struct ReadResult {
    Error error = Error::none;
    std::uint64_t entry = 0;   // 1-based archive entry that failed, 0 when not entry-specific
    std::uint64_t method = 0;  // unsupported_method, method_memory_limit: the coder's method id
    Archive archive;
    ReadStatistics statistics;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct WriteResult {
    Error error = Error::none;
    std::uint64_t entry = 0;
    std::vector<std::byte> bytes;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] ReadResult Read(std::span<const std::byte>, const Limits& = {}) noexcept;
// One solid LZMA2 folder (single-threaded, level 0..9, dictionary at most 32 MiB) and a plain header.
[[nodiscard]] WriteResult Write(const Archive&, int level = 5, const Limits& = {}) noexcept;
[[nodiscard]] bool LooksLikeSevenZip(std::span<const std::byte>) noexcept; // the six-byte signature

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
// "Deflate", "BZip2", ... or an empty view for an id this capsule cannot name.
[[nodiscard]] std::string_view MethodName(std::uint64_t id) noexcept;
[[nodiscard]] arken::file_conversion::v1::registry::Failure MakeFailure(Error, std::uint64_t entry = 0, std::uint64_t method = 0);
} // namespace arken::fmt::sevenzip

void arken_fmt_sevenzip_register(arken::file_conversion::v1::registry::Registry&);
