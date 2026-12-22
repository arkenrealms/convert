#pragma once
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// Legacy binary Excel workbooks (.xls, .xlt): BIFF8 (Excel 97-2003) and BIFF5/7 (Excel 5.0/95)
// inside a compound file. Reads one worksheet into the table model. Read-only, memory-only,
// bounded; formulas are never evaluated, their stored results are used.
namespace arken::fmt::xls {
inline constexpr std::string_view revision = "arken-fmt-xls-v1-r1";
using Bytes = std::span<const std::byte>;
namespace tabular = arken::document::v1::tabular;

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumCells = 2'000'000;             // rows x columns of the dense table
    std::uint64_t maximumTextBytes = 64ull * 1024 * 1024; // all cell text
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // cell records plus text
    std::uint64_t maximumSharedStrings = 2'000'000;
    std::uint32_t maximumSheets = 4096;
    std::uint32_t maximumMergedRanges = 1'000'000;
};
// Codes and messages are static strings. The compound-file reader's failures pass through
// with its own codes (truncated, corrupt_chain, ...). NOTES.md lists every code.
struct Failure {
    std::string_view code;
    std::string_view message;
};
// What the file held beyond the cells. Counts cover the selected worksheet only.
struct Details {
    std::uint32_t biffVersion = 0;         // 8 or 5 (Excel 5.0 and 95 both write 5)
    bool date1904 = false;
    bool macros = false;                   // a VBA project is present (never read)
    bool rawStream = false;                // workbook records without a compound file
    std::uint64_t dates = 0;               // numbers rendered as ISO 8601
    std::uint64_t datesKeptAsNumbers = 0;  // date-formatted, but no calendar date (negative, day 0, 1900-02-29, past 9999)
    std::uint64_t comments = 0, hyperlinks = 0, objects = 0, embeddedCharts = 0;
    std::uint64_t richTextCells = 0;       // formatting runs dropped, text kept
    std::uint64_t phoneticCells = 0;       // phonetic guide dropped, text kept
    std::uint64_t repairedCharacters = 0;  // unpaired surrogates and undefined bytes, now U+FFFD
    std::uint64_t nonFiniteNumbers = 0;    // NaN or infinity, now the error #NUM!
    std::uint64_t unknownErrors = 0;       // error codes without a name, now #ERR!
    std::uint64_t replacedCells = 0;       // a later record for the same cell won
};
struct DecodeResult {
    std::optional<Failure> failure;
    tabular::Table table;
    tabular::TableReport report; // sheets, selectedSheet, rows, columns, mergedRanges, formulas, formulasWithoutValue
    Details details;
    explicit operator bool() const noexcept { return !failure; }
};
// The first visible worksheet by default; SheetSelector picks another by index or exact name.
[[nodiscard]] DecodeResult Decode(Bytes source, const tabular::SheetSelector& = {}, const Limits& = {}) noexcept;
// `text` is an exact sheet name or, when no sheet has that name, a zero-based index.
[[nodiscard]] DecodeResult Decode(Bytes source, std::string_view text, const Limits& = {}) noexcept;

// A compound file with a workbook stream, or a bare BIFF5/BIFF8 record stream.
[[nodiscard]] bool Sniff(Bytes) noexcept;
} // namespace arken::fmt::xls

// Registers the format, its decoder and samples with the converter's registry.
void arken_fmt_xls_register(arken::file_conversion::v1::registry::Registry&);
