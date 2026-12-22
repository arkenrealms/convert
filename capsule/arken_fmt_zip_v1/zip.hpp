#pragma once
#include "arken_file_conversion_v1/models/archive.hpp"
#include "arken_file_conversion_v1/registry.hpp"
#include <span>
#include <string_view>

// ZIP archives over the archive model. Reading is driven by the central directory and every
// local header must agree with it. Memory-only, bounded, never throws.
namespace arken::fmt::zip {
inline constexpr std::string_view revision = "arken-fmt-zip-v1-r1";
using Archive = arken::file_conversion::v1::models::Archive;

enum class Error : std::uint32_t {
    none, source_limit, output_limit, model_limit, entry_limit, allocation_failed,
    not_zip, truncated, malformed_directory, multi_volume, malformed_entry, header_mismatch,
    overlapping_entries, encrypted, unsupported_method, unsupported_feature,
    invalid_deflate_data, size_mismatch, crc_mismatch, implausible_ratio, invalid_link_target,
    unsafe_path, dot_segment_path, invalid_path_encoding, path_limit, duplicate_path, path_conflict,
    invalid_entry, invalid_option
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // declared expanded bytes, names and entry records
    std::uint64_t maximumEntries = 1'000'000;
};
struct ReadOptions {
    // Names without the UTF-8 flag (and without an Info-ZIP Unicode path field) are CP437 by
    // specification; some tools (macOS Archive Utility) store UTF-8 there without the flag.
    bool unflaggedNamesAreUtf8 = false;
};
struct ReadStatistics {
    std::uint64_t files = 0, directories = 0, symlinks = 0;
    std::uint64_t cp437Names = 0;             // non-ASCII names translated from CP437
    std::uint64_t localTimesAssumedUtc = 0;   // entries with a DOS time only, which has no time zone
    std::uint64_t invalidTimesDropped = 0;    // DOS times that are not a calendar time
    std::uint64_t specialEntriesSkipped = 0;  // Unix devices, FIFOs and sockets
    std::uint64_t entryCommentsDropped = 0;
    std::uint64_t extraFieldsDropped = 0;     // entries with an extra field this reader does not interpret
    std::uint64_t subsecondTimesRounded = 0;  // NTFS times floored to seconds
    std::uint64_t ownershipDropped = 0;       // entries with an Info-ZIP Unix owner field
    std::uint64_t archiveCommentBytes = 0;    // dropped
    std::uint64_t trailingBytes = 0;          // data after the archive, ignored
    std::uint64_t prefixBytes = 0;            // data before the archive (self-extractor stub), dropped
    std::uint64_t unreferencedBytes = 0;      // bytes inside the archive that no entry refers to (deleted entries, signing blocks)
};
struct ReadResult {
    Error error = Error::none;
    std::uint64_t entry = 0; // 1-based central directory entry that failed, 0 when not entry-specific
    unsigned method = 0;     // compression method of an unsupported_method failure
    Archive archive;
    ReadStatistics statistics;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct WriteOptions {
    int level = 6;           // 0..9; 0 stores everything
    bool forceZip64 = false; // write ZIP64 records even when not needed (tests)
};
struct WriteResult {
    Error error = Error::none;
    std::uint64_t entry = 0; // 1-based model entry that failed, 0 when not entry-specific
    std::vector<std::byte> bytes;
    std::uint64_t stored = 0, deflated = 0;  // file entries by method
    std::uint64_t timesDropped = 0;          // times that no ZIP field can carry
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] ReadResult ZipRead(std::span<const std::byte>, const ReadOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] WriteResult ZipWrite(const Archive&, const WriteOptions& = {}, const Limits& = {}) noexcept;

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
[[nodiscard]] arken::file_conversion::v1::registry::Failure MakeFailure(Error, std::uint64_t entry = 0, unsigned method = 0);
} // namespace arken::fmt::zip

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_zip_register(arken::file_conversion::v1::registry::Registry&);
