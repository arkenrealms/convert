#pragma once
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Excel workbook (.xlsx, SpreadsheetML) writer for the canonical Table model: one worksheet,
// typed cells, shared strings, dates as serials of the 1900 date system. Memory-only, bounded
// and deterministic; nothing in the output depends on a clock. The format id "xlsx" and its
// reader belong to the built-in formats; this capsule adds only the encoder.
namespace arken::fmt::xlsxw {
inline constexpr std::string_view revision = "arken-fmt-xlsxw-v1-r1";
using arken::document::v1::tabular::Table;

// The SpreadsheetML grid and Excel's cell and sheet name bounds. Characters are UTF-16 units.
inline constexpr std::uint64_t maximumRows = 1'048'576, maximumColumns = 16'384;
inline constexpr std::uint64_t maximumCellCharacters = 32'767, maximumSheetNameCharacters = 31;

enum class Error : std::uint32_t {
    none,
    invalid_sheet_name, // Breaks one of Excel's naming rules.
    invalid_table,      // Not rectangular, or an unknown cell kind.
    invalid_text,       // A cell value that is not UTF-8.
    row_limit, column_limit, cell_text_limit, // The bounds above.
    cell_limit,         // rows x columns beyond Limits::maximumCells.
    expanded_limit,     // XML beyond Limits::maximumExpandedBytes.
    output_limit,       // Workbook beyond Limits::maximumOutputBytes.
    allocation_failed
};
struct Limits {
    std::uint64_t maximumCells = maximumRows * 4;                 // rows x columns
    std::uint64_t maximumExpandedBytes = 512ull * 1024 * 1024;    // worksheet plus shared strings XML
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
};
struct Options {
    std::string sheetName = "Sheet1";
    bool headerRow = false;         // Bold and frozen first row.
    bool longNumbersAsText = false; // Numbers a binary64 cannot hold become text cells.
};
// What was written, and everything that could not be carried as it was.
struct Counts {
    std::uint64_t text = 0, numbers = 0, booleans = 0, dates = 0, errors = 0; // cells as written
    std::uint64_t sharedStrings = 0;        // distinct strings
    std::uint64_t numbersBeyondPrecision = 0; // written digit for digit, but a binary64 reader rounds them
    std::uint64_t numbersRewritten = 0;     // over 255 characters: the nearest binary64 is written
    std::uint64_t numbersAsText = 0;        // not decimal, outside the binary64 range, or by option
    std::uint64_t booleansAsText = 0, errorsAsText = 0;
    std::uint64_t datesAsText = 0;          // before 1900, zoned, negative or not ISO 8601
    std::uint64_t fractionsRounded = 0;     // times finer than a millisecond
    std::uint64_t elapsedTimes = 0;         // times of 24 hours or more, written as [h]:mm:ss
    std::uint64_t escapedCharacters = 0;    // characters written as _xHHHH_
    std::uint64_t displayTextsDropped = 0;  // TableCell::formatted that the cell does not reproduce
    std::uint64_t trailingEmptyRows = 0, trailingEmptyColumns = 0; // leave no trace in a worksheet
    [[nodiscard]] bool lossy() const noexcept {
        return numbersBeyondPrecision || numbersRewritten || numbersAsText || booleansAsText || errorsAsText || datesAsText
            || fractionsRounded || displayTextsDropped || trailingEmptyRows || trailingEmptyColumns;
    }
};
struct Result {
    Error error = Error::none;
    std::string cell; // A1 reference of the offending cell, when one cell is at fault.
    std::vector<std::byte> bytes;
    Counts counts;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] Result Write(const Table&, const Options& = {}, const Limits& = {}) noexcept;
// Excel's rules: 1 to 31 characters, none of : \ / ? * [ ], no control characters, no
// apostrophe first or last, and not the reserved name "History" in any case.
[[nodiscard]] bool ValidSheetName(std::string_view) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::xlsxw

// Registers the xlsx encoder (model "table") and a sample; the format itself is built in.
void arken_fmt_xlsxw_register(arken::file_conversion::v1::registry::Registry&);
