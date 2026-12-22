#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace arken::fmt::json::detail {
// Length of the well-formed UTF-8 sequence (RFC 3629: no overlongs, no surrogates, at most
// U+10FFFF) that starts at text[at], or 0. at must be below text.size().
[[nodiscard]] inline std::size_t SequenceLength(std::string_view text, std::size_t at) noexcept {
    const auto unit = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const auto continuation = [&](std::size_t i) { return i < text.size() && (unit(i) & 0xc0u) == 0x80u; };
    const unsigned lead = unit(at);
    if (lead < 0x80) return 1;
    if (lead < 0xc2) return 0;
    if (lead < 0xe0) return continuation(at + 1) ? 2 : 0;
    if (lead < 0xf0) {
        if (!continuation(at + 1) || !continuation(at + 2)) return 0;
        const unsigned second = unit(at + 1);
        if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second >= 0xa0)) return 0;
        return 3;
    }
    if (lead > 0xf4 || !continuation(at + 1) || !continuation(at + 2) || !continuation(at + 3)) return 0;
    const unsigned second = unit(at + 1);
    if ((lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second >= 0x90)) return 0;
    return 4;
}
// Decodes a sequence already accepted by SequenceLength.
[[nodiscard]] inline std::uint32_t CodePoint(std::string_view text, std::size_t at, std::size_t length) noexcept {
    const auto unit = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(text[at + i])); };
    switch (length) {
        case 1: return unit(0);
        case 2: return ((unit(0) & 0x1fu) << 6) | (unit(1) & 0x3fu);
        case 3: return ((unit(0) & 0x0fu) << 12) | ((unit(1) & 0x3fu) << 6) | (unit(2) & 0x3fu);
        default: return ((unit(0) & 0x07u) << 18) | ((unit(1) & 0x3fu) << 12) | ((unit(2) & 0x3fu) << 6) | (unit(3) & 0x3fu);
    }
}
// text.size() when the whole text is well formed, otherwise the offset of the first bad sequence.
[[nodiscard]] inline std::size_t ValidPrefix(std::string_view text) noexcept {
    std::size_t at = 0;
    while (at < text.size()) {
        const auto length = SequenceLength(text, at);
        if (!length) return at;
        at += length;
    }
    return at;
}
template <class String> void AppendUtf8(String& out, std::uint32_t c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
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
} // namespace arken::fmt::json::detail
