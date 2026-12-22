#pragma once
#include "arken_fmt_gltf_v1/gltf.hpp"

namespace arken::fmt::gltf::detail {
using mesh::Failure;
// Internal control flow: thrown as a Failure and turned into a result by the public functions.
[[noreturn]] void Fail(std::string code, std::string message);

// A flat, bounded JSON tree over the source text. Values refer to the text and nothing is copied.
// A value is an index; 0 is the root and, because the root is nobody's child, also means "absent".
class Json {
public:
    using Ref = std::uint32_t;
    enum class Type : std::uint8_t { null, boolean, number, string, array, object };
    // `text` must outlive this object. Throws Failure (invalid_json, truncated, limit_exceeded).
    Json(std::string_view text, bool trailingZeros, std::uint64_t maximumValues, std::uint32_t maximumDepth);

    [[nodiscard]] Type type(Ref v) const noexcept { return values_[v].type; }
    [[nodiscard]] Ref first(Ref v) const noexcept { return values_[v].child; }
    [[nodiscard]] Ref next(Ref v) const noexcept { return values_[v].next; }
    [[nodiscard]] std::uint32_t count(Ref v) const noexcept { return values_[v].count; }
    // The member of an object, or 0. Linear in the object's size.
    [[nodiscard]] Ref find(Ref object, std::string_view key) const noexcept;
    // Like find, but a member of another type is an invalid_document failure.
    [[nodiscard]] Ref member(Ref object, std::string_view key, Type) const;
    // The elements of an optional top-level style array member.
    [[nodiscard]] std::vector<Ref> elements(Ref object, std::string_view key, Type elementType) const;
    [[nodiscard]] double number(Ref) const;
    // A number member that must be a whole number from 0 to `maximum`.
    [[nodiscard]] std::uint64_t integer(Ref) const;
    [[nodiscard]] std::uint64_t integer(Ref object, std::string_view key, std::uint64_t absent) const;
    [[nodiscard]] bool isTrue(Ref v) const noexcept { return v && type(v) == Type::boolean && raw(v) == "true"; }
    // The characters between the quotes, escapes included. Keys have their escapes resolved.
    [[nodiscard]] std::string_view raw(Ref v) const noexcept { return text_.substr(values_[v].begin, values_[v].size); }
    [[nodiscard]] std::string_view key(Ref v) const noexcept {
        const auto& value = values_[v];
        return value.keyEscaped ? std::string_view(escapedKeys_[value.keyBegin]) : text_.substr(value.keyBegin, value.keySize);
    }
    [[nodiscard]] std::string string(Ref) const; // escapes resolved

private:
    struct Value {
        std::uint32_t begin = 0, size = 0, keyBegin = 0, keySize = 0, next = 0, child = 0, count = 0;
        Type type = Type::null;
        bool keyEscaped = false; // keyBegin is an index into escapedKeys_
    };
    [[nodiscard]] static std::string unescape(std::string_view text);
    Ref parse(std::uint32_t depth);
    void space() noexcept;
    void scanString(std::uint32_t& begin, std::uint32_t& size);
    void scanNumber();
    [[nodiscard]] char peek() const;
    void uniqueKeys(Ref object);

    std::string_view text_;
    std::size_t at_ = 0;
    std::vector<Value> values_;
    std::vector<std::string> escapedKeys_; // rare: keys written with escapes
    std::uint64_t maximumValues_;
    std::uint32_t maximumDepth_;
};

// Valid UTF-8 without control characters, trimmed, at most 200 bytes; other bytes become '?'.
[[nodiscard]] std::string CleanName(std::string_view, bool& changed);

// Area-weighted unit normals for the vertices whose flag in `wanted` is set. A vertex without any
// proper triangle gets `fallback`; returns how many did.
std::uint64_t ComputeNormals(mesh::Mesh&, const std::vector<bool>& wanted, const float (&fallback)[3]);

inline void AddCount(mesh::Report& report, std::string name, std::uint64_t value) {
    if (value) report.emplace_back(std::move(name), std::to_string(value));
}
} // namespace arken::fmt::gltf::detail
