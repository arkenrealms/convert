#include "text.hpp"
#include <cstdint>

namespace arken::fmt::toml::detail {
std::size_t FindInvalidUtf8(std::string_view text) noexcept {
    const auto at = [&](std::size_t i) { return static_cast<std::uint8_t>(text[i]); };
    std::size_t i = 0;
    while (i < text.size()) {
        const auto lead = at(i);
        if (lead < 0x80) {
            ++i;
            continue;
        }
        std::size_t length = 0;
        std::uint8_t low = 0x80, high = 0xbf; // range of the second byte
        if (lead >= 0xc2 && lead <= 0xdf) length = 2;
        else if (lead >= 0xe0 && lead <= 0xef) {
            length = 3;
            if (lead == 0xe0) low = 0xa0;
            if (lead == 0xed) high = 0x9f;
        } else if (lead >= 0xf0 && lead <= 0xf4) {
            length = 4;
            if (lead == 0xf0) low = 0x90;
            if (lead == 0xf4) high = 0x8f;
        } else return i;
        if (text.size() - i < length || at(i + 1) < low || at(i + 1) > high) return i;
        for (std::size_t k = 2; k < length; ++k)
            if (at(i + k) < 0x80 || at(i + k) > 0xbf) return i;
        i += length;
    }
    return std::string_view::npos;
}

namespace {
// Two digits at `p`, at most `maximum`; -1 when absent or out of range.
int Two(std::string_view t, std::size_t p, int maximum) noexcept {
    if (p + 2 > t.size() || !IsDigit(t[p]) || !IsDigit(t[p + 1])) return -1;
    const int value = (t[p] - '0') * 10 + (t[p + 1] - '0');
    return value <= maximum ? value : -1;
}
bool Date(std::string_view t) noexcept { // exactly ten characters
    if (t.size() != 10 || t[4] != '-' || t[7] != '-') return false;
    const int century = Two(t, 0, 99), rest = Two(t, 2, 99), month = Two(t, 5, 12), day = Two(t, 8, 31);
    if (century < 0 || rest < 0 || month < 1 || day < 1) return false;
    const int year = century * 100 + rest;
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (month == 2) return day <= (leap ? 29 : 28);
    return day <= (month == 4 || month == 6 || month == 9 || month == 11 ? 30 : 31);
}
}

std::optional<std::string> NormalizeTimestamp(std::string_view t, bool optionalSeconds) {
    std::string out;
    std::size_t p = 0;
    bool dated = false;
    if (t.size() >= 10 && t[4] == '-') {
        if (!Date(t.substr(0, 10))) return std::nullopt;
        out.append(t.substr(0, 10));
        if (t.size() == 10) return out;
        if (t[10] != 'T' && t[10] != 't' && t[10] != ' ') return std::nullopt;
        out.push_back('T');
        p = 11;
        dated = true;
    }
    if (Two(t, p, 23) < 0 || p + 2 >= t.size() || t[p + 2] != ':' || Two(t, p + 3, 59) < 0) return std::nullopt;
    out.append(t.substr(p, 5));
    p += 5;
    if (p < t.size() && t[p] == ':') {
        if (Two(t, p + 1, 60) < 0) return std::nullopt; // 60: leap second
        out.append(t.substr(p, 3));
        p += 3;
        if (p < t.size() && t[p] == '.') {
            const auto first = p++;
            while (p < t.size() && IsDigit(t[p])) ++p;
            if (p == first + 1) return std::nullopt;
            out.append(t.substr(first, p - first));
        }
    } else if (optionalSeconds) out.append(":00");
    else return std::nullopt;
    if (p == t.size()) return out;
    if (!dated) return std::nullopt;
    if (t[p] == 'Z' || t[p] == 'z') {
        if (p + 1 != t.size()) return std::nullopt;
        out.push_back('Z');
        return out;
    }
    if ((t[p] != '+' && t[p] != '-') || t.size() - p != 6 || t[p + 3] != ':') return std::nullopt;
    if (Two(t, p + 1, 23) < 0 || Two(t, p + 4, 59) < 0) return std::nullopt;
    out.append(t.substr(p, 6));
    return out;
}
}
