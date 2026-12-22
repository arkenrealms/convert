#pragma once
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_format_contract_v1/registry.hpp"

// SQL scripts as tables. Write turns one table into a deterministic CREATE TABLE + INSERT
// script; Read takes the rows of one table out of the INSERT statements and COPY blocks of a
// script. Text only: nothing is executed, no database is involved. Memory-only, bounded.
namespace arken::fmt::sql {
inline constexpr std::string_view revision = "arken-fmt-sql-v1-r1";
using Table = arken::document::v1::tabular::Table;
using TableCell = arken::document::v1::tabular::TableCell;
using CellKind = arken::document::v1::tabular::CellKind;
using Failure = arken::file_conversion::v1::registry::Failure;
using Report = arken::file_conversion::v1::registry::Report;

enum class Dialect : std::uint8_t { automatic, ansi, sqlite, postgres, mysql, mssql };
enum class Encoding : std::uint8_t { automatic, utf8, utf16le, utf16be, windows1252 };
[[nodiscard]] std::string_view DialectName(Dialect) noexcept;

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumTextBytes = 128ull * 1024 * 1024; // all cell text and identifiers kept
    std::uint64_t maximumFoldBytes = 256ull * 1024 * 1024; // bytes produced while folding literal expressions
    std::uint64_t maximumCells = 2'000'000;                // rows x columns, header row included
    std::uint64_t maximumRows = 1'048'576;                 // header row included
    std::uint32_t maximumColumns = 16'384;
    std::uint32_t maximumCellBytes = 16u * 1024 * 1024;
    std::uint32_t maximumTables = 10'000;
    std::uint32_t maximumExpressionDepth = 32;
};

struct ReadOptions {
    std::string table;                     // "name" or "schema.name", case-insensitive; empty: the first with rows
    Dialect dialect = Dialect::automatic;  // lexical rules: backslash escapes, comments, brackets
    Encoding encoding = Encoding::automatic; // automatic: byte order mark, else UTF-8
    bool includeHeader = true;             // first row holds the column names
    bool rejectExpressions = false;        // false: a non-literal value becomes its source text
};
struct ReadResult {
    std::optional<Failure> failure;
    Table table;
    Report report;
    explicit operator bool() const noexcept { return !failure; }
};
[[nodiscard]] ReadResult Read(std::span<const std::byte>, const ReadOptions& = {}, const Limits& = {}) noexcept;

struct WriteOptions {
    std::string table = "data";            // up to three parts separated by dots, each one quoted
    Dialect dialect = Dialect::ansi;       // automatic means ansi
    bool headerRow = true;
    bool createTable = true;
    std::uint32_t batchSize = 500;         // rows per INSERT; at most 1000 for mssql
};
struct WriteResult {
    std::optional<Failure> failure;
    std::string text;
    Report report;
    explicit operator bool() const noexcept { return !failure; }
};
[[nodiscard]] WriteResult Write(const Table&, const WriteOptions& = {}, const Limits& = {}) noexcept;

// Plausibility check used by format identification.
[[nodiscard]] bool Sniff(std::span<const std::byte>) noexcept;
} // namespace arken::fmt::sql

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_sql_register(arken::file_conversion::v1::registry::Registry&);
