#pragma once
#include "arken_document_extraction_v1/tabular.hpp"
#include "arken_format_contract_v1/registry.hpp"
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// dBASE tables (.dbf): a header with field descriptors followed by fixed-width records.
// Reads dBASE II, III, IV, V, 7, FoxPro and Visual FoxPro; writes dBASE III. Memory-only,
// bounded, no memo or index side files. Exact profile: NOTES.md.
namespace arken::fmt::dbf {
inline constexpr std::string_view revision = "arken-fmt-dbf-v1-r1";
using Table = arken::document::v1::tabular::Table;

enum class Error : std::uint32_t {
    none, source_limit, truncated, unsupported_version, encrypted, invalid_header, no_fields,
    unsupported_field_type, invalid_record, item_limit, model_limit, unsupported_encoding,
    allocation_failed, invalid_options, invalid_table, invalid_text, unrepresentable_text,
    column_limit, output_limit
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // cells plus their text
    std::uint64_t maximumCells = 4'000'000;                 // (records + header row) x columns
};
struct DecodeOptions {
    std::string encoding = "auto"; // "auto", "utf-8" or a name from CodePageNames()
    bool includeDeleted = false;
    bool header = true;            // first row holds the field names
};
struct DecodeReport {
    std::uint8_t version = 0;
    std::string lastUpdate;        // ISO date of the header, empty when it is not a date
    std::string encoding;          // "us-ascii", "utf-8" or a code page name
    std::string encodingSource;    // "option", "declared" or "detected"
    std::uint64_t records = 0;     // record rows in the table
    std::uint64_t columns = 0;
    std::uint64_t deletedRecords = 0;
    std::uint64_t memoFields = 0;
    std::uint64_t memoValuesBlank = 0;     // cells whose content is in the missing memo file
    std::uint64_t nullValues = 0;          // Visual FoxPro nulls, left empty
    std::uint64_t overflowValues = 0;      // numbers stored as asterisks, left empty
    std::uint64_t invalidValues = 0;       // values that do not fit the field type, kept as text
    std::uint64_t replacedCharacters = 0;  // undecodable bytes shown as U+FFFD
    std::uint64_t bytesAfterNul = 0;       // non-blank bytes after a NUL inside character fields, dropped
    std::uint64_t hexValues = 0;           // binary values shown as hexadecimal text
    std::uint64_t systemFields = 0;        // hidden _NullFlags columns, not listed
    std::uint64_t recordPaddingBytes = 0;  // bytes of each record that no field describes
    std::uint64_t nulRecordFlags = 0;      // records flagged 0x00 instead of a space, read as active
    std::uint64_t trailingBytes = 0;       // bytes after the declared records other than one 0x1A
    bool endMarker = false;
    bool incompleteTransaction = false;
    bool headerTerminator = true;
};
struct DecodeResult {
    Error error = Error::none;
    Table table;
    DecodeReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeOptions {
    std::string codePage = "auto"; // "auto" (cp1252 when it holds all text, else utf-8), "utf-8" or a page with a driver id
    bool header = true;            // first row names the fields
    std::uint32_t year = 1980, month = 1, day = 1; // header date, never the clock; year 1900..2155
};
struct EncodeReport {
    std::string codePage;
    std::uint64_t records = 0, columns = 0;
    std::uint64_t characterFields = 0, numericFields = 0, logicalFields = 0, dateFields = 0;
    std::uint64_t mixedColumnsAsText = 0;    // columns of several cell kinds
    std::uint64_t numericColumnsAsText = 0;  // numbers wider than 20 characters or 18 decimals
    std::uint64_t truncatedValues = 0;       // text longer than 254 bytes
    std::uint64_t trailingBlanks = 0;        // text ending in a space, which a character field cannot keep
    std::uint64_t replacedNulCharacters = 0; // NUL in text written as a space
    std::uint64_t renamedFields = 0;         // names shortened, cleaned, filled in or made unique
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    EncodeReport report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const DecodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] EncodeResult Encode(const Table&, const EncodeOptions& = {}, const Limits& = {}) noexcept;
// True when a header, its field descriptors and its record length agree. Reads only the header.
[[nodiscard]] bool LooksLikeDbf(std::span<const std::byte>) noexcept;
// "utf-8" and every single-byte page; `writable` keeps those with a language driver id.
[[nodiscard]] std::vector<std::string_view> CodePageNames(bool writable);
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::dbf

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_dbf_register(arken::file_conversion::v1::registry::Registry&);
