#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

// PDF 1.0-2.0 text extraction into the structural document model. Memory-only and bounded:
// the reader never renders a page, never decodes an image, never runs scripts and never
// follows an external reference. See NOTES.md for the profile.
namespace arken::fmt::pdf {
inline constexpr std::string_view revision = "arken-fmt-pdf-v1-r1";

enum class Error : std::uint32_t {
    none,
    source_limit,
    wrong_magic,            // no "%PDF-" in the first 1024 bytes
    damaged_structure,      // no usable catalog, page tree or trailer, or a referenced part is missing
    corrupt_stream,         // a page content or form stream cannot be decoded completely
    unsupported_filter,     // page content behind an unknown or image-only filter
    encrypted,              // a user password is required
    unsupported_encryption, // a security handler, version or crypt filter outside the profile
    object_limit,
    expansion_limit,        // decoded stream bytes
    page_limit,
    nesting_limit,
    work_limit,             // parsing or content-operator budget
    text_limit,             // extracted glyphs, text bytes or blocks
    no_text,                // the selected pages hold no text (for example scanned images)
    text_unmapped,          // text exists but no glyph has a Unicode mapping
    invalid_options,
    page_range,             // the requested pages do not exist
    allocation_failed
};

struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumObjects = 8'000'000;                    // cross-reference entries
    std::uint64_t maximumStreamBytes = 128ull * 1024 * 1024;     // one decoded stream
    std::uint64_t maximumExpandedBytes = 512ull * 1024 * 1024;   // all decoded streams together
    std::uint32_t maximumPages = 100'000;
    std::uint32_t maximumPageTreeDepth = 128;
    std::uint32_t maximumFormDepth = 16;
    std::uint32_t maximumGraphicsStates = 512;
    std::uint64_t maximumOperators = 100'000'000;                // executed content operators
    std::uint64_t maximumParsedBytes = 2048ull * 1024 * 1024;    // object bytes scanned, including repeats
    std::uint32_t maximumPageGlyphs = 2'000'000;
    std::uint64_t maximumGlyphs = 50'000'000;
    std::uint64_t maximumTextBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumBlocks = 1'000'000;
};
struct DecodeOptions {
    bool pageBreaks = false;    // thematic break between pages
    bool detectHeadings = true; // headings from font-size ratios
    std::uint32_t firstPage = 1;
    std::uint32_t lastPage = 0; // 0: through the last page
};
struct Statistics {
    std::string version;
    std::uint32_t pages = 0, pagesRead = 0;
    bool encrypted = false, repaired = false;
    std::uint64_t glyphs = 0;                 // mapped glyphs, including spaces
    std::uint64_t unmappedGlyphs = 0;         // emitted as U+FFFD
    std::uint64_t unmappedPredefinedCMap = 0; // the part of the above under predefined CJK CMaps
    std::uint64_t assumedEncodingGlyphs = 0;  // decoded through a default encoding the file did not state
    std::uint64_t outsidePageGlyphs = 0, duplicateGlyphs = 0, invisibleGlyphs = 0, hiddenLayerGlyphs = 0;
    std::uint64_t controlCharacters = 0;      // mapped to a control character and dropped
    std::uint64_t imagesSkipped = 0, annotationsRead = 0, fontProblems = 0, hyphensJoined = 0;
    std::uint64_t unfinishedStreams = 0;      // deflate data without its end, decoded to the last byte
    std::uint64_t fontTableGlyphs = 0;        // mapped through the embedded font's own character table
    std::uint64_t missingObjects = 0, contentIssues = 0;
    std::uint64_t paragraphs = 0, headings = 0;
    std::uint64_t fieldsWithoutAppearance = 0; // form values that only a viewer would draw, not read
    std::uint64_t commentsDropped = 0;         // annotation comments, not read
    bool outlineDropped = false, attachmentsDropped = false, xfaPresent = false;
};
struct DecodeResult {
    Error error = Error::none;
    arken::document::v1::Document document;
    Statistics statistics;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const DecodeOptions& = {}, const Limits& = {}) noexcept;
// "7", "1-5" or "3-" (1-based, inclusive).
[[nodiscard]] bool ParsePageRange(std::string_view, DecodeOptions&) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::pdf

void arken_fmt_pdf_register(arken::file_conversion::v1::registry::Registry&);
