#pragma once
#include "arken_document_extraction_v1/api.hpp"
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_format_contract_v1/registry.hpp"

// OpenDocument 1.3 writers: a text document (ODT) from the document model and a
// spreadsheet (ODS) from the table model. Memory-only, bounded and deterministic:
// no clock, no random identifiers. See NOTES.md for the profile.
namespace arken::fmt::odfw {
inline constexpr std::string_view revision = "arken-fmt-odfw-v1-r1";

enum class Error : std::uint32_t {
    none,
    invalid_options,   // Title or sheet name outside its rules.
    invalid_model,     // A block or cell kind the model does not define.
    item_limit,        // More blocks than maximumItems.
    row_limit,
    column_limit,
    cell_limit,        // Table cells, padding included.
    content_limit,     // content.xml would exceed maximumContentBytes.
    output_limit,      // The finished package would exceed maximumOutputBytes.
    allocation_failed,
    internal
};
struct Limits {
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;   // The package.
    std::uint64_t maximumContentBytes = 512ull * 1024 * 1024; // content.xml before compression; larger values act as this.
    std::uint64_t maximumItems = 1'000'000;                   // Blocks of a document.
    std::uint64_t maximumCells = 2'000'000;                   // Cells written, padding included.
    std::uint64_t maximumRows = 1'048'576;
    std::uint64_t maximumColumns = 16'384;
};

enum class ThematicBreak : std::uint8_t { line, page_break };
enum class PageSize : std::uint8_t { a4, letter };
struct OdtOptions {
    ThematicBreak thematicBreak = ThematicBreak::line;
    PageSize pageSize = PageSize::a4;
    bool tableHeader = true; // The first row of a table with several rows repeats on every page.
    std::string title;       // dc:title; at most 1024 bytes, empty for none.
};
struct OdtReport {
    std::uint64_t links = 0;
    std::uint64_t linksDropped = 0;         // Target left out (scheme not admitted); the text is kept.
    std::uint64_t charactersReplaced = 0;   // Not representable in XML, or invalid UTF-8: U+FFFD.
    std::uint64_t levelsAdjusted = 0;       // Heading outside 1..6 or list level outside 0..8.
    std::uint64_t raggedRows = 0;           // Table rows padded to the table's width.
    std::uint64_t emptyTablesDropped = 0;   // Tables without a single cell.
    std::uint64_t codeLanguagesDropped = 0; // Code block language labels.
};
struct OdtResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    OdtReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};

struct OdsOptions {
    std::string sheetName = "Sheet1"; // 1..1024 bytes; [ ] * ? : / \ and outer apostrophes become "_".
    std::string title;
};
struct OdsReport {
    std::uint64_t rows = 0, columns = 0;
    bool sheetNameAdjusted = false;
    std::uint64_t charactersReplaced = 0;
    std::uint64_t raggedRows = 0;
    std::uint64_t errorCells = 0;          // Written as inert text typed calcext:value-type="error".
    std::uint64_t numbersAsText = 0;       // Not a finite decimal number that binary64 can hold.
    std::uint64_t numbersBeyondDouble = 0; // Written exactly, but more than 17 significant digits.
    std::uint64_t booleansAsText = 0;      // Neither true nor false.
    std::uint64_t datesAsText = 0;         // Not a calendar date, date-time or clock time.
    std::uint64_t displayTextDropped = 0;  // TableCell::formatted that has no place in the sheet.
};
struct OdsResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    OdsReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};

[[nodiscard]] OdtResult WriteOdt(const arken::document::v1::Document&, const OdtOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] OdsResult WriteOds(const arken::document::v1::tabular::Table&, const OdsOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::odfw

// Registers the odt and ods encoders; both format ids are built in.
void arken_fmt_odfw_register(arken::file_conversion::v1::registry::Registry&);
