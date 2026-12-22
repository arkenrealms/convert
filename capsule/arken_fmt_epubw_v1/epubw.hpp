#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// EPUB 3.3 writer with an EPUB 2 NCX fallback over the canonical document model.
// Memory-only, bounded and deterministic: no clock, no randomness. See NOTES.md.
namespace arken::fmt::epubw {
inline constexpr std::string_view revision = "arken-fmt-epubw-v1-r1";

enum class Error : std::uint32_t {
    none,
    invalid_options,   // Result::option names the option.
    invalid_document,  // A block kind, heading level or list level outside the model's contract.
    empty_document,    // No block with visible content.
    block_limit,       // More blocks than maximumBlocks.
    expanded_limit,    // The uncompressed package exceeds maximumExpandedBytes.
    output_limit,      // The archive exceeds maximumOutputBytes.
    allocation_failed,
    internal
};
struct Limits {
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumExpandedBytes = 256ull * 1024 * 1024; // Sum of all members, uncompressed.
    std::uint64_t maximumBlocks = 1'000'000;
    std::uint32_t maximumChapters = 3072;             // More split headings share chapter files.
    std::uint64_t softChapterBytes = 1024 * 1024;     // Past this a file continues in a new one at the next block.
    std::uint32_t maximumTocEntries = 50'000;         // Applies to headings that do not start a file.
};
struct Options {
    std::string title;                                // Empty: the first heading, else "Untitled".
    std::string author;                               // Empty: no dc:creator.
    std::string language = "en";                      // BCP 47 tag.
    std::string modified = "2000-01-01T00:00:00Z";    // dcterms:modified, CCYY-MM-DDThh:mm:ssZ.
    std::string identifier;                           // Empty: urn:uuid derived from the content.
    std::uint32_t splitLevel = 1;                     // 1..3: headings up to this level start a file.
    std::uint32_t tocDepth = 3;                       // 1..6: deepest heading level listed.
    bool tableHeader = false;                         // Mark the first table row as column headers.
};
struct Report {
    std::uint64_t chapters = 0;                // Content documents written.
    std::uint64_t chapterContinuations = 0;    // Of those, files that continue an oversized one.
    std::uint64_t chaptersMerged = 0;          // Split headings kept in the previous file.
    std::uint64_t tocEntries = 0, tocEntriesOmitted = 0, labelsClipped = 0;
    std::uint64_t blocks = 0;                  // Blocks written.
    std::uint64_t emptyBlocksDropped = 0;      // Paragraphs, headings, quotes, code and tables without text or cells.
    std::uint64_t links = 0, linksEscaped = 0, linksDropped = 0; // Dropped: the text stays.
    std::uint64_t replacedCharacters = 0;      // Invalid UTF-8 bytes and characters XML cannot carry, now U+FFFD.
    std::uint64_t carriageReturnsNormalized = 0;
    std::uint64_t preservedWhitespace = 0;     // Text pieces marked white-space: pre-wrap.
    std::uint64_t listLevelGaps = 0;           // Unmarked wrapper items for skipped list levels.
    std::uint64_t codeLanguagesDropped = 0;
    std::string title, identifier, direction;  // As written.
    [[nodiscard]] bool lossy() const noexcept {
        return linksEscaped != 0 || linksDropped != 0 || replacedCharacters != 0 || codeLanguagesDropped != 0;
    }
};
struct Result {
    Error error = Error::none;
    std::string option; // The rejected option for invalid_options.
    std::vector<std::byte> bytes;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] Result Write(const arken::document::v1::Document&, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::epubw

// Registers the document encoder for the built-in "epub" format and a sample.
void arken_fmt_epubw_register(arken::file_conversion::v1::registry::Registry&);
