#pragma once
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Tables in markup: one table out of an HTML page or a Markdown file, and a table written as an
// HTML table or a GitHub Flavored Markdown pipe table. Memory-only and bounded; nothing is
// fetched, executed or rendered. The formats "html" and "markdown" belong to the converter's
// built-ins: this capsule adds readers and writers for the table model only.
namespace arken::fmt::tablemarkup {
inline constexpr std::string_view revision = "arken-fmt-tablemarkup-v1-r1";
using Table = arken::document::v1::tabular::Table;
using TableCell = arken::document::v1::tabular::TableCell;
using CellKind = arken::document::v1::tabular::CellKind;
using Report = arken::file_conversion::v1::registry::Report;

enum class Error : std::uint32_t {
    none, invalid_model, invalid_text, source_limit, output_limit, row_limit, column_limit, cell_limit,
    cell_size_limit, model_limit, depth_limit, invalid_encoding, unsupported_charset, no_table,
    table_not_found, empty_table, truncated_table, allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // cells x sizeof(TableCell) plus their text
    std::uint64_t maximumRows = 1'048'576;
    std::uint64_t maximumColumns = 16'384;
    std::uint64_t maximumCells = 2'000'000;       // of the dense table, spans expanded
    std::uint64_t maximumCellBytes = 1024 * 1024; // text of one cell
    std::uint32_t maximumTableDepth = 64;         // tables inside table cells
    std::uint32_t maximumContainerDepth = 64;     // Markdown block quotes and list items around a line
};
enum class Charset : std::uint8_t { automatic, utf8, windows1252 };
enum class SpanFill : std::uint8_t { repeat, blank };
struct ReadOptions {
    std::uint64_t tableIndex = 0;          // zero-based, in order of appearance, nested tables included
    SpanFill spanFill = SpanFill::repeat;  // HTML: what the slots covered by colspan/rowspan hold
    bool lineBreaksAsSpaces = false;       // <br> and block boundaries inside a cell become spaces, not line feeds
    bool imageText = true;                 // an image stands for its alternative text; false drops it
    bool hiddenContent = false;            // HTML: keep display:none and hidden rows, cells and text
    bool inlineMarkup = false;             // Markdown: keep the cell source instead of its plain text
    bool inferTypes = true;                // JSON-grammar numbers and true/false in data cells become typed
    Charset charset = Charset::automatic;
};
struct ReadResult {
    Error error = Error::none;
    Table table;
    std::uint64_t tablesFound = 0; // also set with table_not_found, empty_table and truncated_table
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct HtmlWriteOptions {
    bool headerRow = true;    // the first row becomes thead with th cells
    bool fullDocument = true; // a complete page; false writes the table element only
};
struct MarkdownWriteOptions {
    bool headerRow = true; // the first row is the header; false writes a blank header above the data
};
struct WriteResult {
    Error error = Error::none;
    std::string text;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] ReadResult ReadHtml(std::span<const std::byte>, const ReadOptions& = {}, const Limits& = {}) noexcept;
// GFM pipe tables. A file with no pipe table falls back to the tables of its raw HTML blocks.
[[nodiscard]] ReadResult ReadMarkdown(std::span<const std::byte>, const ReadOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] WriteResult WriteHtml(const Table&, const HtmlWriteOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] WriteResult WriteMarkdown(const Table&, const MarkdownWriteOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::tablemarkup

// Registers the table readers and writers of html and markdown, and one sample of each.
void arken_fmt_tablemarkup_register(arken::file_conversion::v1::registry::Registry&);
