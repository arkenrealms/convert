#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"

// XPS (.xps, ECMA draft / Microsoft XPS 1.0) and OpenXPS (.oxps, ECMA-388): text extraction
// from fixed pages into the canonical document model. Memory-only, bounded, never renders.
// See NOTES.md for the profile and the reading-order rule.
namespace arken::fmt::xps {
inline constexpr std::string_view revision = "arken-fmt-xps-v1-r1";

enum class Error : std::uint32_t {
    none, allocation_failed, source_limit,
    not_xps,               // not a ZIP package, or a package without an XPS fixed representation
    encrypted,             // OLE compound file (rights-managed XPS) or an encrypted ZIP member that is needed
    zip_malformed, zip_unsupported, entry_limit, part_limit, corrupt_data, crc_mismatch,
    ambiguous_part, missing_part, invalid_package,
    xml_malformed, xml_encoding, xml_doctype, xml_limit, unsupported_extension,
    invalid_document, invalid_page,
    document_limit, page_limit, glyph_run_limit, text_limit, work_limit,
    invalid_pages, page_out_of_range, no_text
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint32_t maximumEntries = 65'536;                          // ZIP members
    std::uint64_t maximumPartBytes = 32ull * 1024 * 1024;           // one expanded markup part
    std::uint64_t maximumExpandedBytes = 256ull * 1024 * 1024;      // all markup parts read
    std::uint64_t maximumFontBytes = 32ull * 1024 * 1024;           // one font; a larger one is only estimated
    std::uint64_t maximumTotalFontBytes = 128ull * 1024 * 1024;
    std::uint32_t maximumXmlDepth = 256;
    std::uint32_t maximumXmlAttributes = 128;                       // per element
    std::uint32_t maximumDocuments = 4'096;
    std::uint32_t maximumPages = 20'000;
    std::uint32_t maximumPageGlyphRuns = 250'000;
    std::uint64_t maximumGlyphRuns = 4'000'000;
    std::uint64_t maximumTextBytes = 64ull * 1024 * 1024;           // UTF-8 bytes of glyph run text
    std::uint64_t maximumBlocks = 1'000'000;
    std::uint64_t maximumWork = 1'000'000'000;                      // resource lookups and copies, replayed attributes, link tests
    std::uint64_t maximumResourceItems = 4'000'000;                 // recorded, and separately replayed, brush markup
};
struct Options {
    std::string pages;           // "" = all; "3", "2-5", "7-", "-4", comma-separated; 1-based over the whole sequence
    bool pageBreaks = false;     // a thematic break between consecutive pages
    bool detectHeadings = false; // headings from font-size ratios
};
struct Counts {
    bool openXps = false;
    std::uint64_t documents = 0, pages = 0, pagesRead = 0, pagesWithoutText = 0;
    std::uint64_t glyphRuns = 0;             // runs whose text was used
    std::uint64_t unrecoverableRuns = 0;     // glyph indices without a UnicodeString
    std::uint64_t emptyRuns = 0;             // neither text nor glyph indices
    std::uint64_t duplicateRuns = 0;         // same text over-printed at the same place
    std::uint64_t brushRuns = 0;             // text read from a VisualBrush that fills a path
    std::uint64_t clippedBrushRuns = 0;      // text of a VisualBrush outside the part of it that is shown
    std::uint64_t skippedBrushRuns = 0;      // text in opacity masks, strokes and glyph fills
    std::uint64_t rotatedRuns = 0, rightToLeftRuns = 0, estimatedWidthRuns = 0;
    std::uint64_t reversedRuns = 0;          // left-to-right letters stored backwards in a right-to-left run
    std::uint64_t insertedSpaces = 0;        // spaces inferred from advances inside a run
    std::uint64_t nonFiniteValues = 0;       // infinite or NaN matrix elements read as 0
    std::uint64_t links = 0, unplacedLinks = 0;
    std::uint64_t paths = 0, images = 0;     // graphics left out
    std::uint64_t unknownElements = 0;       // elements of a namespace that is neither known nor ignorable
    std::uint64_t alternateTexts = 0;        // AutomationProperties names left out
    std::uint64_t extraRepresentations = 0;  // further fixed representations in the package
    std::uint64_t paragraphs = 0, headings = 0;
};
struct Result {
    Error error = Error::none;
    arken::document::v1::Document document;
    Counts counts;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] Result Decode(std::span<const std::byte>, const Options& = {}, const Limits& = {}) noexcept;

enum class Variant : std::uint32_t { none, xps, openxps };
// Reads only the ZIP directory and the package relationships.
[[nodiscard]] Variant Identify(std::span<const std::byte>) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::xps

// Registers the formats xps and oxps, their decoders and samples with the converter's registry.
void arken_fmt_xps_register(arken::file_conversion::v1::registry::Registry&);
