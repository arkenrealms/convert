#include "scalar.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <cmath>
#include <limits>

namespace arken::fmt::yaml::detail {
namespace {
using Kind = arken::file_conversion::v1::models::ValueKind;
bool Digit(char c) noexcept { return c >= '0' && c <= '9'; }
int Hex(char c) noexcept {
    if (Digit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
bool OneOf(std::string_view text, std::initializer_list<std::string_view> words) noexcept {
    for (const auto word : words)
        if (text == word) return true;
    return false;
}
std::size_t Digits(std::string_view text, std::size_t& at) noexcept {
    const auto start = at;
    while (at < text.size() && Digit(text[at])) ++at;
    return at - start;
}
std::size_t LooseDigits(std::string_view text, std::size_t& at) noexcept { // digits and underscores
    const auto start = at;
    while (at < text.size() && (Digit(text[at]) || text[at] == '_')) ++at;
    return at - start;
}
bool Exponent(std::string_view text, std::size_t& at) noexcept {
    if (at == text.size()) return true;
    if (text[at] != 'e' && text[at] != 'E') return false;
    ++at;
    if (at < text.size() && (text[at] == '+' || text[at] == '-')) ++at;
    return Digits(text, at) > 0 && at == text.size();
}
// The value of a valid decimal literal that from_chars reported as out of range.
double OutOfRange(std::string_view text) noexcept {
    std::int64_t magnitude = 0; // decimal position of the first significant digit
    bool point = false, significant = false;
    std::size_t at = 0;
    for (; at < text.size() && text[at] != 'e' && text[at] != 'E'; ++at) {
        if (text[at] == '.') { point = true; continue; }
        if (text[at] != '0') significant = true;
        if (!point && significant) ++magnitude;
        if (point && !significant) --magnitude;
    }
    if (!significant) return 0;
    std::int64_t exponent = 0;
    if (at < text.size()) {
        ++at;
        bool negative = false;
        if (at < text.size() && (text[at] == '+' || text[at] == '-')) negative = text[at++] == '-';
        for (; at < text.size(); ++at)
            if (exponent < 1'000'000'000'000) exponent = exponent * 10 + (text[at] - '0');
        if (negative) exponent = -exponent;
    }
    return magnitude + exponent > 0 ? std::numeric_limits<double>::infinity() : 0.0;
}
bool DecimalReal(std::string_view text, bool negative, Scalar& out) noexcept {
    double value = 0;
    const auto parsed = arken::number_text::FromChars(text.data(), text.data() + text.size(), value, std::chars_format::general);
    if (parsed.ec == std::errc::result_out_of_range) { value = OutOfRange(text); out.approximated = true; }
    else if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) return false;
    out.kind = Kind::real;
    out.real = negative ? -value : value;
    return true;
}
struct TimestampFields {
    std::string_view year, month, day, hour, minute, second, fraction, zoneHour, zoneMinute;
    char zone = 0; // 0, 'Z', '+', '-'
};
bool TimestampGrammar(std::string_view text, TimestampFields& f) noexcept {
    std::size_t at = 0;
    const auto field = [&](std::string_view& out, std::size_t minimum, std::size_t maximum) {
        const auto start = at;
        const auto count = Digits(text, at);
        out = text.substr(start, count);
        return count >= minimum && count <= maximum;
    };
    const auto literal = [&](char c) {
        if (at >= text.size() || text[at] != c) return false;
        ++at;
        return true;
    };
    const auto blanks = [&] {
        const auto start = at;
        while (at < text.size() && (text[at] == ' ' || text[at] == '\t')) ++at;
        return at > start;
    };
    if (!field(f.year, 4, 4) || !literal('-') || !field(f.month, 1, 2) || !literal('-') || !field(f.day, 1, 2)) return false;
    if (at == text.size()) return f.month.size() == 2 && f.day.size() == 2;
    if (!literal('T') && !literal('t') && !blanks()) return false;
    if (!field(f.hour, 1, 2) || !literal(':') || !field(f.minute, 2, 2) || !literal(':') || !field(f.second, 2, 2)) return false;
    if (literal('.')) {
        const auto start = at;
        Digits(text, at);
        f.fraction = text.substr(start, at - start);
    }
    if (at == text.size()) return true;
    blanks();
    if (literal('Z') || literal('z')) { f.zone = 'Z'; return at == text.size(); }
    if (literal('+')) f.zone = '+';
    else if (literal('-')) f.zone = '-';
    else return false;
    if (!field(f.zoneHour, 1, 2)) return false;
    if (at == text.size()) return true;
    return literal(':') && field(f.zoneMinute, 2, 2) && at == text.size();
}
int Number(std::string_view digits) noexcept {
    int value = 0;
    for (const char c : digits) value = value * 10 + (c - '0');
    return value;
}
}

bool ParseInteger(std::string_view text, Scalar& out) noexcept {
    if (text.empty()) return false;
    const bool negative = text[0] == '-';
    const bool prefixed = text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'o');
    const auto body = text.substr(prefixed ? 2 : (negative || text[0] == '+' ? 1 : 0));
    if (body.empty()) return false;
    const unsigned base = !prefixed ? 10 : (text[1] == 'x' ? 16 : 8);
    std::uint64_t value = 0;
    bool wide = false;
    for (const char c : body) {
        const int digit = Hex(c);
        if (digit < 0 || static_cast<unsigned>(digit) >= base) return false;
        const auto d = static_cast<std::uint64_t>(digit);
        if (value > (std::numeric_limits<std::uint64_t>::max() - d) / base) wide = true;
        else value = value * base + d;
    }
    constexpr std::uint64_t minimumMagnitude = std::uint64_t(1) << 63;
    if (negative && value > minimumMagnitude) wide = true;
    if (wide) {
        if (base == 10) {
            if (!DecimalReal(body, negative, out)) return false;
        } else {
            double real = 0;
            for (const char c : body) real = real * base + Hex(c);
            out.kind = Kind::real;
            out.real = real;
        }
        out.approximated = true;
        return true;
    }
    if (negative) {
        out.kind = Kind::integer;
        out.integer = value == minimumMagnitude ? std::numeric_limits<std::int64_t>::min() : -static_cast<std::int64_t>(value);
    } else if (value < minimumMagnitude) {
        out.kind = Kind::integer;
        out.integer = static_cast<std::int64_t>(value);
    } else {
        out.kind = Kind::unsignedInteger;
        out.unsignedInteger = value;
    }
    return true;
}

bool ParseReal(std::string_view text, Scalar& out) noexcept {
    if (OneOf(text, {".nan", ".NaN", ".NAN"})) {
        out.kind = Kind::real;
        out.real = std::numeric_limits<double>::quiet_NaN();
        return true;
    }
    if (text.empty()) return false;
    const bool negative = text[0] == '-';
    const auto body = text.substr(negative || text[0] == '+' ? 1 : 0);
    if (OneOf(body, {".inf", ".Inf", ".INF"})) {
        out.kind = Kind::real;
        out.real = negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
        return true;
    }
    std::size_t at = 0;
    const auto whole = Digits(body, at);
    std::size_t fraction = 0;
    if (at < body.size() && body[at] == '.') { ++at; fraction = Digits(body, at); }
    if (whole + fraction == 0 || !Exponent(body, at)) return false;
    return DecimalReal(body, negative, out);
}

Scalar ResolveCore(std::string_view text) noexcept {
    Scalar out;
    if (text.empty() || OneOf(text, {"~", "null", "Null", "NULL"})) { out.kind = Kind::null; return out; }
    if (OneOf(text, {"true", "True", "TRUE"})) { out.kind = Kind::boolean; out.boolean = true; return out; }
    if (OneOf(text, {"false", "False", "FALSE"})) { out.kind = Kind::boolean; return out; }
    if (!Digit(text[0]) && text[0] != '-' && text[0] != '+' && text[0] != '.') return out;
    if (ParseInteger(text, out) || ParseReal(text, out)) return out;
    return Scalar{};
}

bool ParseYaml11Boolean(std::string_view text, bool& value) noexcept {
    if (OneOf(text, {"yes", "Yes", "YES", "on", "On", "ON"})) { value = true; return true; }
    if (OneOf(text, {"no", "No", "NO", "off", "Off", "OFF"})) { value = false; return true; }
    return false;
}

bool LooksTypedInYaml11(std::string_view text) noexcept {
    bool ignored = false;
    if (ParseYaml11Boolean(text, ignored) || OneOf(text, {"y", "Y", "n", "N", "=", "<<"})) return true;
    if (HasTimestampShape(text)) return true;
    if (text.empty()) return false;
    const auto body = text.substr(text[0] == '-' || text[0] == '+' ? 1 : 0);
    if (body.empty()) return false;
    if (body.size() > 2 && body[0] == '0' && (body[1] == 'b' || body[1] == 'x' || body[1] == 'o')) {
        for (const char c : body.substr(2))
            if (Hex(c) < 0 && c != '_') return false;
        return true;
    }
    std::size_t at = 0;
    if (Digit(body[0])) LooseDigits(body, at);
    else if (body[0] != '.') return false;
    if (at == body.size()) return true;
    if (body[at] == ':') { // sexagesimal
        while (at < body.size() && body[at] == ':') {
            ++at;
            const auto count = Digits(body, at);
            if (count < 1 || count > 2) return false;
        }
        if (at < body.size() && body[at] == '.') { ++at; LooseDigits(body, at); }
        return at == body.size();
    }
    if (body[at] == '.') {
        ++at;
        if (LooseDigits(body, at) == 0 && body.size() == 1) return false;
    }
    return Exponent(body, at);
}

bool HasTimestampShape(std::string_view text) noexcept {
    TimestampFields fields;
    return TimestampGrammar(text, fields);
}

bool ParseTimestamp(std::string_view text, std::string& normalized) {
    TimestampFields f;
    if (!TimestampGrammar(text, f)) return false;
    const int year = Number(f.year), month = Number(f.month), day = Number(f.day);
    constexpr int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return false;
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (day < 1 || day > lengths[month - 1] + (month == 2 && leap ? 1 : 0)) return false;
    if (Number(f.hour) > 23 || Number(f.minute) > 59 || Number(f.second) > 60) return false;
    if (Number(f.zoneHour) > 23 || Number(f.zoneMinute) > 59) return false;
    const auto two = [&](std::string_view digits) {
        if (digits.size() < 2) normalized.append(2 - digits.size(), '0');
        normalized += digits;
    };
    normalized = f.year;
    normalized += '-'; two(f.month);
    normalized += '-'; two(f.day);
    if (f.hour.empty()) return true;
    normalized += 'T'; two(f.hour);
    normalized += ':'; two(f.minute);
    normalized += ':'; two(f.second);
    if (!f.fraction.empty()) { normalized += '.'; normalized += f.fraction; }
    if (f.zone == 'Z') normalized += 'Z';
    else if (f.zone) {
        normalized += f.zone; two(f.zoneHour);
        normalized += ':'; two(f.zoneMinute);
    }
    return true;
}

bool IsBareTime(std::string_view text) noexcept {
    if (text.size() < 8 || text[2] != ':' || text[5] != ':') return false;
    for (const std::size_t at : {0u, 1u, 3u, 4u, 6u, 7u})
        if (!Digit(text[at])) return false;
    if (Number(text.substr(0, 2)) > 23 || Number(text.substr(3, 2)) > 59 || Number(text.substr(6, 2)) > 60) return false;
    if (text.size() == 8) return true;
    std::size_t at = 9;
    return text[8] == '.' && Digits(text, at) > 0 && at == text.size();
}

bool DecodeBase64(std::string_view text, std::string& out) {
    std::uint32_t bits = 0;
    unsigned count = 0, padding = 0;
    out.clear();
    out.reserve(text.size() / 4 * 3 + 3);
    for (const char c : text) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') continue;
        if (c == '=') { if (++padding > 2) return false; continue; }
        if (padding) return false;
        std::uint32_t value = 0;
        if (c >= 'A' && c <= 'Z') value = static_cast<std::uint32_t>(c - 'A');
        else if (c >= 'a' && c <= 'z') value = static_cast<std::uint32_t>(c - 'a') + 26;
        else if (Digit(c)) value = static_cast<std::uint32_t>(c - '0') + 52;
        else if (c == '+') value = 62;
        else if (c == '/') value = 63;
        else return false;
        bits = (bits << 6) | value;
        if (++count == 4) {
            out += static_cast<char>((bits >> 16) & 0xff);
            out += static_cast<char>((bits >> 8) & 0xff);
            out += static_cast<char>(bits & 0xff);
            bits = 0;
            count = 0;
        }
    }
    if (count == 0) return padding == 0;
    if (count == 1 || padding != 4 - count) return false;
    if (count == 2) {
        if (bits & 0xf) return false;
        out += static_cast<char>((bits >> 4) & 0xff);
    } else {
        if (bits & 0x3) return false;
        out += static_cast<char>((bits >> 10) & 0xff);
        out += static_cast<char>((bits >> 2) & 0xff);
    }
    return true;
}

