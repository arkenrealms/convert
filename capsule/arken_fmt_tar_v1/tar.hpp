#pragma once
#include "arken_format_contract_v1/models/archive.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include "arken_fmt_tar_v1/archive_rules.hpp"
#include <optional>
#include <span>
#include <string_view>

// tar archives over the archive model: v7, ustar, star, GNU and pax reading, deterministic
// ustar (plus pax records when needed) writing. Memory-only, bounded, never throws.
//
// Other capsules link arken_fmt_tar_v1 (LINK arken_fmt_tar_v1, and name it in
// private_dependencies) for three things:
//   - TarRead / TarWrite;
//   - StreamToArchive / ArchiveToStream: the archive model's convention for single-stream
//     compressors (gzip, bzip2, xz, zstd, lz4, brotli). Such a capsule only compresses and
//     expands bytes, bounded by Limits::maximumModelBytes, and these do the rest;
//   - archive_rules.hpp: the model's path rules.
namespace arken::fmt::tar {
inline constexpr std::string_view revision = "arken-fmt-tar-v1-r1";
using Archive = arken::file_conversion::v1::models::Archive;

enum class Error : std::uint32_t {
    none, source_limit, output_limit, model_limit, entry_limit, allocation_failed,
    not_tar, truncated, invalid_checksum, invalid_header, invalid_extended_header,
    unsupported_global_header, unsupported_entry_type, sparse_file, multi_volume,
    broken_hard_link, invalid_link_target,
    unsafe_path, dot_segment_path, invalid_path_encoding, path_limit, duplicate_path, path_conflict,
    invalid_entry
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // entry data, names and entry records
    std::uint64_t maximumEntries = 1'000'000;               // every tar header counts
    std::uint64_t maximumMetadataBytes = 1024 * 1024;       // one pax header or GNU long name
};
[[nodiscard]] Limits LimitsFrom(const arken::file_conversion::v1::registry::Limits&) noexcept;

// What reading saw, dropped or approximated.
struct ReadStatistics {
    std::uint64_t files = 0, directories = 0, symlinks = 0;
    std::uint64_t hardLinksCopied = 0;        // materialised as copies of the earlier entry
    std::uint64_t specialEntriesSkipped = 0;  // devices, FIFOs, and hard links to them
    std::uint64_t metadataEntriesSkipped = 0; // volume labels, Solaris ACLs, GNU dump directory lists
    std::uint64_t globalHeadersIgnored = 0;
    std::uint64_t paxRecordsDropped = 0;      // extended attributes, ACLs, atime, owner names, comments, ...
    std::uint64_t ownershipDropped = 0;       // entries that carried an owner other than numeric 0 without names
    std::uint64_t subsecondTimesRounded = 0;  // fractional mtime floored to seconds
    std::uint64_t trailingBytesIgnored = 0;   // bytes from the first non-zero byte after the end marker
};
struct ReadResult {
    Error error = Error::none;
    std::uint64_t entry = 0; // 1-based tar header number that failed, 0 when not entry-specific
    Archive archive;
    ReadStatistics statistics;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct WriteResult {
    Error error = Error::none;
    std::uint64_t entry = 0; // 1-based model entry that failed, 0 when not entry-specific
    std::vector<std::byte> bytes;
    std::uint64_t paxHeaders = 0;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] ReadResult TarRead(std::span<const std::byte>, const Limits& = {}) noexcept;
[[nodiscard]] WriteResult TarWrite(const Archive&, const Limits& = {}) noexcept;
// True when the bytes start with a valid tar header (checksum verified). An all-zero (empty) tar is not recognised.
[[nodiscard]] bool LooksLikeTar(std::span<const std::byte>) noexcept;

// Decompressed payload of a single-stream compressor -> Archive. A tar payload is expanded
// (a malformed or inadmissible one is a failure, not a raw file) unless expandTar is false;
// anything else becomes one file entry named `storedName` when that is an admissible model
// path, otherwise "data". `modified` is the stream's own timestamp, used only for that entry.
struct StreamArchive {
    Error error = Error::none;
    std::uint64_t entry = 0;
    Archive archive;
    bool tarPayload = false;
    bool storedNameIgnored = false; // a stored name was present but is not an admissible path
    ReadStatistics statistics;      // filled for tar payloads
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] StreamArchive StreamToArchive(std::vector<std::byte> payload, std::string_view storedName = {},
    std::optional<std::int64_t> modified = std::nullopt, bool expandTar = true, const Limits& = {}) noexcept;

// Archive -> bytes a single-stream compressor must compress: the bare file for an archive that
// holds exactly one file (unless forceTar), a tar otherwise. `payload` may view the archive's
// own entry data, so the archive must outlive this value.
struct StreamPayload {
    Error error = Error::none;
    std::uint64_t entry = 0;
    std::span<const std::byte> payload;
    bool tarPayload = false;
    std::string fileName;          // bare file only: last path segment, UTF-8
    bool metadataDropped = false;  // bare file only: directory, mode or time that the stream cannot carry
    explicit operator bool() const noexcept { return error == Error::none; }
    StreamPayload() = default;
    StreamPayload(StreamPayload&&) = default;
    StreamPayload& operator=(StreamPayload&&) = default;
    std::vector<std::byte> storage; // owns a tar payload
};
// maximumOutputBytes bounds the uncompressed tar here; pass a larger bound than the compressed budget when wanted.
[[nodiscard]] StreamPayload ArchiveToStream(const Archive&, bool forceTar = false, const Limits& = {}) noexcept;

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
// Registry failure with the entry number appended to the message when known.
[[nodiscard]] arken::file_conversion::v1::registry::Failure MakeFailure(Error, std::uint64_t entry = 0);
[[nodiscard]] Error FromPathError(archive_rules::PathError) noexcept;
[[nodiscard]] Error FromTreeError(archive_rules::TreeError) noexcept;
// Entry counts always; every other counter only when it is not zero.
void AppendReport(arken::file_conversion::v1::registry::Report&, const ReadStatistics&);
} // namespace arken::fmt::tar

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_tar_register(arken::file_conversion::v1::registry::Registry&);
