#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Deterministic, memory-only EPUB 3.3 writer over the block document model, with an
// EPUB 2 NCX so that older reading systems still get a table of contents. The same
// document, options and limits always give the same bytes: no clock, no randomness.
namespace arken::fmt::epubw {
inline constexpr std::string_view revision = "arken-fmt-epubw-v1-r1";

enum class Error : std::uint32_t {
    none = 0,
    invalid_options,
    invalid_model,     // An unknown block kind.
    empty_document,    // Nothing to write: no block holds text, a table cell or a rule.
    block_limit,
    cell_limit,        // Table rows, or cells, over maximumTableCells.
    content_limit,     // Uncompressed package content over maximumExpandedBytes.
    output_limit,      // The archive would exceed maximumOutputBytes.
    allocation_failed,
    internal,
};

struct Options {
    std::string title;                                // Empty: first level-1 heading, else first heading, else "Untitled document".
    std::string author;                               // Several names are separated by ';'. Empty: none.
    std::string language = "en";                      // BCP 47 tag; right-to-left languages set the reading direction.
    std::string modified = "1980-01-01T00:00:00Z";    // dcterms:modified, CCYY-MM-DDThh:mm:ssZ.
    std::uint32_t splitLevel = 1;                     // 1-3: headings up to this level start a new content document.
    std::uint32_t tocDepth = 3;                       // 1-6: headings up to this level are listed in the table of contents.
    bool tableHeader = false;                         // Mark each table's first row as header cells.
};
struct Limits {
    std::uint64_t maximumBlocks = 1'000'000;
    std::uint64_t maximumTableCells = 1'000'000;
    std::uint64_t maximumExpandedBytes = 512ull * 1024 * 1024; // All members before compression.
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    // Above this many chapters several consecutive ones share a content document.
    std::uint32_t maximumChapters = 2000;
    // A content document that has grown to this size continues in another one at the next
    // top-level block; reading systems handle small documents much better than large ones.
    std::uint64_t splitChapterBytes = 400ull * 1024;
};
struct Report {
    std::uint64_t chapters = 0;              // Content documents written.
    std::uint64_t continuations = 0;         // Of those, continuations of a long chapter.
    std::uint64_t sectionsPerChapter = 1;    // More than 1 when maximumChapters was reached.
    std::uint64_t tocEntries = 0, tocLabelsShortened = 0;
    std::uint64_t paragraphs = 0, headings = 0, listItems = 0, tables = 0, quotes = 0, codeBlocks = 0, breaks = 0;
    std::uint64_t links = 0;
    std::uint64_t linksNormalized = 0;       // Characters that a URL cannot hold were percent-encoded.
    std::uint64_t linksDropped = 0;          // Text kept, target not written (relative, script, malformed, ...).
    std::uint64_t whitespaceRuns = 0;        // Tabs and repeated spaces, kept in the text and styled pre-wrap.
    std::uint64_t listLevelsBridged = 0;     // Unmarked items added where the nesting depth jumps.
    std::uint64_t levelsClamped = 0;
    std::uint64_t emptyBlocksSkipped = 0;
    std::uint64_t emptyRowsSkipped = 0;
    std::uint64_t codeLanguagesDropped = 0;
    std::uint64_t charactersReplaced = 0;    // Invalid UTF-8 or characters XML cannot carry, now U+FFFD.
    [[nodiscard]] bool lossy() const noexcept {
        return linksDropped || levelsClamped || emptyRowsSkipped || codeLanguagesDropped || charactersReplaced;
    }
};
struct Result {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] Result Encode(const arken::document::v1::Document&, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
}

void arken_fmt_epubw_register(arken::file_conversion::v1::registry::Registry&);
