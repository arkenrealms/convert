#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_file_conversion_v1/models/archive.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Microsoft TNEF ("winmail.dat", MS-OXTNEF) and Apple Mail message files (.emlx).
// Memory-only and bounded: every declared length is checked against the bytes that remain
// before it is used, and nothing is allocated from a declared size alone.
namespace arken::fmt::tnef {
inline constexpr std::string_view revision = "arken-fmt-tnef-v1-r1";
using Bytes = std::span<const std::byte>;
namespace registry = arken::file_conversion::v1::registry;

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // bytes copied or decoded into the model
    std::uint64_t maximumItems = 1'000'000;                 // attributes, properties, entries, blocks
    std::uint32_t maximumDepth = 8;                         // embedded messages opened below the outer one
};
struct Options {
    bool lossy = false;           // replace text that cannot be decoded with U+FFFD instead of failing
    bool verifyChecksums = true;  // false: a wrong or cut-off final attribute checksum is counted, not rejected
    bool expandEmbedded = false;  // archive only: open embedded messages into directories
};
template <class T> struct Result {
    std::optional<registry::Failure> failure;
    T value{};
    registry::Report report;
    explicit operator bool() const noexcept { return !failure; }
};
using ArchiveResult = Result<arken::file_conversion::v1::models::Archive>;
using DocumentResult = Result<arken::document::v1::Document>;
using RtfResult = Result<std::string>;

[[nodiscard]] bool LooksLikeTnef(Bytes) noexcept; // signature 0x223E9F78
[[nodiscard]] bool LooksLikeEmlx(Bytes) noexcept; // byte count, a message of that length, then a property list

// body.txt / body.html / body.rtf for every body the message carries, then every attachment.
[[nodiscard]] ArchiveResult ReadTnefArchive(Bytes, const Options& = {}, const Limits& = {});
// Subject heading, table of attachments, body text (plain text, else HTML, else RTF).
[[nodiscard]] DocumentResult ReadTnefDocument(Bytes, const Options& = {}, const Limits& = {});
// message.eml (exactly the counted bytes) and metadata.plist (exactly the trailing property list).
[[nodiscard]] ArchiveResult ReadEmlx(Bytes, const Limits& = {});
// PR_RTF_COMPRESSED (MS-OXRTFCP): "LZFu" compressed or "MELA" stored, CRC checked.
[[nodiscard]] RtfResult DecompressRtf(Bytes, std::uint64_t maximumOutputBytes);
} // namespace arken::fmt::tnef

// Registers the formats "tnef" and "emlx" with their decoders and samples.
void arken_fmt_tnef_register(arken::file_conversion::v1::registry::Registry&);
