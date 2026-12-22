#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"

// Lightweight markup writers over the structural document model: reStructuredText, AsciiDoc,
// Org, MediaWiki, Textile, DokuWiki, Jira/Confluence wiki markup and BBCode. Write only,
// memory-only, bounded and deterministic. Literal text is escaped with each syntax's own
// mechanism so it never becomes markup; everything the target cannot express is counted.
namespace arken::fmt::markupw {
inline constexpr std::string_view revision = "arken-fmt-markupw-v1-r1";

enum class Syntax : std::uint32_t { rst, asciidoc, org, mediawiki, textile, dokuwiki, jira, bbcode };
enum class Error : std::uint32_t {
    none,
    invalid_text,     // Text that is not well-formed UTF-8.
    invalid_document, // A block kind the model does not define.
    empty_document,   // Nothing to write: no block holds text.
    item_limit,       // Blocks, runs, line breaks or (padded) table cells exceed maximumItems.
    text_limit,       // Model text exceeds maximumTextBytes.
    output_limit,
    allocation_failed
};
enum class BbcodeHeading : std::uint32_t { h_tags, heading_tag, bold };                 // [h1], [heading=1], [b]
enum class BbcodeEscape : std::uint32_t { zero_width_space, noparse, plain, entity };   // [ZWSP, [noparse], [plain], &#91;
struct Settings {
    bool tableHeader = true; // the first row of a table with at least two rows is its header
    BbcodeHeading bbcodeHeading = BbcodeHeading::h_tags;
    BbcodeEscape bbcodeEscape = BbcodeEscape::zero_width_space;
};
struct Limits {
    std::uint64_t maximumTextBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumItems = 1'000'000; // checked separately for blocks, runs, line breaks and padded table cells
};
// Everything written or not representable. Nothing is dropped without being counted here.
struct Counts {
    std::uint64_t paragraphs = 0, headings = 0, listItems = 0, tables = 0, blockQuotes = 0, codeBlocks = 0,
        thematicBreaks = 0, links = 0;
    std::uint64_t emptyBlocksDropped = 0;       // blocks without visible text (including empty tables)
    std::uint64_t thematicBreaksDropped = 0;    // leading, trailing, repeated, or where the syntax forbids one
    std::uint64_t linksDropped = 0;             // target not http, https, ftp or mailto (text kept), or no text
    std::uint64_t stylesDropped = 0;            // emphasis the syntax cannot nest or place (text kept)
    std::uint64_t lineBreaksFlattened = 0;      // hard breaks written as a space
    std::uint64_t headingLevelsAdjusted = 0, listLevelsAdjusted = 0, listKindsAdjusted = 0;
    std::uint64_t tableCellsPadded = 0;         // ragged rows completed with empty cells
    std::uint64_t controlCharactersDropped = 0; // C0/C1 controls and U+FEFF
    std::uint64_t codeLanguagesDropped = 0;     // label outside [A-Za-z0-9_+.#-]{1,32} or no place for one
    std::uint64_t codeLayoutAdjusted = 0;       // blank edge lines, tabs or indentation the syntax cannot hold
    std::uint64_t zeroWidthSpaces = 0;          // U+200B inserted where the syntax has no other escape
};
struct EncodeResult {
    Error error = Error::none;
    std::string text; // UTF-8, LF, ends with one LF
    Counts counts;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] EncodeResult Encode(Syntax, const arken::document::v1::Document&, const Settings& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::markupw

// Registers rst, asciidoc, org, mediawiki, textile, dokuwiki, jira and bbcode (encoders only).
void arken_fmt_markupw_register(arken::file_conversion::v1::registry::Registry&);
