#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Bridges between text markup and the document model (arken::document::v1::Document):
// HTML, Markdown and plain text become blocks and runs; a document becomes a complete
// HTML5 page. Memory-only, bounded, deterministic. See NOTES.md for the exact mapping.
namespace arken::fmt::docbridge {
inline constexpr std::string_view revision = "arken-fmt-docbridge-v1-r1";

enum class Error : std::uint32_t {
    none,
    invalid_options,
    source_limit,
    output_limit,
    model_limit,         // Text, runs and blocks exceed maximumModelBytes.
    item_limit,          // Nodes, blocks, runs or table cells exceed maximumItems.
    depth_limit,         // Element or container nesting is deeper than the limit.
    link_limit,          // More Markdown links than the Markdown reader admits.
    work_limit,          // Pathological markup that would need excessive scanning.
    invalid_utf8,
    unsupported_charset, // A declared charset that is neither UTF-8 nor windows-1252 (Latin-1, ASCII).
    binary_content,      // Plain text with NUL bytes.
    empty_document,      // No text at all: nothing to put into a document.
    invalid_model,       // A document whose text is not UTF-8.
    allocation_failed,
};
enum class Charset : std::uint8_t {automatic, utf8, windows1252};

struct Limits {
    std::uint64_t maximumSourceBytes = 16ull * 1024 * 1024; // HTML and Markdown; plain text uses maximumTextBytes.
    std::uint64_t maximumTextBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // Text plus a fixed charge per run, cell and block.
    std::uint64_t maximumItems = 1'000'000;                 // Each of: markup nodes; blocks + runs + cells.
    std::uint32_t maximumDepth = 256;                       // Open HTML elements. At most 256.
};
struct HtmlOptions {
    Charset charset = Charset::automatic;
    bool dropNavigation = false; // Drop nav, aside, header and footer subtrees.
};
struct TextOptions {
    Charset charset = Charset::automatic;
    bool joinLines = false; // Lines of a paragraph are joined with a space instead of kept as line breaks.
};
struct WriteOptions {
    std::string title;      // Empty: the first heading, else "Document".
    bool headerRow = false; // Write the first row of every table as header cells.
};

// Everything selected, approximated or left out. Zero means it did not happen.
struct ReadReport {
    std::uint64_t blocks = 0, headings = 0, listItems = 0, tables = 0, codeBlocks = 0, links = 0;
    std::uint64_t linksAsText = 0;          // Targets other than http, https and mailto (or over 8 KiB).
    std::uint64_t imagesAsText = 0;         // Images replaced by their alternative text.
    std::uint64_t imagesDropped = 0;        // Images without alternative text.
    std::uint64_t scriptsDropped = 0;       // script, style, noscript, template.
    std::uint64_t embeddedDropped = 0;      // iframe, object, svg, math, canvas, audio, video, ...
    std::uint64_t hiddenDropped = 0;        // hidden, aria-hidden="true", display:none, visibility:hidden.
    std::uint64_t navigationDropped = 0;    // Only with dropNavigation.
    std::uint64_t titlesDropped = 0;        // <title>: the model has no metadata.
    std::uint64_t formControlsDropped = 0;  // Inputs without a text equivalent.
    std::uint64_t commentsSkipped = 0;
    std::uint64_t formattingDropped = 0;    // Inline formatting without a model equivalent (code, del, u, sub, sup, ...).
    std::uint64_t listStartsDropped = 0;    // Ordered lists that do not start at 1.
    std::uint64_t listLevelsClamped = 0;    // Items nested deeper than nine levels.
    std::uint64_t itemContinuations = 0;    // Text after a nested block in a list item, written as a paragraph.
    std::uint64_t codeInItems = 0;          // Code blocks in list items or cells, kept as text with line breaks.
    std::uint64_t quotesFlattened = 0;      // Quotations inside quotations, list items or cells.
    std::uint64_t tablesUnwrapped = 0;      // Layout tables: cells written as ordinary blocks.
    std::uint64_t cellsSpanned = 0;         // Cells with colspan or rowspan, expanded with empty cells.
    std::uint64_t unknownEntities = 0;      // Unknown &name; references, kept literally.
    std::uint64_t controlsReplaced = 0;     // Control characters and noncharacters replaced by U+FFFD.
    std::uint64_t pageBreaks = 0;           // Plain text: form feeds.
    std::uint64_t rawHtml = 0;              // Markdown: raw HTML tags and blocks interpreted.
    std::uint64_t linkDefinitions = 0, linkDefinitionsUnused = 0; // Markdown reference definitions.
    std::uint64_t frontMatterBytes = 0;     // Markdown: leading YAML or TOML metadata dropped.
    std::string charset = "utf-8";          // How the source bytes were read.
};
struct ReadResult {
    Error error = Error::none;
    arken::document::v1::Document document;
    ReadReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct WriteReport {
    std::uint64_t blocks = 0, links = 0;
    std::uint64_t linksAsText = 0;       // Targets other than http, https and mailto.
    std::uint64_t emptyBlocks = 0;       // Blocks without text, not written.
    std::uint64_t languagesDropped = 0;  // Code languages that are not plain names.
    std::uint64_t levelsAdjusted = 0;    // List items that skip a nesting level.
    std::uint64_t controlsReplaced = 0;
};
struct WriteResult {
    Error error = Error::none;
    std::string html;
    WriteReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};

[[nodiscard]] ReadResult ReadHtml(std::span<const std::byte>, const HtmlOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] ReadResult ReadMarkdown(std::span<const std::byte>, const Limits& = {}) noexcept;
[[nodiscard]] ReadResult ReadText(std::span<const std::byte>, const TextOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] WriteResult WriteHtml(const arken::document::v1::Document&, const WriteOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::docbridge

// Adds decoders html -> document, markdown -> document and txt -> document, the encoder
// document -> html, and samples. The three format ids are registered by their built-in owners.
void arken_fmt_docbridge_register(arken::file_conversion::v1::registry::Registry&);
