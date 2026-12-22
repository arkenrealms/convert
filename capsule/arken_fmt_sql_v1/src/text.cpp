#include "text.hpp"
#include <array>

namespace arken::fmt::sql {
std::string_view DialectName(Dialect dialect) noexcept {
    switch (dialect) {
    case Dialect::automatic: return "auto";
    case Dialect::ansi: return "ansi";
    case Dialect::sqlite: return "sqlite";
    case Dialect::postgres: return "postgres";
    case Dialect::mysql: return "mysql";
    case Dialect::mssql: return "mssql";
    }
    return "ansi";
}
namespace detail {
std::string Folded(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = Lower(c);
    return out;
}
bool Begins(std::string_view text, std::string_view lowercase) noexcept {
    if (text.size() < lowercase.size()) return false;
    for (std::size_t i = 0; i < lowercase.size(); ++i)
        if (Lower(text[i]) != lowercase[i]) return false;
    return true;
}
bool Same(std::string_view text, std::string_view lowercase) noexcept {
    return text.size() == lowercase.size() && Begins(text, lowercase);
}
bool Contains(std::string_view text, std::string_view lowercase) noexcept {
    for (std::size_t i = 0; i + lowercase.size() <= text.size(); ++i)
        if (Begins(text.substr(i), lowercase)) return true;
    return false;
}
bool ValidUtf8(std::string_view s) noexcept {
    std::size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) { ++i; continue; }
        std::size_t extra = 0;
        std::uint32_t value = 0, least = 0;
        if ((c & 0xe0) == 0xc0) { extra = 1; value = c & 0x1fu; least = 0x80; }
        else if ((c & 0xf0) == 0xe0) { extra = 2; value = c & 0x0fu; least = 0x800; }
        else if ((c & 0xf8) == 0xf0) { extra = 3; value = c & 0x07u; least = 0x10000; }
        else return false;
        if (s.size() - i <= extra) return false;
        for (std::size_t k = 1; k <= extra; ++k) {
            const auto next = static_cast<unsigned char>(s[i + k]);
            if ((next & 0xc0) != 0x80) return false;
            value = (value << 6) | (next & 0x3fu);
        }
        if (value < least || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return false;
        i += extra + 1;
    }
    return true;
}
bool AppendUtf8(std::string& out, std::uint32_t c) {
    if (c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) return false;
    if (c < 0x80) out.push_back(static_cast<char>(c));
    else if (c < 0x800) {
        out.push_back(static_cast<char>(0xc0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xe0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (c >> 18)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    }
    return true;
}
bool NormalNumber(std::string_view s, std::string& out) {
    std::size_t p = 0;
    const auto digits = [&] {
        const auto start = p;
        while (p < s.size() && Digit(s[p])) ++p;
        return s.substr(start, p - start);
    };
    const bool negative = !s.empty() && s[0] == '-';
    if (!s.empty() && (s[0] == '-' || s[0] == '+')) ++p;
    auto whole = digits();
    std::string_view fraction, exponent;
    bool minus = false;
    if (p < s.size() && s[p] == '.') { ++p; fraction = digits(); }
    if (whole.empty() && fraction.empty()) return false;
    if (p < s.size() && Lower(s[p]) == 'e') {
        ++p;
        if (p < s.size() && (s[p] == '-' || s[p] == '+')) { minus = s[p] == '-'; ++p; }
        exponent = digits();
        if (exponent.empty()) return false;
    }
    if (p != s.size()) return false;
    while (whole.size() > 1 && whole[0] == '0') whole.remove_prefix(1);
    std::string result = negative ? "-" : "";
    result += whole.empty() ? std::string_view("0") : whole;
    if (!fraction.empty()) (result += '.') += fraction;
    if (!exponent.empty()) ((result += 'e') += minus ? "-" : "") += exponent;
    // Keep the source spelling when it already is a JSON number.
    if (JsonNumber(s)) out.assign(s);
    else out = std::move(result);
    return true;
}
bool JsonNumber(std::string_view s) noexcept {
    std::size_t p = 0;
    const auto digits = [&] {
        const auto start = p;
        while (p < s.size() && Digit(s[p])) ++p;
        return p - start;
    };
    if (p < s.size() && s[p] == '-') ++p;
    const auto start = p, count = digits();
    if (!count || (count > 1 && s[start] == '0')) return false;
    if (p < s.size() && s[p] == '.') {
        ++p;
        if (!digits()) return false;
    }
    if (p < s.size() && Lower(s[p]) == 'e') {
        ++p;
        if (p < s.size() && (s[p] == '-' || s[p] == '+')) ++p;
        if (!digits()) return false;
    }
    return p == s.size();
}
namespace {
// `count` digits at `at` as a number, or -1.
int Field(std::string_view s, std::size_t at, std::size_t count) noexcept {
    if (at + count > s.size()) return -1;
    int value = 0;
    for (std::size_t i = at; i < at + count; ++i) {
        if (!Digit(s[i])) return -1;
        value = value * 10 + (s[i] - '0');
    }
    return value;
}
bool TimeOfDay(std::string_view s, std::size_t* fraction) noexcept {
    if (s.size() < 8 || s[2] != ':' || s[5] != ':') return false;
    const int h = Field(s, 0, 2), m = Field(s, 3, 2), second = Field(s, 6, 2);
    if (h < 0 || h > 23 || m < 0 || m > 59 || second < 0 || second > 59) return false;
    if (s.size() == 8) return true;
    if (s[8] != '.' || s.size() == 9) return false;
    for (std::size_t i = 9; i < s.size(); ++i)
        if (!Digit(s[i])) return false;
    if (fraction) *fraction = s.size() - 9;
    return true;
}
}
Moment ParseMoment(std::string_view s, std::size_t* fraction) noexcept {
    if (fraction) *fraction = 0;
    if (s.size() > 40) return Moment::none;
    if (TimeOfDay(s, fraction)) return Moment::time;
    if (s.size() < 10 || s[4] != '-' || s[7] != '-') return Moment::none;
    const int year = Field(s, 0, 4), month = Field(s, 5, 2), day = Field(s, 8, 2);
    if (year < 1 || month < 1 || month > 12 || day < 1) return Moment::none;
    constexpr std::array<int, 12> lengths{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (day > lengths[static_cast<std::size_t>(month - 1)] + (month == 2 && leap ? 1 : 0)) return Moment::none;
    if (s.size() == 10) return Moment::date;
    if (s[10] != 'T' && s[10] != ' ') return Moment::none;
    return TimeOfDay(s.substr(11), fraction) ? Moment::timestamp : Moment::none;
}

bool NormalMoment(std::string& text) {
    if (ParseMoment(text) != Moment::none) return true;
    const std::string_view s = text;
    if (s.size() < 5 || s.size() > 40) return false;
    std::size_t p = 0;
    std::string out;
    // One or two digits, padded.
    const auto field = [&] {
        const auto start = p;
        while (p < s.size() && Digit(s[p])) ++p;
        if (p == start || p - start > 2) return false;
        if (p - start == 1) out += '0';
        out += s.substr(start, p - start);
        return true;
    };
    std::size_t year = 0;
    while (year < s.size() && Digit(s[year])) ++year;
    if (year == 8) {
        out = std::string(s.substr(0, 4)) + "-" + std::string(s.substr(4, 2)) + "-" + std::string(s.substr(6, 2));
        p = 8;
    } else if (year == 4 && year < s.size() && (s[4] == '/' || s[4] == '-')) {
        out = std::string(s.substr(0, 4)) + "-";
        p = 5;
        if (!field() || p >= s.size() || s[p] != s[4]) return false;
        ++p;
        out += '-';
        if (!field()) return false;
    } else {
        return false;
    }
    if (p < s.size()) {
        if (s[p] != ' ' && s[p] != 'T') return false;
        ++p;
        out += 'T';
        if (!field() || p >= s.size() || s[p] != ':') return false;
        ++p;
        out += ':';
        if (!field()) return false;
        if (p == s.size()) out += ":00";
        else out += s.substr(p);
    }
    if (ParseMoment(out) == Moment::none) return false;
    text = std::move(out);
    return true;
}

std::string ToUtf8(std::span<const std::byte> source, Encoding encoding, std::string& name) {
    const std::string_view raw(reinterpret_cast<const char*>(source.data()), source.size());
    const auto at = [&](std::size_t i) { return std::to_integer<std::uint32_t>(source[i]); };
    std::size_t start = 0;
    const bool mark8 = raw.substr(0, 3) == "\xef\xbb\xbf";
    const bool little = raw.substr(0, 2) == "\xff\xfe", big = raw.substr(0, 2) == "\xfe\xff";
    if (encoding == Encoding::automatic)
        encoding = little ? Encoding::utf16le : big ? Encoding::utf16be : Encoding::utf8;
    std::string out;
    if (encoding == Encoding::utf8) {
        name = "utf-8";
        out.assign(raw.substr(mark8 ? 3 : 0));
        return out;
    }
    if (encoding == Encoding::windows1252) {
        name = "windows-1252";
        constexpr std::array<std::uint16_t, 32> upper{0x20ac, 0, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160,
            0x2039, 0x0152, 0, 0x017d, 0, 0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a,
            0x0153, 0, 0x017e, 0x0178};
        for (std::size_t i = 0; i < raw.size(); ++i) {
            auto c = at(i);
            // The five unassigned positions map to the C1 controls, as in the WHATWG table.
            if (c >= 0x80 && c < 0xa0 && upper[c - 0x80]) c = upper[c - 0x80];
            (void)AppendUtf8(out, c);
        }
        return out;
    }
    const bool le = encoding == Encoding::utf16le;
    name = le ? "utf-16le" : "utf-16be";
    if (le ? little : big) start = 2;
    if (raw.size() % 2) Fail("truncated", "The UTF-16 text ends in the middle of a code unit.");
    const auto unit = [&](std::size_t i) { return le ? at(i) | (at(i + 1) << 8) : (at(i) << 8) | at(i + 1); };
    for (std::size_t i = start; i < raw.size(); i += 2) {
        auto c = unit(i);
        if (c >= 0xd800 && c <= 0xdbff && i + 3 < raw.size()) {
            const auto low = unit(i + 2);
            if (low >= 0xdc00 && low <= 0xdfff) {
                c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                i += 2;
            }
        }
        if (!AppendUtf8(out, c)) Fail("invalid_encoding", "The UTF-16 text holds an unpaired surrogate.");
    }
    return out;
}
}
}
