#pragma once
#include "arken_file_conversion_v1/models/data.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// Configuration text formats over the ordered data model: INI (ini, cfg), Java properties and
// dotenv. Memory-only and bounded. NOTES.md holds the exact profile of each format.
namespace arken::fmt::ini {
inline constexpr std::string_view revision = "arken-fmt-ini-v1-r1";
using Bytes = std::span<const std::byte>;
using Value = arken::file_conversion::v1::models::Value;
using Report = arken::file_conversion::v1::registry::Report;

enum class Error : std::uint32_t {
    none, source_limit, item_limit, model_limit, output_limit, depth_limit, invalid_encoding,
    invalid_character, invalid_section, missing_key, missing_value, duplicate_key, duplicate_section,
    name_conflict, invalid_continuation, invalid_escape, invalid_unicode, unterminated_quote,
    unexpected_text, unsupported_root, nesting_unsupported, array_unsupported, null_unsupported,
    non_finite_number, unsupported_name, unsupported_value, invalid_model, empty_output, allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // text plus a fixed cost per value
    std::uint64_t maximumItems = 1'000'000;                 // values, sections included
};

// automatic: a UTF-8 or UTF-16 byte order mark, then UTF-8. Properties fall back to ISO-8859-1
// (as Java resource bundles do); INI and dotenv reject text that is not UTF-8.
enum class Encoding : std::uint8_t { automatic, utf8, latin1 };
enum class Duplicates : std::uint8_t { error, last, array };
enum class Quotes : std::uint8_t { escapes, literal, keep };
enum class Delimiters : std::uint8_t { both, equals, colon };

struct IniReadOptions {
    Encoding encoding = Encoding::automatic;
    Duplicates duplicates = Duplicates::error;
    Quotes quotes = Quotes::escapes;
    Delimiters delimiters = Delimiters::both;
    bool typedValues = false;
    bool multiline = true;       // an indented line continues the value, as in Python's configparser
    bool inlineComments = false; // whitespace followed by ';' or '#' ends an unquoted value
    bool bracketArrays = false;  // key[] = value appends to the array `key`
    bool allowNoValue = true;    // a key without a delimiter reads as null
};
struct TextReadOptions { // properties and dotenv
    Encoding encoding = Encoding::automatic;
    Duplicates duplicates = Duplicates::last;
};
struct DecodeResult {
    Error error = Error::none;
    std::uint64_t line = 0; // 1-based source line of a syntax failure, 0 when not applicable
    Value value;            // always an object on success
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult DecodeIni(Bytes, const IniReadOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeProperties(Bytes, const TextReadOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeEnv(Bytes, const TextReadOptions& = {}, const Limits& = {}) noexcept;

enum class Arrays : std::uint8_t { index, repeat, error };
enum class Nulls : std::uint8_t { empty, bare, omit, error };
struct WriteOptions {
    bool flatten = true;         // nested objects become joined keys; otherwise a typed failure
    std::string separator = "."; // joins flattened names
    Arrays arrays = Arrays::index;
    Nulls nulls = Nulls::empty;  // properties have no bare keys: bare is written as empty there
    bool quoteAll = false;       // INI and dotenv: quote every value
    bool compact = false;        // INI: key=value instead of key = value
    bool indentedLines = true;   // INI: multi-line text as indented lines when that is exact
    bool ascii = true;           // properties: \uXXXX above U+007E; otherwise UTF-8
    bool exported = false;       // dotenv: export KEY=value
};
struct EncodeResult {
    Error error = Error::none;
    std::string text;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] EncodeResult EncodeIni(const Value&, const WriteOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] EncodeResult EncodeProperties(const Value&, const WriteOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] EncodeResult EncodeEnv(const Value&, const WriteOptions& = {}, const Limits& = {}) noexcept;

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::ini

// Registers ini, properties and env with the converter's registry.
void arken_fmt_ini_register(arken::file_conversion::v1::registry::Registry&);
