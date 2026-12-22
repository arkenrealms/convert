#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// "archive" model: a bounded, memory-resident list of entries shared by archive
// and stream-compression formats (ZIP, TAR, 7z, RAR, gzip, bzip2, xz, zstd, ...).
namespace arken::file_conversion::v1::models {
enum class ArchiveEntryKind : std::uint8_t { file, directory, symlink };
struct ArchiveEntry {
    // UTF-8, '/' separators, relative and normalized: no empty, "." or ".." segments, no
    // leading '/', no backslash, no NUL or control characters, no drive prefix. Directories
    // carry no trailing slash. Readers reject (never rewrite) an entry that breaks this.
    std::string path;
    ArchiveEntryKind kind = ArchiveEntryKind::file;
    std::uint32_t mode = 0;                 // POSIX permission bits; 0 = unknown (writers use 0644 / 0755)
    bool hasModified = false;
    std::int64_t modifiedUnixSeconds = 0;   // valid when hasModified
    std::string linkTarget;                 // symlink only, exactly as stored; never followed or resolved
    std::vector<std::byte> data;            // file only
};
struct Archive {
    std::vector<ArchiveEntry> entries;      // unique paths, archive order
};
// Reader rules: bound entry count (Limits::maximumItems) and total expanded bytes
// (Limits::maximumModelBytes) BEFORE expanding; verify every checksum the format carries;
// reject encrypted entries with a typed failure; reject duplicate paths; hard links become
// file copies within budget; device nodes, FIFOs and sockets are skipped and counted in the report.
// A single-stream compressor (gzip, bzip2, xz, zstd, lz4, brotli) decodes to an Archive: when the
// decompressed payload is a tar stream its entries are expanded, otherwise the archive holds one
// file entry named from the stored name or "data". Its encoder writes the bare compressed
// stream for a one-file archive and a compressed tar otherwise.
} // namespace arken::file_conversion::v1::models
