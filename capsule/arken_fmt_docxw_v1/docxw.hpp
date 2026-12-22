#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// DOCX writer: the document block model as a WordprocessingML package (ECMA-376
// transitional). Memory-only, bounded and deterministic: no clock, no random ids.
// Reading .docx is owned by arken_document_extraction_v1. See NOTES.md for the profile.
namespace arken::fmt::docxw {
inline constexpr std::string_view revision = "arken-fmt-docxw-v1-r1";

enum class Error : std::uint32_t {
    none, invalid_font, invalid_font_size, invalid_title, invalid_author, invalid_document,
    block_limit, link_limit, part_limit, output_limit, allocation_failed
};
enum class PageSize : std::uint8_t { a4, letter };

struct Options {
    PageSize pageSize = PageSize::a4;
    std::string font = "Calibri"; // 1..31 characters, no control characters, ',' or ';'
    std::uint32_t fontSize = 11;  // body text in points, 6..72; headings scale with it
    std::string title;            // document properties only; at most 1024 bytes
    std::string author;           // document properties only; at most 1024 bytes
};
struct Limits {
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumPartBytes = 128ull * 1024 * 1024; // each XML part before compression
    std::uint64_t maximumBlocks = 1'000'000;
    std::uint32_t maximumLinks = 65'536;                   // distinct hyperlink targets
};
struct Report {
    std::uint64_t hyperlinks = 0;            // hyperlink elements written
    std::uint64_t linksAsText = 0;           // links whose target is not written; their text is kept
    std::uint64_t linksNormalized = 0;       // targets percent-encoded to make a valid URI reference
    std::uint64_t charactersReplaced = 0;    // characters or bytes XML cannot carry, now U+FFFD
    std::uint64_t carriageReturns = 0;       // CR and CRLF written as one line break
    std::uint64_t levelsClamped = 0;         // heading outside 1..6, list item deeper than 8
    std::uint64_t emptyRowsDropped = 0;      // table rows without cells
    std::uint64_t emptyTablesDropped = 0;    // tables without any cell
    std::uint64_t tablesSplit = 0;           // tables wider than 63 columns, continued in further tables
    std::uint64_t codeLanguagesDropped = 0;
    std::uint64_t codeFormattingDropped = 0; // code runs with bold, italic or a link
    // True when something in the model has no counterpart in the output.
    [[nodiscard]] bool lossy() const noexcept {
        return linksAsText || charactersReplaced || levelsClamped || emptyRowsDropped || emptyTablesDropped
            || tablesSplit || codeLanguagesDropped || codeFormattingDropped;
    }
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] EncodeResult Encode(const arken::document::v1::Document&, const Options& = {}, const Limits& = {}) noexcept;
// The relationship target written for a link: the link itself when it is already a valid
// http, https or mailto reference, a percent-encoded form when only stray characters stand in
// the way, or empty when it must stay plain text.
[[nodiscard]] std::string LinkTarget(std::string_view link);
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::docxw

// Registers the docx encoder (the format itself is built in) and a sample.
void arken_fmt_docxw_register(arken::file_conversion::v1::registry::Registry&);
