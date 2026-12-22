#pragma once
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Apache Parquet (.parquet), read only: the PAR1 footer (Thrift compact protocol), row groups,
// column chunks and pages of a flat schema decoded into one rectangular table whose first row
// holds the column names. Memory-only, bounded, first-party except the pinned stb inflater
// used for GZIP pages. See NOTES.md for the profile.
namespace arken::fmt::parquet {
inline constexpr std::string_view revision = "arken-fmt-parquet-v1-r1";
using Table = arken::document::v1::tabular::Table;
using TableCell = arken::document::v1::tabular::TableCell;
using CellKind = arken::document::v1::tabular::CellKind;

enum class Error : std::uint32_t {
    none, invalid_options, source_limit, allocation_failed, truncated, wrong_magic, encrypted,
    malformed_metadata,       // The footer is not a consistent FileMetaData structure.
    metadata_limit,           // Footer bytes, schema elements or column chunks beyond the limits.
    invalid_schema,           // The schema tree or an annotation is contradictory.
    nested_schema,            // A list, map, struct or repeated column.
    no_columns,
    column_limit, row_limit, cell_limit, cell_size_limit, text_limit, model_limit,
    page_limit,               // One page larger than maximumPageBytes.
    expansion_limit,          // Pages expand past maximumExpandedBytes, or implausibly for their codec.
    external_column_data,     // Column data stored in another file.
    malformed_page,           // Page headers or level data contradict the metadata.
    checksum_mismatch,        // A page has a CRC-32 and it does not match.
    unsupported_compression,  // LZO, BROTLI, LZ4, ZSTD, LZ4_RAW.
    corrupt_compressed_data,
    unsupported_encoding,
    corrupt_values,           // Encoded values end early or index outside the dictionary.
    invalid_text,             // A text column holds bytes that are not UTF-8.
    invalid_value             // A value outside its logical type (time of day, decimal width).
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumMetadataBytes = 32ull * 1024 * 1024; // footer
    std::uint64_t maximumColumns = 16'384;
    std::uint64_t maximumRows = 2'000'000;                    // data rows (the header row is extra)
    std::uint64_t maximumCells = 2'000'000;                   // (rows + header) x columns
    std::uint64_t maximumCellBytes = 1024 * 1024;
    std::uint64_t maximumTextBytes = 64ull * 1024 * 1024;     // sum over all cells
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;   // cells, rows and their text
    std::uint64_t maximumPageBytes = 64ull * 1024 * 1024;     // one uncompressed page
    std::uint64_t maximumExpandedBytes = 512ull * 1024 * 1024;// all uncompressed pages
    std::uint64_t maximumColumnChunks = 1'000'000;            // row groups x columns
};
// How bytes without a text annotation are written: `automatic` is UTF-8 text when every value of
// an unannotated BYTE_ARRAY column is printable UTF-8 (older writers omit the annotation), and
// lowercase hexadecimal otherwise.
enum class Binary : std::uint8_t { automatic, text, hex, base64 };
struct Options {
    Binary binary = Binary::automatic;
};
struct ReadReport {
    std::uint64_t rows = 0, columns = 0, rowGroups = 0, dataPages = 0, dictionaryPages = 0, indexPages = 0;
    std::uint64_t nullCells = 0;
    std::uint64_t checkedPages = 0;          // pages whose CRC-32 was present and matched
    std::uint64_t nonFiniteNumbers = 0;      // NaN and infinities, written as text
    std::uint64_t wrappedIntegers = 0;       // stored value outside its declared 8/16-bit width, reduced to it
    std::uint64_t wrappedTimes = 0;          // UTC times of day that crossed midnight, reduced to 0..24 h
    std::uint64_t ignoredAnnotations = 0;    // columns whose logical type is unknown or does not fit the stored type
    std::uint64_t hexColumns = 0, base64Columns = 0;
    std::uint64_t utcTimeColumns = 0;        // TIME columns flagged as adjusted to UTC (the flag is not in the text)
    std::uint64_t int96Columns = 0;          // legacy timestamps, no time zone recorded
    std::uint64_t keyValueMetadata = 0;      // file key/value metadata entries, not carried
    std::uint64_t unreadChunkBytes = 0;      // bytes of column chunks after their last value
    std::string compression;                 // distinct codecs declared, comma separated
};
struct DecodeResult {
    Error error = Error::none;
    std::string detail; // one sentence for a person; names the column where one is involved; empty for allocation_failed
    Table table;
    ReadReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::parquet

// Registers the format, its decoder and samples with the converter's registry.
void arken_fmt_parquet_register(arken::file_conversion::v1::registry::Registry&);