void AppendBase64(std::string_view data, std::string& out) {
    constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const auto byte = [&](std::size_t at) { return static_cast<std::uint32_t>(static_cast<unsigned char>(data[at])); };
    for (std::size_t at = 0; at < data.size(); at += 3) {
        const auto left = data.size() - at;
        const std::uint32_t bits = (byte(at) << 16) | (left > 1 ? byte(at + 1) << 8 : 0) | (left > 2 ? byte(at + 2) : 0);
        out += alphabet[(bits >> 18) & 63];
        out += alphabet[(bits >> 12) & 63];
        out += left > 1 ? alphabet[(bits >> 6) & 63] : '=';
        out += left > 2 ? alphabet[bits & 63] : '=';
    }
}

std::size_t DecodeUtf8(std::string_view text, std::size_t at, char32_t& out) noexcept {
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const std::size_t left = text.size() - at;
    const unsigned first = byte(at);
    if (first < 0x80) { out = first; return 1; }
    const std::size_t length = first >= 0xc2 && first <= 0xdf ? 2 : (first >> 4) == 0xe ? 3 : first >= 0xf0 && first <= 0xf4 ? 4 : 0;
    if (length == 0 || left < length) return 0;
    char32_t value = first & (0x7fu >> length);
    for (std::size_t i = 1; i < length; ++i) {
        if ((byte(at + i) & 0xc0) != 0x80) return 0;
        value = (value << 6) | (byte(at + i) & 0x3fu);
    }
    if ((length == 3 && value < 0x800) || (length == 4 && (value < 0x10000 || value > 0x10ffff))) return 0;
    if (value >= 0xd800 && value <= 0xdfff) return 0;
    out = value;
    return length;
}
} // namespace arken::fmt::yaml::detail
