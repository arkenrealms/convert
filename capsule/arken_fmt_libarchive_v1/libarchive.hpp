#pragma once
#include "arken_format_contract_v1/models/archive.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include <cstdint>
#include <span>
#include <string_view>

// Read-only archive formats over the archive model, through a pinned libarchive reader build:
// RAR 4 and 5, Microsoft Cabinet, LHA/LZH, cpio, ar and ISO 9660. Memory-only, bounded, never
// throws. No writers. See NOTES.md for the profile of each format.
namespace arken::fmt::libarchive {
inline constexpr std::string_view revision = "arken-fmt-libarchive-v1-r1";
using Archive = arken::file_conversion::v1::models::Archive;

enum class Format : std::uint32_t { rar, cab, lha, cpio, ar, iso };

enum class Error : std::uint32_t {
    none, source_limit, model_limit, entry_size_limit, entry_limit, allocation_failed,
    wrong_format, unsupported_variant, unsupported_compression, unsupported_filter, dictionary_limit,
    encrypted, multi_volume, solid_archive, unsupported_entry_type,
    truncated, corrupt, invalid_header, checksum_mismatch, size_mismatch,
    broken_hard_link, invalid_link_target,
    unsafe_path, dot_segment_path, invalid_path_encoding, path_limit, duplicate_path, path_conflict
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // entry data, names and entry records
    std::uint64_t maximumEntryBytes = 512ull * 1024 * 1024; // one expanded file
    std::uint64_t maximumEntries = 1'000'000;               // every stored entry counts
};
[[nodiscard]] Limits LimitsFrom(const arken::file_conversion::v1::registry::Limits&) noexcept;

// What reading saw, dropped or approximated.
struct ReadStatistics {
    std::uint64_t files = 0, directories = 0, symlinks = 0;
    std::uint64_t hardLinksCopied = 0;        // materialised as copies of the linked entry
    std::uint64_t specialEntriesSkipped = 0;  // devices, FIFOs, sockets
    std::uint64_t rootEntriesSkipped = 0;     // the "." directory that names the archive root itself
    std::uint64_t symbolTablesSkipped = 0;    // ar symbol and long-name tables
    std::uint64_t junctionsAsSymlinks = 0;    // RAR 5 Windows junctions
    std::uint64_t commentsDropped = 0;        // RAR archive and file comments
    std::uint64_t streamsDropped = 0;         // RAR NTFS alternate data streams
    std::uint64_t serviceRecordsDropped = 0;  // RAR recovery, ACL, authenticity and other service records
    std::uint64_t ownershipDropped = 0;       // entries that carried an owner
    std::uint64_t attributesDropped = 0;      // entries with DOS attributes or file flags beyond the mode
    std::uint64_t subsecondTimesRounded = 0;
    std::uint64_t trailingBytesIgnored = 0;   // bytes after the archive, from the first non-zero one
    bool endMarkerMissing = false;            // RAR 4 file without an end-of-archive block (older writers)
    bool localTimesReadAsUtc = false;         // the format stores DOS local times without a zone
    bool udfIgnored = false;                  // ISO image that also carries a UDF file system
    bool bootRecordDropped = false;           // ISO image with an El Torito boot record
    std::string_view variant;                 // "rar5", "cpio-newc", "iso9660-rockridge", ...; may be empty
};
struct ReadResult {
    Error error = Error::none;
    std::uint64_t entry = 0; // 1-based stored entry that failed, 0 when not entry-specific
    Archive archive;
    ReadStatistics statistics;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] ReadResult Read(Format, std::span<const std::byte>, const Limits& = {}) noexcept;
// Signature check only. Self-extracting executables are not recognised.
[[nodiscard]] bool LooksLike(Format, std::span<const std::byte>) noexcept;
[[nodiscard]] std::string_view FormatId(Format) noexcept; // registry id
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
[[nodiscard]] arken::file_conversion::v1::registry::Failure MakeFailure(Error, std::uint64_t entry = 0);
void AppendReport(arken::file_conversion::v1::registry::Report&, const ReadStatistics&);

// Hand-built stored (uncompressed) archive with "docs/hello.txt" (and more where the format has it).
[[nodiscard]] std::vector<std::byte> SampleArchive(Format);
} // namespace arken::fmt::libarchive

// Registers rar, cab, lha, cpio, ar and iso with their decoders and samples.
void arken_fmt_libarchive_register(arken::file_conversion::v1::registry::Registry&);
