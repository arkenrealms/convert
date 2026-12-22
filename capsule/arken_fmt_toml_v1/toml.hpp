#pragma once
#include "arken_file_conversion_v1/models/data.hpp"
#include "arken_file_conversion_v1/registry.hpp"

// TOML over the ordered data value model. Reads TOML 1.0.0 (or 1.1.0 on request) and writes
// TOML 1.0.0. Memory-only, bounded, deterministic, no third-party code. NOTES.md holds the profile.
namespace arken::fmt::toml {
inline constexpr std::string_view revision = "arken-fmt-toml-v1-r1";
using Value = arken::file_conversion::v1::models::Value;
using Member = arken::file_conversion::v1::models::Member;
using ValueKind = arken::file_conversion::v1::models::ValueKind;

enum class Error : std::uint32_t {
    none, source_limit, truncated, syntax_error, invalid_utf8, unsupported_encoding, invalid_character,
    invalid_key, invalid_escape, invalid_value, invalid_number, integer_range, number_range,
    invalid_date_time, duplicate_key, duplicate_table, key_conflict, depth_limit, item_limit, model_limit,
    output_limit, null_value, null_in_array, unsupported_root, invalid_text, duplicate_name, invalid_model,
    allocation_failed
};
enum class Version : std::uint8_t { v1_0, v1_1 };

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // parse tree, model nodes and text
    std::uint64_t maximumNodes = 1'000'000;                 // every value, the root and implicit tables included
    std::uint32_t maximumDepth = arken::file_conversion::v1::models::maximumValueDepth; // containers; clamped to 256
};
struct ReadOptions {
    Version version = Version::v1_0;
};
struct ReadStatistics {
    std::uint64_t values = 0;                 // nodes
    std::uint32_t depth = 0;                  // deepest container nesting, the root counts as 1
    std::uint64_t comments = 0;               // skipped, never carried
    std::uint64_t numbersRounded = 0;         // floats written with more than 17 significant digits
    std::uint64_t numbersUnderflowed = 0;     // nonzero literals below the double range, now zero
    std::uint64_t lineEndingsNormalized = 0;  // CR LF inside multi-line strings, held as LF
    bool byteOrderMark = false;
};
struct ReadResult {
    Error error = Error::none;
    std::uint64_t line = 0, column = 0; // 1-based position of the failure, 0 when it has none
    Value value;                        // an object on success, null on failure
    ReadStatistics statistics;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] ReadResult Read(std::span<const std::byte>, const ReadOptions& = {}, const Limits& = {}) noexcept;

// TOML has no null. dropMembers omits object members and rejects nulls inside arrays (omitting
// those would shift the elements after them); drop omits both; emptyText writes "".
enum class Nulls : std::uint8_t { dropMembers, drop, emptyText, reject };
// What to do with an unsigned integer above INT64_MAX.
enum class LargeIntegers : std::uint8_t { reject, real, text };
struct WriteOptions {
    Nulls nulls = Nulls::dropMembers;
    LargeIntegers largeIntegers = LargeIntegers::reject;
    bool sortKeys = false;         // by code point, at every level
    bool multilineStrings = false; // a key's text that holds line feeds becomes a """ string
    // The key that holds a root which is not an object. Empty: arrays go under "items" and any
    // other root is Error::unsupported_root.
    std::string rootKey;
};
struct WriteResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    std::uint64_t nullsDropped = 0, nullsAsText = 0;
    std::uint64_t bytesAsBase64 = 0;
    std::uint64_t timestampsAsText = 0;    // timestamps TOML has no literal for, such as week dates
    std::uint64_t largeIntegersAsReal = 0, largeIntegersAsText = 0;
    std::uint64_t nanPayloadsDropped = 0;
    std::uint64_t tablesReordered = 0;     // objects whose nested tables moved behind their plain values
    std::string rootKey;                   // set when the root was wrapped
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] WriteResult Write(const Value&, const WriteOptions& = {}, const Limits& = {}) noexcept;

[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::toml

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_toml_register(arken::file_conversion::v1::registry::Registry&);
