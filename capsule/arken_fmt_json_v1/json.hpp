#pragma once
#include "arken_format_contract_v1/models/data.hpp"
#include "arken_format_contract_v1/registry.hpp"

// The JSON family over the ordered data value model: strict RFC 8259 JSON, JSONC (JSON with
// comments and trailing commas), JSON5 1.0.0 and NDJSON (one JSON value per line, read as an
// array). Memory-only, bounded, deterministic, no third-party code.
namespace arken::fmt::json {
inline constexpr std::string_view revision = "arken-fmt-json-v1-r1";
using Value = arken::file_conversion::v1::models::Value;
using Member = arken::file_conversion::v1::models::Member;
using ValueKind = arken::file_conversion::v1::models::ValueKind;

enum class Error : std::uint32_t {
    none, source_limit, empty_document, truncated, syntax_error, trailing_content, invalid_utf8,
    unsupported_encoding, invalid_string, invalid_escape, lone_surrogate, invalid_number, number_range,
    integer_range, duplicate_name, unterminated_comment, value_spans_lines, depth_limit, item_limit,
    model_limit, output_limit, non_finite_number, invalid_text, invalid_model, empty_output,
    allocation_failed
};
enum class Dialect : std::uint8_t { json, jsonc, json5, ndjson };
// What to do when an object repeats a member name. first/last keep one value at the position
// of the first occurrence and count the others.
enum class DuplicateNames : std::uint8_t { reject, keepFirst, keepLast };
// What to do with an integer literal outside int64 and uint64.
enum class LargeIntegers : std::uint8_t { real, text, reject };

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // value nodes at their allocated capacity, plus text
    std::uint64_t maximumNodes = 1'000'000;                 // every value, containers included
    std::uint32_t maximumDepth = arken::file_conversion::v1::models::maximumValueDepth; // clamped to 256
};
struct ReadOptions {
    Dialect dialect = Dialect::json;
    DuplicateNames duplicateNames = DuplicateNames::reject;
    LargeIntegers largeIntegers = LargeIntegers::real;
    bool replaceLoneSurrogates = false; // false: typed failure; true: U+FFFD, counted
    // Dialect::json only. A number that is not an exactly held integer is kept as kind real with
    // its literal in Value::text (and is not range checked), for WriteOptions::literalNumbers.
    bool literalNumbers = false;
};
struct ReadStatistics {
    std::uint64_t values = 0;                 // nodes
    std::uint32_t depth = 0;                  // deepest container nesting
    std::uint64_t comments = 0;               // skipped, never carried
    std::uint64_t duplicateNames = 0;         // members dropped by keepFirst/keepLast
    std::uint64_t integersAsReal = 0;         // integers beyond 64 bits held as double
    std::uint64_t integersAsText = 0;
    std::uint64_t numbersRounded = 0;         // non-integers whose digits the double does not hold
    std::uint64_t numbersUnderflowed = 0;     // nonzero literals below the double range, now zero
    std::uint64_t loneSurrogates = 0;         // replaced by U+FFFD
    std::uint64_t blankLines = 0;             // ndjson
    bool byteOrderMark = false;
    std::string_view encoding = "utf-8";      // "utf-16le", ... when a byte order mark says so
};
struct ReadResult {
    Error error = Error::none;
    std::uint64_t line = 0, column = 0; // 1-based position of the failure, 0 when it has none
    Value value;                        // null on failure
    ReadStatistics statistics;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct WriteOptions {
    Dialect dialect = Dialect::json; // json5 may hold NaN and infinities; ndjson writes one line per array element
    std::uint32_t indent = 2;        // 0-8; 0 writes the minified form. Ignored for ndjson.
    bool sortKeys = false;           // by code point, at every level
    bool asciiOnly = false;          // escape everything above U+007E
    bool literalNumbers = false;     // write the literal ReadOptions::literalNumbers kept
};
struct WriteResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    std::uint64_t bytesAsBase64 = 0;
    std::uint64_t timestampsAsText = 0;
    std::uint64_t nonFiniteNumbers = 0; // json5 only
    std::uint64_t records = 0;          // ndjson only
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] ReadResult Read(std::span<const std::byte>, const ReadOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] WriteResult Write(const Value&, const WriteOptions& = {}, const Limits& = {}) noexcept;
// Exactly the RFC 8259 number grammar.
[[nodiscard]] bool IsNumber(std::string_view) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::json

// Registers json5, jsonc and ndjson, plus data-model routes for the json format another owner registers.
void arken_fmt_json_register(arken::file_conversion::v1::registry::Registry&);
