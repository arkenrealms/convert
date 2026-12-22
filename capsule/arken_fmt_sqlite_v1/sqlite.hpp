#pragma once
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_file_conversion_v1/models/data.hpp"
#include "arken_file_conversion_v1/registry.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Read-only, memory-only SQLite 3 database reader. The database is opened with
// sqlite3_deserialize on a private copy of the bytes; the engine is built without any
// operating-system layer, so it cannot reach a file. Only queries written here run:
// "SELECT * FROM <quoted name>" and "SELECT count(*) FROM <quoted name>". See NOTES.md.
namespace arken::fmt::sqlite {
inline constexpr std::string_view revision = "arken-fmt-sqlite-v1-r1";

enum class Error : std::uint32_t {
    none = 0,
    source_limit,
    truncated,             // Shorter than the header, or than the page count the header records.
    not_sqlite,            // No SQLite 3 magic: another format, or an encrypted database.
    unsupported_version,   // SQLite 2, or a read version, schema format or encoding this engine does not know.
    invalid_header,
    corrupt_database,
    unsupported_schema,    // The table needs a function, collation or syntax the engine does not have.
    no_tables,
    table_not_found,
    virtual_table,         // The selected table is virtual (FTS, R-Tree, ...).
    table_limit,           // More tables and views than maximumTables.
    row_limit,
    column_limit,
    cell_limit,
    cell_size_limit,
    model_limit,
    step_limit,            // Engine work budget exhausted.
    engine_memory_limit,
    function_refused,      // A view or generated column calls a function outside the admitted set.
    clock_refused,         // A view depends on the current time.
    view_refused,          // A view reads something other than the tables of this database.
    engine_failure,
    allocation_failed,
};

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumRows = 1'048'575;               // table model, header row excluded
    std::uint64_t maximumCells = 2'000'000;              // table model: (rows + 1) x columns
    std::uint64_t maximumNodes = 1'000'000;              // data model: every value, array and object
    std::uint64_t maximumTables = 4096;                  // schema entries of type table or view
    std::uint64_t maximumCellBytes = 16ull * 1024 * 1024; // text of one cell; also the engine's length limit
    std::uint64_t maximumSteps = 400'000'000;            // virtual machine instructions, all statements together
    std::uint64_t maximumViewSteps = 20'000'000;         // of those, for the SELECT on a view
    std::uint64_t maximumFunctionWork = 1ull << 31;      // byte operations charged by SQL functions
    std::uint64_t maximumEngineBytes = 192ull * 1024 * 1024;
};

struct ReadOptions {
    std::optional<std::string> table; // Absent: the first user table (ReadTable) or every table (ReadData).
    std::uint64_t rowLimit = 0;  // 0: no limit. Otherwise at most this many rows per table; the rest is counted.
};

struct TableInfo {
    std::string name; // valid UTF-8
    std::uint64_t rows = 0;
};
struct Summary {
    std::string encoding;                 // "UTF-8", "UTF-16le" or "UTF-16be"
    std::uint32_t pageSize = 0;
    bool walMode = false;                 // Content still in a separate -wal file is not part of these bytes.
    bool integrityChecked = false;        // quick_check could run to its end (it passed, or the read failed).
    std::uint64_t constraintViolations = 0; // NOT NULL or type violations quick_check found; the rows are kept.
    std::uint64_t trailingBytes = 0;      // Bytes after the last page the header records.
    std::vector<TableInfo> tables;        // Ordinary tables in schema order, with their complete row counts.
    std::vector<std::string> views;
    std::vector<std::string> virtualTables;  // Not readable; their shadow tables are ordinary tables.
    std::uint64_t internalTables = 0;     // sqlite_sequence, sqlite_stat1, ...
    std::string selected;                 // ReadTable, or ReadData with a table option.
    bool selectedIsView = false;
    std::uint64_t rows = 0, columns = 0;  // Rows read (all tables); columns of the selected table.
    std::uint64_t rowsOmitted = 0;        // Rows beyond rowLimit.
    bool rowsOmittedUnknown = false;      // A view was cut: the number of further rows was not computed.
    std::uint64_t integers = 0, reals = 0, texts = 0, nulls = 0, blobs = 0, blobBytes = 0;
    std::uint64_t nonFiniteReals = 0;     // Table model: written as text "Infinity"/"-Infinity".
    std::uint64_t invalidTexts = 0;       // Text or names holding invalid UTF-8, repaired with U+FFFD.
    std::uint64_t renamedNames = 0;       // Names made unique after that repair.
};

struct TableResult {
    Error error = Error::none;
    arken::document::v1::tabular::Table table; // First row: the column names.
    Summary summary;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct DataResult {
    Error error = Error::none;
    arken::file_conversion::v1::models::Value value; // {table: [{column: value, ...}, ...], ...}
    Summary summary;
    explicit operator bool() const noexcept { return error == Error::none; }
};

[[nodiscard]] TableResult ReadTable(std::span<const std::byte> source, const ReadOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] DataResult ReadData(std::span<const std::byte> source, const ReadOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
}

void arken_fmt_sqlite_register(arken::file_conversion::v1::registry::Registry&);
