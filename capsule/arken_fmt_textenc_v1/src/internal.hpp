#pragma once
#include "arken_fmt_textenc_v1/textenc.hpp"

namespace arken::fmt::textenc::detail {
inline constexpr std::uint16_t undefined = 0xffff;
[[nodiscard]] bool IsSingleByte(Encoding) noexcept;
// 256 characters, `undefined` where a byte has no meaning. Single-byte encodings only.
[[nodiscard]] const std::uint16_t* SingleByteTable(Encoding) noexcept;

// Sequential decoder over one buffer.
class Reader {
public:
    enum class Status : std::uint8_t { character, invalid, end };
    Reader(Bytes source, Encoding encoding, std::size_t position = 0) noexcept;
    // character: `value` holds the scalar value. invalid: the sequence at start() is skipped.
    Status next(char32_t& value) noexcept;
    [[nodiscard]] std::size_t position() const noexcept { return at_; }
    [[nodiscard]] std::size_t start() const noexcept { return start_; }

private:
    enum class Set : std::uint8_t { ascii, roman, katakana, jis0208, jis0212 };
    [[nodiscard]] std::uint8_t byte(std::size_t i) const noexcept { return std::to_integer<std::uint8_t>(source_[i]); }
    Status bad(std::size_t length) noexcept;
    Status take(std::size_t length, char32_t value, char32_t& out) noexcept;
    Status utf8(char32_t&) noexcept;
    Status utf16(char32_t&, bool big) noexcept;
    Status utf32(char32_t&, bool big) noexcept;
    Status doubleByte(char32_t&) noexcept;
    Status iso2022(char32_t&) noexcept;
    Bytes source_;
    std::size_t at_ = 0, start_ = 0;
    const std::uint16_t* table_ = nullptr;
    Encoding encoding_;
    bool ascii_ = false;
    Set set_ = Set::ascii;
};
} // namespace arken::fmt::textenc::detail
