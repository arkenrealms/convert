#pragma once
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_file_conversion_v1/models/data.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Apache Avro object container files (.avro), specification 1.x container version 1.
// Memory-only and bounded: complete bytes in, a complete value tree or table out, or a
// typed failure. The writer schema stored in the file drives the decoding; no other
// schema is consulted. See NOTES.md for the profile.
namespace arken::fmt::avro {
inline constexpr std::string_view revision = "arken-fmt-avro-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, unsupported_version, invalid_metadata, missing_schema,
    invalid_schema, schema_limit, depth_limit, unsupported_codec, sync_mismatch, invalid_block, corrupt_data,
    checksum_mismatch, expansion_limit, item_limit, model_limit, invalid_value, value_limit, invalid_utf8,
    duplicate_key, not_records, nested_schema, duplicate_column, column_limit, allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    // Decoded model (nodes, names and text), and separately the sum of all decompressed blocks.
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;
    std::uint64_t maximumItems = 1'000'000;      // value nodes (data) or cells (table); also blocks
    std::uint64_t maximumBlockBytes = 512ull * 1024 * 1024; // one decompressed block
    std::uint64_t maximumSchemaBytes = 4ull * 1024 * 1024;  // schema JSON text
    std::uint64_t maximumSchemaNodes = 262'144;  // JSON values in the schema
    std::uint64_t maximumMetadataEntries = 4096;
    std::uint64_t maximumColumns = 16'384;       // table only
};
inline constexpr std::uint32_t maximumSchemaDepth = 256; // JSON nesting of the schema
inline constexpr std::size_t maximumNameBytes = 1024;    // full name (namespace included) of a named type
inline constexpr std::size_t maximumDecimalBytes = 512;  // significant bytes of one unscaled decimal

struct Info {
    std::string schemaName;  // full name of the root named type, or the root type ("array", "long", ...)
    std::string codec;       // "null", "deflate", "snappy"
    std::uint64_t blocks = 0, records = 0;
    std::uint64_t metadataDropped = 0;      // file metadata entries other than avro.schema and avro.codec
    std::uint64_t logicalTypesIgnored = 0;  // unknown or invalid annotations; the underlying type is used
    std::uint64_t nonstandardNames = 0;     // schema names outside the specification's name grammar
    std::uint64_t datesOutOfRange = 0;      // date/time/timestamp values outside years 1-9999 or one day: kept as integers
    std::uint64_t decimalsOverPrecision = 0;// more digits than the declared precision: kept exactly
    std::uint64_t unionBranchesDropped = 0; // non-null values of unions with several non-null branches (branch name not carried)
    std::uint64_t columns = 0, flattenedFields = 0, binaryCells = 0; // table only
};
struct DecodeResult {
    Error error = Error::none;
    std::string detail; // bounded, printable: the codec, field or schema problem, when there is one
    arken::file_conversion::v1::models::Value value; // array of top-level values
    Info info;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct TableOptions {
    bool flatten = false; // record fields (or nullable records) become "outer.inner" columns, one level deep
};
struct TableResult {
    Error error = Error::none;
    std::string detail;
    arken::document::v1::tabular::Table table; // first row holds the column names
    Info info;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const Limits& = {}) noexcept;
// Needs a record root whose fields are scalars, or unions of scalars and null.
[[nodiscard]] TableResult DecodeTable(std::span<const std::byte>, const TableOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::avro

// Registers the format, its data and table decoders and samples with the converter's registry.
void arken_fmt_avro_register(arken::file_conversion::v1::registry::Registry&);
