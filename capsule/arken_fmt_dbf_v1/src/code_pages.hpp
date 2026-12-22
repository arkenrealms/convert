#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace arken::fmt::dbf::detail {
struct CodePage {
    std::string_view name;
    std::uint8_t driver; // language driver id written for this page; 0 when none is assigned
    std::array<std::uint16_t, 128> upper;
};
[[nodiscard]] std::span<const CodePage> CodePages() noexcept;
[[nodiscard]] const CodePage* FindCodePage(std::string_view name) noexcept;
// "" for an unknown id. "utf-8" and the pages without a table (cp932, cp936, cp949, cp950,
// cp895, cp620) are named but are not returned by FindCodePage.
[[nodiscard]] std::string_view DriverCodePage(std::uint8_t id) noexcept;

// One strict UTF-8 sequence at `at`. length 0: malformed; `cut` when the bytes end inside an
// otherwise valid sequence.
struct Utf8Step {
    std::uint32_t scalar = 0;
    std::uint32_t length = 0;
    bool cut = false;
};
template <class Range> [[nodiscard]] Utf8Step ReadUtf8(const Range& text, std::size_t at) noexcept {
    const auto byte = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<std::uint8_t>(text[i])); };
    const std::uint32_t first = byte(at);
    if (first < 0x80) return {first, 1, false};
    const std::uint32_t length = first >= 0xc2 && first <= 0xdf ? 2 : first >= 0xe0 && first <= 0xef ? 3
        : first >= 0xf0 && first <= 0xf4 ? 4 : 0;
    if (length == 0) return {};
    std::uint32_t scalar = first & (0x7fu >> length);
    for (std::uint32_t i = 1; i < length; ++i) {
        if (at + i >= text.size()) return {0, 0, true};
        const std::uint32_t next = byte(at + i);
        std::uint32_t low = 0x80, high = 0xbf;
        if (i == 1) {
            if (first == 0xe0) low = 0xa0;
            if (first == 0xed) high = 0x9f;
            if (first == 0xf0) low = 0x90;
            if (first == 0xf4) high = 0x8f;
        }
        if (next < low || next > high) return {};
        scalar = (scalar << 6) | (next & 0x3f);
    }
    return {scalar, length, false};
}
inline void AppendUtf8(std::string& out, std::uint32_t c) {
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
}
// Shared by the reader and the writer: a calendar date in years 1..9999.
[[nodiscard]] constexpr bool ValidDate(std::uint32_t year, std::uint32_t month, std::uint32_t day) noexcept {
    if (year < 1 || year > 9999 || month < 1 || month > 12 || day < 1) return false;
    constexpr std::uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return day <= days[month - 1] + (month == 2 && leap ? 1u : 0u);
}
} // namespace arken::fmt::dbf::detail
