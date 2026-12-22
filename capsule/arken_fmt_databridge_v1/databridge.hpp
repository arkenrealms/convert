#pragma once
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_format_contract_v1/models/data.hpp"
#include "arken_format_contract_v1/registry.hpp"

// Model -> model bridges: a table source can be written as structured data or a document,
// and structured data as a table or a document. Memory-only and bounded; every step that
// changes a cell's type or drops something is counted in the report. See NOTES.md.
namespace arken::fmt::databridge {
inline constexpr std::string_view revision = "arken-fmt-databridge-v1-r1";

using Table = arken::document::v1::tabular::Table;
using Document = arken::document::v1::Document;
using Value = arken::file_conversion::v1::models::Value;
using Report = arken::file_conversion::v1::registry::Report;

enum class Error : std::uint32_t {
    none,
    invalid_options,       // options that contradict each other
    invalid_model,         // wrong model kind, unknown cell/value kind or text that is not UTF-8
    duplicate_member,      // an object repeats a member name
    depth_limit,           // nesting deeper than models::maximumValueDepth
    row_limit,
    column_limit,
    cell_limit,
    item_limit,            // more data nodes than Limits::maximumItems
    model_limit,           // the result would exceed Limits::maximumModelBytes
    text_limit,            // generated JSON text beyond the output or model budget
    not_table_data,        // the data is a bare scalar
    mixed_rows,            // an array mixes objects, arrays and scalars
    data_path_invalid,     // not an RFC 6901 JSON Pointer
    data_path_not_found,
    unrepresentable_number,// NaN or an infinity inside JSON text
    empty_table,           // no cells to write
    no_table,              // the document has no table
    table_not_found,       // table_index is past the last table
    allocation_failed
};
struct Limits {
    std::uint64_t maximumRows = 1'000'000;         // including a header row
    std::uint64_t maximumColumns = 16'384;
    std::uint64_t maximumCells = 2'000'000;        // rows x columns
    std::uint64_t maximumNodes = 1'000'000;        // values in a produced data model
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumTextBytes = 64ull * 1024 * 1024; // generated JSON text, total
};
template <class T> struct Result {
    Error error = Error::none;
    T value;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};

enum class TableShape : std::uint8_t { objects, arrays };
enum class EmptyCells : std::uint8_t { null, text, omit }; // omit: objects shape only
struct TableToDataOptions {
    TableShape shape = TableShape::objects;
    EmptyCells emptyCells = EmptyCells::null;
};
struct DataToTableOptions {
    std::string dataPath; // RFC 6901 JSON Pointer to the rows; "" is the whole value
};
struct TableToDocumentOptions {
    bool headerRow = true; // false: the first row is data, so generated column names go above it
};
struct DocumentToTableOptions {
    std::uint64_t tableIndex = 0;
    bool inferTypes = false; // JSON-grammar numbers and true/false become typed cells
};

[[nodiscard]] Result<Value> TableToData(const Table&, const TableToDataOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] Result<Table> DataToTable(const Value&, const DataToTableOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] Result<Document> TableToDocument(const Table&, const TableToDocumentOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] Result<Table> DocumentToTable(const Document&, const DocumentToTableOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] Result<Document> DataToDocument(const Value&, const Limits& = {}) noexcept;

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::databridge

// Registers the five transforms. No format, decoder or encoder is registered.
void arken_fmt_databridge_register(arken::file_conversion::v1::registry::Registry&);
