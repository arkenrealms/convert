// number_text::portable against known texts everywhere and against the standard library where it is
// complete, over random bit patterns, powers of two and ten, subnormals and malformed text.
#include "arken_file_conversion_v1/number_text.hpp"

#include <bit>
#include <clocale>
#include <cstdint>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

namespace nt = arken::number_text;
namespace {
unsigned long long checks = 0;
void Require(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
template <class T> using Bits = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;
template <class T, class... Style> std::string Text(T value, Style... style) {
    char buffer[1200];
    const auto r = nt::portable::ToChars(buffer, buffer + sizeof buffer, value, style...);
    return r.ec == std::errc{} ? std::string(buffer, r.ptr) : "error";
}
template <class T> void Same(std::string_view text, std::chars_format format) {
#if defined(__cpp_lib_to_chars)
    T a = 42, b = 42;
    const auto x = nt::portable::FromChars(text.data(), text.data() + text.size(), a, format);
    const auto y = std::from_chars(text.data(), text.data() + text.size(), b, format);
    Require(x.ec == y.ec && x.ptr == y.ptr && std::bit_cast<Bits<T>>(a) == std::bit_cast<Bits<T>>(b), "from_chars differs: " + std::string(text));
#else
    (void)text, (void)format;
#endif
}
template <class T, class... Style> void Same(T value, Style... style) {
#if defined(__cpp_lib_to_chars)
    char buffer[1200];
    const auto r = std::to_chars(buffer, buffer + sizeof buffer, value, style...);
    const auto mine = Text(value, style...);
    Require(mine == std::string(buffer, r.ptr), "to_chars differs: " + mine + " and " + std::string(buffer, r.ptr));
#else
    (void)value, ((void)style, ...);
#endif
}
constexpr std::chars_format formats[] = {std::chars_format::general, std::chars_format::fixed, std::chars_format::scientific};

template <class T> void Value(T value) {
    const auto text = Text(value);
    T back = 0;
    const auto r = nt::portable::FromChars(text.data(), text.data() + text.size(), back);
    Require(std::isnan(value) ? std::isnan(back) : r.ec == std::errc{} && r.ptr == text.data() + text.size() && std::bit_cast<Bits<T>>(back) == std::bit_cast<Bits<T>>(value),
        "no round trip: " + text);
    Same(value);
    const int precision = static_cast<int>(std::bit_cast<Bits<T>>(value) % 25);
    for (const auto format : formats) {
        Same(value, format);
        Same(value, format, precision);
        Same<T>(text, format);
    }
    Same<T>(Text(value, std::chars_format::scientific, precision), std::chars_format::general);
}
template <class T> void All(std::mt19937_64& random) {
    for (int i = 0; i < 40000; ++i) Value(std::bit_cast<T>(static_cast<Bits<T>>(random())));
    for (int i = 0; i < 4000; ++i) {
        Value(std::bit_cast<T>(static_cast<Bits<T>>(random() >> (random() % 64)))); // subnormals and small patterns
        Value(static_cast<T>(static_cast<std::int64_t>(random()) >> (random() % 64))); // whole numbers
        Value(static_cast<T>(static_cast<double>(static_cast<std::int64_t>(random() % 2000000) - 1000000) / 1000));
    }
    for (int e = std::numeric_limits<T>::min_exponent - std::numeric_limits<T>::digits; e < std::numeric_limits<T>::max_exponent; ++e) {
        const T power = std::ldexp(T(1), e);
        for (const T v : {power, std::nextafter(power, T(0)), std::nextafter(power, std::numeric_limits<T>::infinity())}) Value(v), Value(-v);
    }
    for (int e = -330; e <= 310; ++e) {
        const auto text = "1e" + std::to_string(e);
        Same<T>(text, std::chars_format::general);
        T v = 0;
        if (nt::portable::FromChars(text.data(), text.data() + text.size(), v).ec == std::errc{}) Value(v);
    }
    for (const T v : {T(0), -T(0), std::numeric_limits<T>::infinity(), -std::numeric_limits<T>::infinity(), std::numeric_limits<T>::quiet_NaN(),
                      std::numeric_limits<T>::max(), std::numeric_limits<T>::denorm_min()}) Value(v);
    // Grammar: random short strings over the relevant alphabet, in every format.
    constexpr std::string_view alphabet = "0019.eE+-pfa xinfty()";
    for (int i = 0; i < 60000; ++i) {
        std::string text;
        for (std::size_t n = random() % 9; n > 0; --n) text.push_back(alphabet[random() % alphabet.size()]);
        for (const auto format : formats) Same<T>(text, format);
        if (text.find_first_not_of("0123456789.eE+-pPfa") == std::string::npos) Same<T>(text, std::chars_format::hex);
    }
    for (const std::string_view text : {"", "-", ".", "-.", ".e1", "1e", "1e+", "1.e2", ".5", "5.", "+1", " 1", "0x10", "1e99999999999999999999", "0e99999999999999999999",
             "1e-99999999999999999999", "inf", "-INF", "infinit", "Infinity", "nan", "NaN(12_a)", "nan(", "nan(-)", "-nan", "2.4703282292062327e-324", "2.4703282292062328e-324",
             "1.7976931348623158e308", "1.7976931348623159e308", "9007199254740993", "9007199254740992.99999999999999999999999"})
        for (const auto format : formats) Same<T>(text, format);
    std::string half = "9007199254740993" + std::string(1500, '0');
    Same<T>("0." + half, std::chars_format::general);
    Same<T>("0." + half + "1", std::chars_format::general);
    for (int i = 0; i < 4000; ++i) {
        std::string text;
        for (std::size_t n = 1 + random() % 40; n > 0; --n) text.push_back("0123456789abcdefABCDEF"[random() % 22]);
        if (random() % 2) text.insert(random() % text.size(), ".");
        if (random() % 2) text += "p" + std::to_string(static_cast<int>(random() % 2400) - 1200);
        Same<T>(text, std::chars_format::hex);
    }
}
void Known() {
    const std::pair<double, const char*> texts[] = {{0.0, "0"}, {-0.0, "-0"}, {0.1, "0.1"}, {0.001, "0.001"}, {0.0001, "1e-04"}, {0.00012, "0.00012"}, {10000, "10000"}, {100000, "1e+05"},
        {123456, "123456"}, {1e22, "1e+22"}, {5e-324, "5e-324"}, {1.7976931348623157e308, "1.7976931348623157e+308"}, {0.3, "0.3"}, {0.1 + 0.2, "0.30000000000000004"},
        {123456789012345683968.0, "123456789012345683968"}, {9007199254740993.0, "9007199254740992"}, {9.5367431640625e-07, "9.5367431640625e-07"}, {-1234.5, "-1234.5"},
        {9.007199254740992e15, "9007199254740992"}, {std::ldexp(1.0, -1022), "2.2250738585072014e-308"}};
    for (const auto& [value, text] : texts) Require(Text(value) == text, std::string("shortest text of ") + text + " is " + Text(value));
    Require(Text(0.1f) == "0.1" && Text(16777216.0f) == "16777216" && Text(3.4028235e38f) == "3.4028235e+38", "binary32 texts");
    Require(Text(1234.5678, std::chars_format::general, 6) == "1234.57" && Text(1234.5678, std::chars_format::fixed, 2) == "1234.57" &&
            Text(1234.5678, std::chars_format::scientific, 3) == "1.235e+03", "precision texts");
    char small[3];
    int whole = 0;
    Require(nt::ToChars(small, small + 3, 214).ptr == small + 3 && nt::FromChars(small, small + 3, whole).ec == std::errc{} && whole == 214, "integers");
    Require(nt::portable::ToChars(small, small + 3, 0.25).ec == std::errc::value_too_large, "short buffer accepted");
    const auto parse = [](std::string_view text, std::chars_format format = std::chars_format::general) {
        double v = 42;
        const auto r = nt::portable::FromChars(text.data(), text.data() + text.size(), v, format);
        return std::tuple(v, static_cast<std::size_t>(r.ptr - text.data()), r.ec);
    };
    Require(parse("1.5e3x") == std::tuple(1500.0, std::size_t(5), std::errc{}), "decimal prefix");
    Require(parse("1e400") == std::tuple(42.0, std::size_t(5), std::errc::result_out_of_range), "overflow");
    Require(parse("1e-400") == std::tuple(42.0, std::size_t(6), std::errc::result_out_of_range), "underflow");
    Require(parse("5e-324") == std::tuple(5e-324, std::size_t(6), std::errc{}), "subnormal");
    Require(parse("+1") == std::tuple(42.0, std::size_t(0), std::errc::invalid_argument), "leading plus");
    Require(parse("1.8p1", std::chars_format::hex) == std::tuple(3.0, std::size_t(5), std::errc{}), "hexadecimal");
}
} // namespace
int main() try {
    std::mt19937_64 random(20260101);
    const auto all = [&] { Known(); All<double>(random); All<float>(random); };
    all();
    // A process locale with a decimal comma, where the system has one, changes nothing.
    for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "ps_AF.UTF-8"})
        if (std::setlocale(LC_ALL, name)) { all(); std::cout << "checked in locale " << name << '\n'; break; }
    std::cout << "Number text checks passed: " << checks << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << "number text: " << e.what() << '\n';
    return 1;
}
