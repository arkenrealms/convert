#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"

// Lightweight markup readers into the structural document model: reStructuredText, Org,
// MediaWiki, AsciiDoc and Textile. Read only, memory-only, bounded and deterministic.
// Every UTF-8 text is a valid source: a construct outside the profile (NOTES.md) stays as
// literal text and everything flattened or dropped is counted.
namespace arken::fmt::markupr {
inline constexpr std::string_view revision = "arken-fmt-markupr-v1-r1";

enum class Syntax : std::uint32_t { rst, org, mediawiki, asciidoc, textile };
enum class Error : std::uint32_t {
    none,
    source_limit,
    invalid_text,     // Not UTF-8, or it holds a NUL character.
    empty_document,   // No visible text remains.
    item_limit,       // Blocks, runs, rows or cells exceed maximumItems.
    line_limit,       // Source lines (with the copies nested blocks need) exceed maximumLines.
    text_limit,       // Text of the model or of an expansion exceeds maximumTextBytes.
    complexity_limit, // Pathological markup needs more steps than the work budget admits.
    allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumTextBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumItems = 1'000'000;
    std::uint64_t maximumLines = 4'000'000;
    std::uint64_t workPerByte = 100; // steps admitted per source byte, on top of ten million
};
// Blocks produced, then everything flattened, resolved or dropped.
struct Counts {
    std::uint64_t paragraphs = 0, headings = 0, listItems = 0, tables = 0, blockQuotes = 0, codeBlocks = 0,
        thematicBreaks = 0, links = 0;
    std::uint64_t commentsDropped = 0;
    std::uint64_t metadataDropped = 0;            // attribute entries, keywords, categories, magic words, header lines
    std::uint64_t drawersDropped = 0;             // Org drawers and planning lines
    std::uint64_t templatesDropped = 0;           // MediaWiki {{...}}, nested ones included
    std::uint64_t referencesDropped = 0;          // MediaWiki <ref>
    std::uint64_t macrosDropped = 0;              // AsciiDoc block macros, includes and icons
    std::uint64_t conditionalLinesSkipped = 0;    // AsciiDoc ifdef/ifndef branches not taken
    std::uint64_t todoKeywordsDropped = 0, tagsDropped = 0, prioritiesDropped = 0; // Org headlines
    std::uint64_t htmlTagsDropped = 0;            // tag removed, content kept
    std::uint64_t hiddenTextDropped = 0;          // content the syntax itself hides (<includeonly>, export snippets)
    std::uint64_t attributesDropped = 0;          // block attribute lines and directive options
    std::uint64_t anchorsDropped = 0;             // link targets inside the document
    std::uint64_t controlCharactersDropped = 0, zeroWidthSpacesDropped = 0;
    std::uint64_t literalConstructs = 0;          // directives and raw blocks kept as preformatted source
    std::uint64_t fieldsKept = 0;                 // rst field and option list entries kept as text
    std::uint64_t definitionsFlattened = 0;       // definition list entries written as paragraphs
    std::uint64_t admonitions = 0;                // notes and warnings: a label paragraph, then the content
    std::uint64_t footnotesKept = 0;              // footnote text kept in place
    std::uint64_t captionsKept = 0;               // block titles and table captions kept as paragraphs
    std::uint64_t imagesReplaced = 0;             // image replaced by its alternative text or address
    std::uint64_t internalLinksFlattened = 0;     // link inside the document or wiki: text only
    std::uint64_t inlineCodeFlattened = 0;        // the model has no inline code
    std::uint64_t stylesDropped = 0;              // underline, strike, superscript, roles, ...: text kept
    std::uint64_t unclosedMarkup = 0;             // opening mark without its end, kept as text
    std::uint64_t itemParagraphsJoined = 0;       // later paragraphs of a list item, joined by a line break
    std::uint64_t indentsFlattened = 0;           // MediaWiki ':' indentation
    std::uint64_t cellBlocksFlattened = 0;        // paragraphs, lists or tables inside a cell
    std::uint64_t mergedCellsExpanded = 0;        // empty cells standing for a row or column span
    std::uint64_t headingLevelsClamped = 0, listLevelsClamped = 0;
    std::uint64_t deepBlocksFlattened = 0;        // nesting beyond 24 levels kept as preformatted source
};
struct DecodeResult {
    Error error = Error::none;
    arken::document::v1::Document document;
    Counts counts;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(Syntax, std::span<const std::byte>, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
// Report names in order; the block counts always, the others only when not zero.
[[nodiscard]] std::vector<std::pair<std::string_view, std::uint64_t>> Entries(const Counts&);
} // namespace arken::fmt::markupr

// Registers decoders and samples for rst, org, mediawiki, asciidoc and textile. The formats
// themselves are registered by arken_fmt_markupw_v1.
void arken_fmt_markupr_register(arken::file_conversion::v1::registry::Registry&);
