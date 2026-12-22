#pragma once
#include "codec.hpp"

// Private: the few lexical rules of C shared by the XBM and XPM readers.
namespace arken::fmt::legacyimg::detail {
constexpr bool IsSpace(char c) noexcept { return c == ' ' || (c >= '\t' && c <= '\r'); }
constexpr bool IsDigit(char c) noexcept { return c >= '0' && c <= '9'; }
constexpr bool IsWord(char c) noexcept { return IsDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
constexpr char Lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
constexpr int HexDigit(char c) noexcept {
    return IsDigit(c) ? c - '0' : Lower(c) >= 'a' && Lower(c) <= 'f' ? Lower(c) - 'a' + 10 : -1;
}
[[nodiscard]] inline std::string_view TextOf(Bytes b) noexcept { return {reinterpret_cast<const char*>(b.data()), b.size()}; }

struct Scanner {
    std::string_view text;
    std::size_t at = 0;
    [[nodiscard]] bool done() const noexcept { return at >= text.size(); }
    [[nodiscard]] char peek() const noexcept { return done() ? '\0' : text[at]; }
    [[nodiscard]] bool starts(std::string_view s) const noexcept { return text.substr(at).starts_with(s); }
    // Skips white space, a UTF-8 byte order mark at the start, and comments.
    void skip() {
        if (at == 0 && starts("\xef\xbb\xbf")) at = 3;
        while (!done()) {
            if (IsSpace(peek())) { ++at; continue; }
            if (starts("//")) { line(); continue; }
            if (!starts("/*")) return;
            const auto end = text.find("*/", at + 2);
            if (end == std::string_view::npos) Throw(Error::truncated, "The C source ends inside a comment.");
            at = end + 2;
        }
    }
    // The rest of the current line, without its terminator.
    std::string_view line() {
        const auto from = at;
        while (!done() && text[at] != '\n' && text[at] != '\r') ++at;
        return text.substr(from, at - from);
    }
    // An identifier or number; empty at punctuation.
    std::string_view word() {
        const auto from = at;
        while (!done() && IsWord(text[at])) ++at;
        return text.substr(from, at - from);
    }
};
// C integer: decimal, 0x hexadecimal or 0 octal, with optional u/l suffixes.
[[nodiscard]] inline bool ParseInteger(std::string_view s, std::uint64_t& out) noexcept {
    while (!s.empty() && (Lower(s.back()) == 'u' || Lower(s.back()) == 'l')) s.remove_suffix(1);
    int base = 10;
    if (s.size() > 2 && s[0] == '0' && Lower(s[1]) == 'x') { base = 16; s.remove_prefix(2); }
    else if (s.size() > 1 && s[0] == '0') { base = 8; s.remove_prefix(1); }
    if (s.empty()) return false;
    std::uint64_t value = 0;
    for (const char c : s) {
        const int digit = HexDigit(c);
        if (digit < 0 || digit >= base) return false;
        value = value * static_cast<unsigned>(base) + static_cast<unsigned>(digit);
        if (value > 0xffffffffu) return false;
    }
    out = value;
    return true;
}
} // namespace arken::fmt::legacyimg::detail
