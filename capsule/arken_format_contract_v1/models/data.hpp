#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// "data" model: an ordered, JSON-superset value tree shared by structured data
// formats (JSON, YAML, TOML, XML mappings, INI, property lists, MessagePack,
// CBOR, BSON, ...). Header-only; no I/O.
namespace arken::file_conversion::v1::models {
enum class ValueKind : std::uint8_t {
    null, boolean, integer, unsignedInteger, real, text, bytes, timestamp, array, object
};
struct Member;
struct Value {
    ValueKind kind = ValueKind::null;
    bool boolean = false;
    std::int64_t integer = 0;          // kind integer
    std::uint64_t unsignedInteger = 0; // kind unsignedInteger: only for values above INT64_MAX
    double real = 0;                   // kind real: may be NaN or +-infinity when the source format allows it;
                                       // a writer whose format cannot represent the value must fail, not substitute
    std::string text;                  // kind text: valid UTF-8. kind timestamp: RFC 3339 text
                                       // ("2026-01-31T12:00:00Z", local date-times and bare dates/times allowed)
    std::vector<std::byte> bytes;      // kind bytes: a writer without a binary type writes base64 text and reports it
    std::vector<Value> array;          // kind array
    std::vector<Member> object;        // kind object: insertion order preserved; readers reject duplicate names

    [[nodiscard]] static Value Null();
    [[nodiscard]] static Value Boolean(bool v);
    [[nodiscard]] static Value Integer(std::int64_t v);
    [[nodiscard]] static Value Unsigned(std::uint64_t v);
    [[nodiscard]] static Value Real(double v);
    [[nodiscard]] static Value Text(std::string v);
    [[nodiscard]] static Value Timestamp(std::string v);
    [[nodiscard]] static Value Bytes(std::vector<std::byte> v);
    [[nodiscard]] static Value Array();
    [[nodiscard]] static Value Object();
};
struct Member {
    std::string name; // valid UTF-8
    Value value;
};
// Defined once Member is complete: a constexpr std::vector destructor is instantiated on first use.
inline Value Value::Null() { return {}; }
inline Value Value::Boolean(bool v) { Value x; x.kind = ValueKind::boolean; x.boolean = v; return x; }
inline Value Value::Integer(std::int64_t v) { Value x; x.kind = ValueKind::integer; x.integer = v; return x; }
inline Value Value::Unsigned(std::uint64_t v) {
    Value x;
    if (v <= static_cast<std::uint64_t>(INT64_MAX)) { x.kind = ValueKind::integer; x.integer = static_cast<std::int64_t>(v); }
    else { x.kind = ValueKind::unsignedInteger; x.unsignedInteger = v; }
    return x;
}
inline Value Value::Real(double v) { Value x; x.kind = ValueKind::real; x.real = v; return x; }
inline Value Value::Text(std::string v) { Value x; x.kind = ValueKind::text; x.text = std::move(v); return x; }
inline Value Value::Timestamp(std::string v) { Value x; x.kind = ValueKind::timestamp; x.text = std::move(v); return x; }
inline Value Value::Bytes(std::vector<std::byte> v) { Value x; x.kind = ValueKind::bytes; x.bytes = std::move(v); return x; }
inline Value Value::Array() { Value x; x.kind = ValueKind::array; return x; }
inline Value Value::Object() { Value x; x.kind = ValueKind::object; return x; }
// Readers bound nesting depth (at most 256), node count (Limits::maximumItems) and total
// text/bytes (Limits::maximumModelBytes) before allocating, and reject invalid UTF-8.
inline constexpr std::uint32_t maximumValueDepth = 256;
} // namespace arken::file_conversion::v1::models
