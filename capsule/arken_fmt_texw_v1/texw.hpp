#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Typesetting and structured-markup writers over the common document model: LaTeX, Typst,
// DocBook 5 and man (groff man macros). Writers only, memory-only, bounded, deterministic.
// The exact profile of each output is in NOTES.md.
namespace arken::fmt::texw {
inline constexpr std::string_view revision = "arken-fmt-texw-v1-r1";

enum class Format : std::uint32_t { latex, typst, docbook, man };
enum class Error : std::uint32_t {
    none, invalid_document_class, invalid_title, invalid_author, invalid_name, invalid_section,
    invalid_model, empty_document, item_limit, table_limit, output_limit, allocation_failed
};
struct Limits {
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumItems = 1'000'000;     // blocks, runs, rows and cells together
    std::uint32_t maximumTableColumns = 1024;  // LaTeX: never more than 256
};
struct Options {
    std::string documentClass = "article";      // LaTeX: article, report or book
    std::string title, author;                  // LaTeX, Typst, DocBook: one line, at most 1024 bytes
    bool fragment = false;                      // LaTeX: the body only
    bool tableHeader = true;                    // the first of several table rows is the header
    std::string name = "document", section = "1"; // man: .TH
};
// What the output could not carry exactly. Zero everywhere means nothing was lost beyond
// insignificant whitespace.
struct Counts {
    std::uint64_t emptyBlocksSkipped = 0;       // blocks without visible text
    std::uint64_t linksDropped = 0;             // target is not http, https or mailto; the text stays
    std::uint64_t linksAsText = 0;              // man: the target is written after the text
    std::uint64_t controlCharactersDropped = 0; // C0/C1 controls, noncharacters, byte order marks
    std::uint64_t invalidBytesReplaced = 0;     // malformed UTF-8, each byte became U+FFFD
    std::uint64_t lineBreaksFlattened = 0;      // line breaks inside headings became spaces
    std::uint64_t headingLevelsMerged = 0;      // the output has fewer levels, or a level was skipped
    std::uint64_t listLevelsAdjusted = 0;       // item written at another depth than the model's
    std::uint64_t codeFormattingDropped = 0;    // bold, italic or linked runs inside code blocks
    std::uint64_t codeLanguagesDropped = 0;     // the output cannot carry the language label
    std::uint64_t codeTabsExpanded = 0;         // tabs in code written as spaces (8-column stops)
    std::uint64_t raggedTableRows = 0;          // rows shorter than the table, completed with empty cells
    std::uint64_t thematicBreaksApproximated = 0; // no native construct
    std::uint64_t unicodeEngineCharacters = 0;  // LaTeX: characters that need LuaLaTeX or XeLaTeX
};
struct Result {
    Error error = Error::none;
    std::string text;
    Counts counts;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] Result Write(Format, const arken::document::v1::Document&, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::texw

// Registers latex, typst, docbook and man with an encoder each.
void arken_fmt_texw_register(arken::file_conversion::v1::registry::Registry&);
