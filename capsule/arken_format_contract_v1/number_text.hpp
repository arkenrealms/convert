#pragma once
// std::from_chars and std::to_chars for binary32/binary64 on every supported toolchain: libc++ has no
// floating-point from_chars before LLVM 20, and its to_chars needs a macOS 13.3 deployment target.
//
//   number_text::FromChars(first, last, value[, format])
//   number_text::ToChars(first, last, value[, format[, precision]])
//
// Same arguments, grammar, results and locale independence as the standard functions. The standard
// library is used where it is complete; `portable` is the equivalent used elsewhere (it has no
// hexadecimal output). ARKEN_NUMBER_TEXT_PORTABLE_ONLY, set for a whole build, selects `portable`
// everywhere. Integers are forwarded to the standard functions, for generic callers.
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <locale.h>
#include <string>
#include <string_view>
#include <system_error>
#if defined(__APPLE__)
#include <xlocale.h>
#endif

namespace arken::number_text {
template <class T> concept Binary = std::same_as<T, float> || std::same_as<T, double>;

namespace portable {
namespace detail {
inline bool Digit(char c) noexcept { return c >= '0' && c <= '9'; }
inline char Lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
inline bool HexDigit(char c) noexcept { return Digit(c) || (Lower(c) >= 'a' && Lower(c) <= 'f'); }
inline bool Word(const char* first, const char* last, std::string_view word) noexcept {
    if (static_cast<std::size_t>(last - first) < word.size()) return false;
    for (std::size_t i = 0; i < word.size(); ++i)
        if (Lower(first[i]) != word[i]) return false;
    return true;
}
inline bool Has(std::chars_format format, std::chars_format flag) noexcept { return (format & flag) == flag; }

// Correctly rounded strtod in the "C" locale whatever the process locale is; errno is preserved.
template <Binary T> T Parse(const char* text) noexcept {
    static const locale_t classic = newlocale(LC_ALL_MASK, "C", locale_t{});
    const int saved = errno;
    T value;
    if constexpr (std::same_as<T, float>) value = strtof_l(text, nullptr, classic);
    else value = strtod_l(text, nullptr, classic);
    errno = saved;
    return value;
}

// printf output with the process locale's decimal separator, whatever its bytes, turned into '.'.
inline std::string Print(const char* format, int precision, double value) {
    char fixed[128];
    std::string text;
    const int size = std::snprintf(fixed, sizeof fixed, format, precision, value);
    if (size < 0) return text;
    if (static_cast<std::size_t>(size) < sizeof fixed) text.assign(fixed, static_cast<std::size_t>(size));
    else {
        text.resize(static_cast<std::size_t>(size) + 1);
        std::snprintf(text.data(), text.size(), format, precision, value);
        text.pop_back();
    }
    std::string out;
    out.reserve(text.size());
    bool separator = false;
    for (const char c : text) {
        const bool plain = Digit(c) || c == '-' || c == '+' || c == 'e';
        if (plain) out.push_back(c);
        else if (!separator) out.push_back('.');
        separator = !plain;
    }
    return out;
}

struct Decimal {
    std::string digits; // no trailing zeros except for zero itself
    int exponent = 0;   // of the first digit
};
inline Decimal Split(const std::string& scientific) {
    Decimal d;
    const auto e = scientific.find('e');
    for (std::size_t i = 0; i < e; ++i)
        if (Digit(scientific[i])) d.digits.push_back(scientific[i]);
    d.exponent = std::atoi(scientific.c_str() + e + 1);
    return d;
}
inline std::string Exponent(int exponent) {
    const auto magnitude = std::to_string(std::abs(exponent));
    return std::string(exponent < 0 ? "e-" : "e+") + (magnitude.size() < 2 ? "0" : "") + magnitude;
}
template <Binary T> bool Reads(const Decimal& d, T magnitude) {
    return Parse<T>((d.digits + "e" + std::to_string(d.exponent - static_cast<int>(d.digits.size()) + 1)).c_str()) == magnitude;
}
// The fewest significant digits that read back as `magnitude` (finite, not negative), and the
// closest such digits to it.
template <Binary T> Decimal Shortest(T magnitude) {
    using Limits = std::numeric_limits<T>;
    const auto at = [&](int digits) { return Split(Print("%.*e", digits - 1, static_cast<double>(magnitude))); };
    const auto trim = [](Decimal d) {
        while (d.digits.size() > 1 && d.digits.back() == '0') d.digits.pop_back();
        return d;
    };
    int digits = 1;
    if (magnitude == 0) return at(1);
    if (magnitude >= Limits::min()) {
        // Every decimal of up to digits10 digits survives a normal value, so one probe finds them all.
        const auto probe = at(Limits::digits10);
        if (Reads(probe, magnitude)) return trim(probe);
        digits = Limits::digits10 + 1;
    }
    for (; digits < Limits::max_digits10; ++digits) {
        auto d = at(digits);
        if (Reads(d, magnitude)) return trim(d);
        // Just above a power of two values are twice as far apart as below it: the nearest decimal
        // can miss on the near side while the next one up still reads back.
        std::size_t i = d.digits.size();
        while (i > 0 && d.digits[i - 1] == '9') d.digits[--i] = '0';
        if (i > 0) ++d.digits[i - 1];
        else {
            d.digits.insert(d.digits.begin(), '1');
            d.digits.pop_back();
            ++d.exponent;
        }
        if (Reads(d, magnitude)) return trim(d);
    }
    return trim(at(Limits::max_digits10));
}

inline std::to_chars_result Write(char* first, char* last, const std::string& text) noexcept {
    if (static_cast<std::size_t>(last - first) < text.size()) return {last, std::errc::value_too_large};
    std::memcpy(first, text.data(), text.size());
    return {first + text.size(), std::errc{}};
}
template <Binary T> std::string Special(T value) {
    return std::string(std::signbit(value) ? "-" : "") + (std::isnan(value) ? "nan" : "inf");
}
} // namespace detail

template <Binary T>
std::from_chars_result FromChars(const char* first, const char* last, T& value,
                                 std::chars_format format = std::chars_format::general) {
    using namespace detail;
    const std::from_chars_result invalid{first, std::errc::invalid_argument};
    const char* p = first;
    const bool negative = p != last && *p == '-';
    if (negative) ++p;
    if (Word(p, last, "inf")) {
        value = negative ? -std::numeric_limits<T>::infinity() : std::numeric_limits<T>::infinity();
        return {p + (Word(p, last, "infinity") ? 8 : 3), std::errc{}};
    }
    if (Word(p, last, "nan")) {
        value = negative ? -std::numeric_limits<T>::quiet_NaN() : std::numeric_limits<T>::quiet_NaN();
        p += 3;
        if (p != last && *p == '(') {
            const char* q = p + 1;
            while (q != last && (Digit(*q) || (Lower(*q) >= 'a' && Lower(*q) <= 'z') || *q == '_')) ++q;
            if (q != last && *q == ')') p = q + 1;
        }
        return {p, std::errc{}};
    }
    const bool hex = format == std::chars_format::hex;
    const char* const start = p;
    bool any = false, significant = false;
    const auto digits = [&] {
        for (; p != last && (hex ? HexDigit(*p) : Digit(*p)); ++p) any = true, significant |= *p != '0';
    };
    digits();
    if (p != last && *p == '.') {
        const char* const point = p++;
        const bool whole = any;
        digits();
        if (!any && !whole) p = point;
    }
    if (!any) return invalid;
    bool exponent = false;
    if (p != last && Lower(*p) == (hex ? 'p' : 'e') && (hex || Has(format, std::chars_format::scientific))) {
        const char* q = p + 1;
        if (q != last && (*q == '-' || *q == '+')) ++q;
        if (q != last && Digit(*q)) {
            while (q != last && Digit(*q)) ++q;
            p = q;
            exponent = true;
        }
    }
    if (!hex && !exponent && !Has(format, std::chars_format::fixed)) return invalid;

    char fixed[256];
    std::string longer;
    const std::size_t prefix = hex ? 2 : 0, size = static_cast<std::size_t>(p - start);
    char* text = fixed;
    if (size + prefix >= sizeof fixed) {
        longer.resize(size + prefix);
        text = longer.data();
    } else fixed[size + prefix] = '\0';
    if (hex) std::memcpy(text, "0x", 2);
    std::memcpy(text + prefix, start, size);
    const T magnitude = Parse<T>(text);
    if (std::isinf(magnitude) || (magnitude == 0 && significant)) return {p, std::errc::result_out_of_range};
    value = negative ? -magnitude : magnitude;
    return {p, std::errc{}};
}

// Shortest text that reads back as the same value: the shorter of fixed and scientific notation.
template <Binary T> std::to_chars_result ToChars(char* first, char* last, T value) {
    using namespace detail;
    if (!std::isfinite(value)) return Write(first, last, Special(value));
    const auto d = Shortest(std::fabs(value));
    const int size = static_cast<int>(d.digits.size());
    const std::string sign = std::signbit(value) ? "-" : "";
    std::string scientific = sign + d.digits.substr(0, 1);
    if (size > 1) scientific += "." + d.digits.substr(1);
    scientific += Exponent(d.exponent);
    // Decided before writing the fixed form, which may need hundreds of digits.
    const int fixedSize = d.exponent < 0 ? 1 - d.exponent + size : std::max(d.exponent + 1, size + (size > d.exponent + 1));
    if (static_cast<std::size_t>(fixedSize) + sign.size() > scientific.size()) return Write(first, last, scientific);
    std::string fixed = sign;
    if (d.exponent < 0) fixed += "0." + std::string(static_cast<std::size_t>(-d.exponent - 1), '0') + d.digits;
    else if (size > d.exponent + 1)
        fixed += d.digits.substr(0, static_cast<std::size_t>(d.exponent + 1)) + "." + d.digits.substr(static_cast<std::size_t>(d.exponent + 1));
    else fixed = Print("%.*f", 0, static_cast<double>(value)); // a whole number: all of its digits are exact
    return Write(first, last, fixed);
}

template <Binary T>
std::to_chars_result ToChars(char* first, char* last, T value, std::chars_format format, int precision) {
    using namespace detail;
    if (!std::isfinite(value)) return Write(first, last, Special(value));
    if (format == std::chars_format::hex) return {last, std::errc::value_too_large};
    if (precision < 0) precision = 6;
    const char* spelling = format == std::chars_format::scientific ? "%.*e" : format == std::chars_format::fixed ? "%.*f" : "%.*g";
    return Write(first, last, Print(spelling, precision, static_cast<double>(value)));
}

template <Binary T> std::to_chars_result ToChars(char* first, char* last, T value, std::chars_format format) {
    using namespace detail;
    if (!std::isfinite(value)) return Write(first, last, Special(value));
    if (format == std::chars_format::hex) return {last, std::errc::value_too_large};
    const auto d = Shortest(std::fabs(value));
    const int size = static_cast<int>(d.digits.size());
    const bool scientific = format == std::chars_format::scientific ||
                            (format == std::chars_format::general && (d.exponent < -4 || d.exponent >= 6));
    if (scientific) {
        std::string text = std::string(std::signbit(value) ? "-" : "") + d.digits.substr(0, 1);
        if (size > 1) text += "." + d.digits.substr(1);
        return Write(first, last, text + Exponent(d.exponent));
    }
    std::string text = std::signbit(value) ? "-" : "";
    if (d.exponent < 0) text += "0." + std::string(static_cast<std::size_t>(-d.exponent - 1), '0') + d.digits;
    else if (size > d.exponent + 1)
        text += d.digits.substr(0, static_cast<std::size_t>(d.exponent + 1)) + "." + d.digits.substr(static_cast<std::size_t>(d.exponent + 1));
    else text = Print("%.*f", 0, static_cast<double>(value));
    return Write(first, last, text);
}
} // namespace portable

template <Binary T>
std::from_chars_result FromChars(const char* first, const char* last, T& value,
                                 std::chars_format format = std::chars_format::general) {
#if defined(__cpp_lib_to_chars) && !defined(ARKEN_NUMBER_TEXT_PORTABLE_ONLY)
    return std::from_chars(first, last, value, format);
#else
    return portable::FromChars(first, last, value, format);
#endif
}
template <Binary T, class... Style>
std::to_chars_result ToChars(char* first, char* last, T value, Style... style) {
#if !defined(ARKEN_NUMBER_TEXT_PORTABLE_ONLY) &&                                                                        \
    (defined(__cpp_lib_to_chars) || (defined(_LIBCPP_VERSION) && !defined(__APPLE__)) ||                                \
     (defined(__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__) && __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ >= 130300))
    return std::to_chars(first, last, value, style...);
#else
    return portable::ToChars(first, last, value, style...);
#endif
}
template <std::integral T> std::from_chars_result FromChars(const char* first, const char* last, T& value, int base = 10) {
    return std::from_chars(first, last, value, base);
}
template <std::integral T> std::to_chars_result ToChars(char* first, char* last, T value, int base = 10) {
    return std::to_chars(first, last, value, base);
}
} // namespace arken::number_text
