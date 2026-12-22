#pragma once
#include "arken_fmt_avro_v1/avro.hpp"
#include <memory>

namespace arken::fmt::avro::detail {
using Bytes = std::span<const std::byte>;
// Internal control flow only: every public entry point converts it into a typed result.
struct Failure {
    Error error;
    std::string detail;
};
[[noreturn]] void Fail(Error error, std::string detail = {});
// Printable, at most 96 bytes, valid UTF-8: safe for messages and reports.
[[nodiscard]] std::string Printable(std::string_view text);
[[nodiscard]] bool ValidUtf8(std::string_view text) noexcept;

// ---- Schema -------------------------------------------------------------
enum class Kind : std::uint8_t {
    null, boolean, int32, int64, float32, float64, bytes, string, record, enumeration, array, map, unionType, fixed
};
enum class Logical : std::uint8_t {
    none, decimal, bigDecimal, uuid, date, timeMillis, timeMicros, timestampMillis, timestampMicros, timestampNanos,
    localTimestampMillis, localTimestampMicros, localTimestampNanos, duration
};
struct Field {
    std::string name;
    std::uint32_t type = 0;
};
struct Type {
    Kind kind = Kind::null;
    Logical logical = Logical::none;
    std::uint32_t precision = 0, scale = 0; // decimal
    std::uint64_t size = 0;                 // fixed
    std::uint32_t item = 0;                 // array items, map values
    std::uint32_t valueBranches = 0;        // union: branches other than null
    std::string name;                       // full name of a named type
    std::vector<Field> fields;              // record
    std::vector<std::string> symbols;       // enumeration
    std::vector<std::uint32_t> branches;    // union
};
struct Schema {
    std::vector<Type> types; // named-type references are indices, so recursion needs no ownership cycle
    std::uint32_t root = 0;
};
[[nodiscard]] Schema ParseSchema(std::string_view json, const Limits& limits, Info& info);
[[nodiscard]] std::string_view KindName(Kind) noexcept;

// ---- Block codecs --------------------------------------------------------
enum class Codec : std::uint8_t { null, deflate, snappy };
class Decompressor {
public:
    // The returned view is valid until the next call. `maximum` bounds the output.
    [[nodiscard]] Bytes deflate(Bytes input, std::uint64_t maximum);
    [[nodiscard]] Bytes snappy(Bytes input, std::uint64_t maximum); // includes the CRC-32 trailer
private:
    void grow(std::size_t capacity);
    std::unique_ptr<std::byte[]> output_;
    std::size_t capacity_ = 0;
    std::vector<std::byte> input_;
};
} // namespace arken::fmt::avro::detail
