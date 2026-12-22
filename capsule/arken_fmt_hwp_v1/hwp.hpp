#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_file_conversion_v1/registry.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Hancom Hangul word processor documents, read-only and memory-only:
//   DecodeHwp   HWP 5.x (.hwp): compound file holding deflated record streams
//   DecodeHwpx  HWPX (.hwpx): OWPML, a ZIP package of XML parts
// Both produce the main story as arken::document::v1::Document. See NOTES.md for the profile.
namespace arken::fmt::hwp {
inline constexpr std::string_view revision = "arken-fmt-hwp-v1-r1";
using Bytes = std::span<const std::byte>;

enum class Error : std::uint32_t {
    none,
    source_limit,
    not_hwp,               // no compound file or no HWP FileHeader signature
    not_hwpx,              // not a ZIP archive, or a package without Hangul sections
    unsupported_version,   // HWP 3.x and earlier, or a major version other than 5
    password_protected,
    distribution_document, // read-only distribution document: the text is stored encrypted
    drm_protected,
    invalid_container,     // the compound file itself is damaged (see Result::detail)
    missing_stream,
    corrupt_stream,        // invalid deflate data, or checksum/size mismatch
    corrupt_record,        // record structure of DocInfo or BodyText
    corrupt_text,          // malformed control sequence or text length
    corrupt_table,
    invalid_package,       // damaged ZIP structure
    unsupported_package,   // ZIP64, spanning, or a method other than stored/deflate
    encrypted_package,
    missing_part,
    xml_malformed,
    expansion_limit,       // decompressed data larger than admitted
    record_limit,          // records or XML nodes
    depth_limit,
    item_limit,            // blocks, rows and cells
    model_limit,           // bytes of the decoded document
    allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumExpandedBytes = 256ull * 1024 * 1024; // all decompressed streams or parts together
    std::uint64_t maximumRecords = 20'000'000;                 // HWP records, or XML nodes
    std::uint64_t maximumItems = 1'000'000;                    // blocks + table rows + table cells
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;
    std::uint32_t maximumDepth = 32;                           // tables and text boxes inside each other
};
struct Options {
    // When the body of an HWP 5 file is damaged, return the text of its PrvText preview stream
    // (the first page or so, plain text) instead of the failure. Never applied to protected files.
    bool previewFallback = false;
};

// What was read, and everything that is not in the document.
struct Statistics {
    std::uint64_t sections = 0, paragraphs = 0, headings = 0, listItems = 0, tables = 0, cells = 0;
    std::uint64_t mergedCells = 0;            // covered positions are empty cells
    std::uint64_t nestedTablesFlattened = 0;  // tables inside cells: cells joined by tab, rows by line break
    std::uint64_t captions = 0, textBoxes = 0; // placed next to / after the paragraph that anchors them
    std::uint64_t equationsAsScript = 0;      // equation source text, inline
    std::uint64_t links = 0;
    std::uint64_t emptyParagraphsDropped = 0;
    std::uint64_t footnotesDropped = 0, endnotesDropped = 0, headersDropped = 0, footersDropped = 0;
    std::uint64_t hiddenCommentsDropped = 0, memosDropped = 0, masterPagesDropped = 0;
    std::uint64_t picturesDropped = 0, oleObjectsDropped = 0, drawingsDropped = 0, videosDropped = 0, chartsDropped = 0;
    std::uint64_t formControlsDropped = 0, pageNumbersDropped = 0, layoutControlsDropped = 0;
    std::uint64_t numbersAsDigits = 0;        // automatic numbers whose style (circled, roman, ...) became 1, 2, 3
    std::uint64_t trackedDeletionsDropped = 0; // HWPX: deleted ranges left out
    std::uint64_t reservedCharactersDropped = 0, charactersRepaired = 0;
    std::uint64_t unresolvedStyles = 0;       // references to undefined character or paragraph shapes
    std::uint64_t unknownObjects = 0, unlistedSections = 0;
};
// Report names with values, in a fixed order.
[[nodiscard]] std::vector<std::pair<std::string_view, std::uint64_t>> Entries(const Statistics&);

struct Result {
    Error error = Error::none;
    std::string_view detail;                  // more specific static message, or empty
    arken::document::v1::Document document;
    Statistics statistics;
    std::string version;                      // HWP: "5.0.3.4"; HWPX: empty
    bool compressed = false;                  // HWP
    bool trackedChanges = false;              // HWP: change tracking on; deleted text cannot be told apart
    bool fromPreview = false;                 // Options::previewFallback took effect
    Error bodyError = Error::none;            // why, when fromPreview
    explicit operator bool() const noexcept { return error == Error::none; }
};

[[nodiscard]] bool LooksLikeHwp(Bytes) noexcept;
[[nodiscard]] bool LooksLikeHwpx(Bytes) noexcept;
[[nodiscard]] Result DecodeHwp(Bytes, const Limits& = {}, const Options& = {}) noexcept;
[[nodiscard]] Result DecodeHwpx(Bytes, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::hwp

// Registers the hwp and hwpx formats, their document decoders and samples.
void arken_fmt_hwp_register(arken::file_conversion::v1::registry::Registry&);
