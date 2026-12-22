#pragma once
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include <array>

// Excel binary workbooks (.xlsb): an OOXML ZIP package whose workbook, shared-string,
// style and worksheet parts are BIFF12 record streams ([MS-XLSB]). One worksheet is read
// into the rectangular table model: cached values only, formulas are never evaluated.
// Memory-only, bounded, deterministic; every failure is typed. See NOTES.md.
namespace arken::fmt::xlsb {
namespace tabular = arken::document::v1::tabular;
inline constexpr std::string_view revision = "arken-fmt-xlsb-v1-r1";

enum class Error : std::uint32_t {
    none,
    source_limit,
    container,            // The ZIP or XML layer refused the package; see DecodeResult::package.
    package_encrypted,    // Password-protected workbook (an OLE2 file holding EncryptedPackage).
    ole_compound_file,    // Any other OLE2 file, for example a legacy .xls workbook.
    package_invalid,      // Relationships are missing, malformed, duplicated or point outside the package.
    missing_part,         // A part named by a relationship is absent.
    not_workbook,         // The package holds no workbook.
    xml_workbook,         // The workbook part is XML: an .xlsx/.xlsm file with another name.
    malformed_record,     // A BIFF12 record header is invalid or its data passes the end of the part.
    malformed_workbook,
    malformed_strings,
    malformed_styles,
    malformed_worksheet,
    invalid_number,       // NaN or infinity as a cell value.
    invalid_error_code,   // An error cell with a code Excel does not define.
    string_index,         // A cell names a shared string that does not exist.
    duplicate_cell,       // Two values for one cell.
    sheet_not_found,
    sheet_unsupported,    // The selected sheet is a chart, dialog, macro or module sheet.
    sheet_limit,
    row_limit,
    column_limit,
    cell_limit,           // rows x columns of the dense table.
    cell_size_limit,
    text_limit,
    string_limit,         // Shared strings.
    style_limit,          // Cell formats or number formats.
    merge_limit,
    model_limit,          // Estimated memory of the table.
    allocation_failed
};

struct Limits {
    std::uint64_t maximumSourceBytes = 32ull * 1024 * 1024;
    std::uint64_t maximumExpandedBytes = 256ull * 1024 * 1024; // All parts read, together.
    std::uint32_t maximumPackageEntries = 65535;
    std::uint32_t maximumSheets = 4096;
    std::uint64_t maximumRows = 1'048'576;       // Never more than the format's grid.
    std::uint64_t maximumColumns = 16'384;       // Never more than the format's grid.
    std::uint64_t maximumCells = 2'000'000;      // rows x columns.
    std::uint64_t maximumCellBytes = 1024 * 1024;
    std::uint64_t maximumTextBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumSharedStrings = 2'000'000;
    std::uint64_t maximumStyles = 1'000'000;     // Cell formats, and separately number formats.
    std::uint64_t maximumMergedRanges = 1'000'000;
};

struct SheetSelector {
    // any: the sheet with exactly this name, otherwise the zero-based index it spells.
    enum class By : std::uint8_t { first_visible, index, name, any };
    By by = By::first_visible;
    std::uint32_t index = 0; // Zero-based, workbook order, hidden and chart sheets included.
    std::string text;
};

enum class SheetKind : std::uint8_t { worksheet, chart, dialog, macro, other };
struct SheetInfo {
    std::string name;
    tabular::SheetState state = tabular::SheetState::visible;
    SheetKind kind = SheetKind::worksheet;
};
struct CellRange { std::uint32_t firstRow = 0, lastRow = 0, firstColumn = 0, lastColumn = 0; };

struct SheetReport {
    std::vector<SheetInfo> sheets;      // Workbook order.
    std::uint32_t selectedSheet = 0;
    bool date1904 = false;
    std::uint64_t rows = 0, columns = 0;
    std::uint64_t formulas = 0;         // Formula cells; their cached value is used.
    std::vector<CellRange> mergedRanges; // Reported, never expanded.
    // Not carried by the table model.
    std::uint64_t hiddenRows = 0, hiddenColumns = 0; // Their cells ARE in the table.
    std::uint64_t richTextCells = 0;    // Text kept, formatting runs dropped.
    std::uint64_t phoneticCells = 0;    // Phonetic guides (furigana) dropped.
    std::uint64_t hyperlinks = 0, comments = 0, drawings = 0, definedNames = 0;
    bool macros = false;                // A VBA project is present; it is never read.
    // Approximations.
    std::uint64_t dates = 0;            // Numbers written as ISO 8601.
    std::uint64_t datesNotRepresentable = 0; // Date-formatted numbers outside the calendar, kept as numbers.
    std::uint64_t replacedCharacters = 0;    // Unpaired UTF-16 surrogates written as U+FFFD.
};
struct DecodeResult {
    Error error = Error::none;
    arken::document::v1::Error package = arken::document::v1::Error::none; // Only with Error::container.
    tabular::Table table;
    SheetReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};

[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const SheetSelector& = {}, const Limits& = {}) noexcept;
// Stable identifiers and sentences; for Error::container those of the package error.
[[nodiscard]] std::string_view ErrorCode(const DecodeResult&) noexcept;
[[nodiscard]] std::string_view ErrorMessage(const DecodeResult&) noexcept;
// A ZIP whose directory names xl/workbook.bin. Reads the directory only.
[[nodiscard]] bool LooksLikeXlsb(std::span<const std::byte>) noexcept;
[[nodiscard]] std::string RangeName(const CellRange&); // "A1:B2"
} // namespace arken::fmt::xlsb

// Registers the format, its decoder and samples with the converter's registry.
void arken_fmt_xlsb_register(arken::file_conversion::v1::registry::Registry&);
