#pragma once
#include "arken_file_conversion_v1/models/archive.hpp"
#include "arken_file_conversion_v1/registry.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Microsoft Compound File Binary ([MS-CFB], OLE2 structured storage): the container of legacy
// .doc, .xls, .ppt, .msg and .msi files. Read-only, memory-only, bounded.
//
//   auto opened = cfb::Open(bytes);                       // `bytes` must outlive opened.file
//   if (!opened) return fail(cfb::ErrorCode(opened.error), cfb::ErrorMessage(opened.error));
//   auto stream = opened.file.read("WordDocument");       // or "ObjectPool/_123/\x01Ole"
//   if (!stream) ...                                      // stream.error == Error::not_found, ...
//   use(stream.bytes);
namespace arken::fmt::cfb {
inline constexpr std::string_view revision = "arken-fmt-cfb-v1-r1";
using Bytes = std::span<const std::byte>;

enum class Error : std::uint32_t {
    none,
    source_limit,         // larger than Limits::maximumSourceBytes
    truncated,            // a referenced sector or needed bytes lie past the end of the file
    wrong_magic,
    invalid_header,
    unsupported_version,  // sector size other than 512/4096, mini sector size other than 64
    sector_limit,
    corrupt_fat,          // DIFAT, FAT or mini FAT is malformed
    corrupt_chain,        // sector chain is cyclic, ends early or leaves the allocation table
    corrupt_directory,    // malformed entry, bad link, or an entry reached twice (cycle)
    entry_limit,
    depth_limit,
    stream_limit,
    not_found,
    not_a_stream,
    duplicate_path,       // archive decoding only: two siblings share one name
    allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumSectors = 4ull * 1024 * 1024;  // sectors in the file
    std::uint64_t maximumEntries = 262'144;             // storages + streams, root excluded
    std::uint64_t maximumStreamBytes = 512ull * 1024 * 1024; // one stream returned by read()
    std::uint32_t maximumDepth = 128;                   // nesting; children of the root are at depth 1
};

enum class EntryKind : std::uint8_t { root, storage, stream };
inline constexpr std::uint32_t noEntry = 0xffffffffu;
struct Entry {
    std::string name;                      // UTF-8, exactly as stored: may hold control characters
                                           // ("\x05SummaryInformation"); unpaired surrogates become U+FFFD
    EntryKind kind = EntryKind::stream;
    std::uint32_t parent = noEntry;        // index into File::entries(); noEntry for the root
    std::uint32_t depth = 0;               // 0 for the root
    std::vector<std::uint32_t> children;   // indexes, in directory-tree order; empty for streams
    std::uint64_t size = 0;                // stream bytes; 0 for storages and the root
    std::uint32_t startSector = 0;
    std::array<std::uint8_t, 16> classId{}; // as stored; see ClassIdText
    std::uint32_t stateBits = 0;
    std::uint64_t created = 0, modified = 0; // FILETIME (100 ns since 1601-01-01), 0 = not set
    bool nameRepaired = false;             // an unpaired surrogate was replaced
};
struct ReadResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct OpenResult;

// An opened container. Borrows the source bytes given to Open(): they must outlive it.
// All members are const and safe to call from several threads.
class File {
public:
    // entries()[0] is the root; a parent always precedes its children (depth-first order).
    [[nodiscard]] const std::vector<Entry>& entries() const noexcept { return entries_; }
    // '/'-separated names from the `base` storage ("" is `base` itself). Exact name first, then
    // the case-insensitive match the format prescribes. noEntry when absent. A stored name
    // that itself contains '/' (illegal) is reachable only through Entry::children.
    [[nodiscard]] std::uint32_t find(std::string_view path, std::uint32_t base = 0) const noexcept;
    [[nodiscard]] bool contains(std::string_view path) const noexcept { return find(path) != noEntry; }
    // Complete stream content, or an error with no bytes.
    [[nodiscard]] ReadResult read(std::uint32_t entry) const noexcept;
    [[nodiscard]] ReadResult read(std::string_view path, std::uint32_t base = 0) const noexcept;
    // Names joined with '/', "" for the root.
    [[nodiscard]] std::string path(std::uint32_t entry) const;

    [[nodiscard]] std::uint32_t majorVersion() const noexcept { return majorVersion_; }
    [[nodiscard]] std::uint32_t sectorSize() const noexcept { return sectorSize_; }
    [[nodiscard]] std::uint64_t sourceBytes() const noexcept { return source_.size(); }
    // Directory slots in use that no storage links to (deleted leftovers); not
    // in entries().
    [[nodiscard]] std::uint32_t orphanEntries() const noexcept { return orphans_; }
    // Harmless deviations from [MS-CFB] that were tolerated (see NOTES.md).
    [[nodiscard]] std::uint32_t anomalies() const noexcept { return anomalies_; }

private:
    friend OpenResult Open(Bytes, const Limits&) noexcept;
    struct Parser;
    Bytes source_;
    Limits limits_;
    std::vector<Entry> entries_;
    std::vector<std::uint32_t> fat_, miniFat_, miniSectors_; // miniSectors_: sectors holding the mini stream
    std::uint64_t sectorCount_ = 0;
    std::uint32_t majorVersion_ = 0, sectorSize_ = 0, orphans_ = 0, anomalies_ = 0;
};
struct OpenResult {
    Error error = Error::none;
    File file;
    explicit operator bool() const noexcept { return error == Error::none; }
};

[[nodiscard]] bool HasSignature(Bytes) noexcept; // D0 CF 11 E0 A1 B1 1A E1
// Parses the header, allocation tables and directory. Stream data is only touched by read().
[[nodiscard]] OpenResult Open(Bytes source, const Limits& = {}) noexcept;
OpenResult Open(std::vector<std::byte>&&, const Limits& = {}) = delete; // the file would outlive its bytes

// "00020906-0000-0000-C000-000000000046"
[[nodiscard]] std::string ClassIdText(const std::array<std::uint8_t, 16>&);
// Percent-escapes (%XX per UTF-8 byte) control characters and any of % / \ : * ? " < > |, and the
// names "." and "..". The empty name becomes a lone "%".
[[nodiscard]] std::string EscapeName(std::string_view name);

struct ArchiveResult {
    Error error = Error::none;
    arken::file_conversion::v1::models::Archive archive;
    std::uint64_t streams = 0, storages = 0, streamBytes = 0;
    std::uint64_t namesEscaped = 0, namesRepaired = 0;
    std::uint64_t classIdsDropped = 0, stateBitsDropped = 0, timestampsDropped = 0;
    std::uint64_t timestampsRounded = 0; // modification times cut to whole seconds
    explicit operator bool() const noexcept { return error == Error::none; }
};
// Every stream and storage as an archive entry at its escaped path. `maximumBytes` bounds the total
// of all stream bytes and paths, checked before each copy.
[[nodiscard]] ArchiveResult ToArchive(const File&, std::uint64_t maximumBytes) noexcept;

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::cfb

// Registers the format, its archive decoder and a sample with the converter's registry.
void arken_fmt_cfb_register(arken::file_conversion::v1::registry::Registry&);
