#pragma once
#include "arken_fmt_sql_v1/sql.hpp"

// Small text helpers shared by the reader and the writer.
namespace arken::fmt::sql::detail {
// Internal error signal; every public entry point turns it into a Failure.
struct Fault {
    std::string code;
    std::string message;
};
[[noreturn]] inline void Fail(std::string code, std::string message) { throw Fault{std::move(code), std::move(message)}; }

[[nodiscard]] constexpr bool Digit(char c) noexcept { return c >= '0' && c <= '9'; }
[[nodiscard]] constexpr char Lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
[[nodiscard]] constexpr bool Blank(char c) noexcept { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }
[[nodiscard]] constexpr int Hex(char c) noexcept {
    if (Digit(c)) return c - '0';
    const char l = Lower(c);
    return l >= 'a' && l <= 'f' ? l - 'a' + 10 : -1;
}
[[nodiscard]] std::string Folded(std::string_view);
[[nodiscard]] bool Same(std::string_view, std::string_view lowercase) noexcept;   // ASCII case-insensitive
[[nodiscard]] bool Begins(std::string_view, std::string_view lowercase) noexcept; // ASCII case-insensitive prefix
[[nodiscard]] bool Contains(std::string_view, std::string_view lowercase) noexcept;
[[nodiscard]] bool ValidUtf8(std::string_view) noexcept;
[[nodiscard]] bool AppendUtf8(std::string&, std::uint32_t codePoint); // false for surrogates and out of range

// [+-]digits[.digits][e[+-]digits], also ".5" and "5."; the JSON spelling in `out`.
[[nodiscard]] bool NormalNumber(std::string_view, std::string& out);
[[nodiscard]] bool JsonNumber(std::string_view) noexcept;

enum class Moment : std::uint8_t { none, date, timestamp, time };
// ISO 8601 calendar date, date-time ('T' or one space) or time of day with real field values
// and no zone. `fraction` receives the number of fractional second digits.
[[nodiscard]] Moment ParseMoment(std::string_view, std::size_t* fraction = nullptr) noexcept;
// Unambiguous spellings databases accept for date columns: YYYY/M/D, YYYY-M-D, YYYYMMDD, a time
// without seconds. Rewrites `text` to the form ParseMoment reads; false leaves it alone.
[[nodiscard]] bool NormalMoment(std::string& text);

// Whole source as UTF-8 (strings are validated where they are used, so that binary
// literals of a dump do not make the rest unreadable). `name` receives the encoding used.
[[nodiscard]] std::string ToUtf8(std::span<const std::byte>, Encoding, std::string& name);
}
