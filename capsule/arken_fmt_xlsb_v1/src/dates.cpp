#include "biff12.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <cmath>

namespace arken::fmt::xlsb::detail {
namespace {
char Lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool StartsWith(std::string_view text, std::string_view lowered) noexcept {
    if (text.size() < lowered.size()) return false;
    for (std::size_t i = 0; i < lowered.size(); ++i)
        if (Lower(text[i]) != lowered[i]) return false;
    return true;
}
void Pad(std::string& out, std::uint64_t value, std::size_t width) {
    const auto digits = std::to_string(value);
    if (digits.size() < width) out.append(width - digits.size(), '0');
    out += digits;
}
void Clock(std::string& out, std::uint64_t milliseconds) {
    Pad(out, milliseconds / 3'600'000, 2);
    out.push_back(':');
    Pad(out, milliseconds / 60'000 % 60, 2);
    out.push_back(':');
    Pad(out, milliseconds / 1000 % 60, 2);
    if (milliseconds % 1000) {
        out.push_back('.');
        Pad(out, milliseconds % 1000, 3);
    }
}
}

// ECMA-376 Part 1, 18.8.30: the ids every locale shares, the East Asian ids 27-36 and
// 50-58, and the Thai ids 71-81. The file never states their format code.
DateClass BuiltinFormatClass(std::uint32_t id) noexcept {
    if (id >= 14 && id <= 17) return DateClass::date;
    if (id == 22 || id == 77) return DateClass::datetime;
    if (id == 46 || id == 79) return DateClass::elapsed; // [h]:mm:ss
    if ((id >= 18 && id <= 21) || (id >= 45 && id <= 47) || id == 32 || id == 33 || id == 75 || id == 76 || (id >= 78 && id <= 80))
        return DateClass::time;
    if (id == 34 || id == 35 || id == 55 || id == 56) return DateClass::mixed; // Times in Chinese, dates in Japanese.
    if ((id >= 27 && id <= 31) || id == 36 || (id >= 50 && id <= 58) || (id >= 71 && id <= 74) || id == 81) return DateClass::date;
    return DateClass::none;
}

DateClass ClassifyFormatCode(std::string_view code) noexcept {
    bool date = false, time = false, month = false, elapsed = false;
    for (std::size_t i = 0; i < code.size();) {
        const char c = Lower(code[i]);
        const auto rest = code.substr(i);
        if (c == ';') break; // Only the first (positive) section decides.
        if (c == '"') {
            const auto end = code.find('"', i + 1);
            i = end == std::string_view::npos ? code.size() : end + 1;
            continue;
        }
        if (c == '\\' || c == '_' || c == '*') { i += 2; continue; } // The next character is literal, a width or a fill.
        if (c == '[') {
            const auto end = std::min(code.find(']', i + 1), code.size());
            const auto inner = code.substr(i + 1, end - i - 1);
            const char first = inner.empty() ? '\0' : Lower(inner[0]);
            if (first == 'h' || first == 'm' || first == 's') { // Elapsed [h], [mm], [ss]; not [Magenta].
                bool same = true;
                for (const char other : inner) same = same && Lower(other) == first;
                elapsed = elapsed || same;
            }
            i = end == code.size() ? end : end + 1; // Colours, conditions and [$-409] locales are skipped.
            continue;
        }
        if (StartsWith(rest, "general")) { i += 7; continue; }
        if (StartsWith(rest, "am/pm")) { time = true; i += 5; continue; }
        if (StartsWith(rest, "a/p")) { time = true; i += 3; continue; }
        if (c == 'e' && rest.size() > 1 && (rest[1] == '+' || rest[1] == '-')) { i += 2; continue; } // Scientific.
        if (c == 'y' || c == 'd' || c == 'e' || c == 'g' || c == 'b') date = true;
        else if (c == 'h' || c == 's') time = true;
        else if (c == 'm') month = true;
        ++i;
    }
    if (month && !time && !elapsed) date = true; // A lone m is a month; next to h or s it is minutes.
    if (date) return time || elapsed ? DateClass::datetime : DateClass::date;
    if (elapsed) return DateClass::elapsed;
    return time ? DateClass::time : DateClass::none;
}

bool SerialToIso(double serial, DateClass kind, bool date1904, std::string& out) {
    if (kind == DateClass::none || !(serial >= 0) || serial > 2958466.0) return false;
    const auto milliseconds = static_cast<std::uint64_t>(std::llround(serial * 86'400'000.0));
    const auto day = milliseconds / 86'400'000, inDay = milliseconds % 86'400'000;
    out.clear();
    if (kind == DateClass::elapsed) { Clock(out, milliseconds); return true; }
    if (day == 0 && (kind == DateClass::time || kind == DateClass::mixed)) { Clock(out, inDay); return true; }
    std::int64_t days = static_cast<std::int64_t>(day); // Since 1970-01-01.
    if (date1904) days -= 24107;
    else if (day == 0 || day == 60) return false;       // 1900-01-00 and 1900-02-29 do not exist.
    else days -= day < 60 ? 25568 : 25569;
    // Proleptic Gregorian civil date; days + 719468 is positive here.
    const auto z = static_cast<std::uint64_t>(days + 719468);
    const auto era = z / 146097, doe = z - era * 146097;
    const auto yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const auto doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    const auto month = mp < 10 ? mp + 3 : mp - 9;
    const auto year = yoe + era * 400 + (month <= 2 ? 1 : 0);
    if (year > 9999) return false;
    Pad(out, year, 4);
    out.push_back('-');
    Pad(out, month, 2);
    out.push_back('-');
    Pad(out, doy - (153 * mp + 2) / 5 + 1, 2);
    if (inDay || kind == DateClass::datetime || kind == DateClass::time) {
        out.push_back('T');
        Clock(out, inDay);
    }
    return true;
}

std::string NumberText(double value) {
    if (value == 0) return "0"; // Also -0, which Excel shows as 0.
    const double magnitude = std::fabs(value);
    std::array<char, 64> text;
    const auto format = magnitude >= 1e-5 && magnitude < 1e17 ? std::chars_format::fixed : std::chars_format::scientific;
    const auto end = arken::number_text::ToChars(text.data(), text.data() + text.size(), value, format);
    return std::string(text.data(), end.ptr);
}
} // namespace arken::fmt::xlsb::detail
