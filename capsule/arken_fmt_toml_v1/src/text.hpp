#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace arken::fmt::toml::detail {
// Offset of the first byte that is not well-formed UTF-8, or npos.
[[nodiscard]] std::size_t FindInvalidUtf8(std::string_view) noexcept;
// Normalised RFC 3339 text of a date, time or date-time: 'T' separator, 'Z', seconds present.
// Fraction digits are kept as written. nullopt when it is not a calendar-valid TOML literal.
[[nodiscard]] std::optional<std::string> NormalizeTimestamp(std::string_view, bool optionalSeconds);
[[nodiscard]] inline bool IsDigit(char c) noexcept { return c >= '0' && c <= '9'; }
[[nodiscard]] inline bool IsBareKey(char c) noexcept {
    return IsDigit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-';
}
}
