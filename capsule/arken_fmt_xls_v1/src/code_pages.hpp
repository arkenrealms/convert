#pragma once
#include <cstdint>

namespace arken::fmt::xls::detail {
// Unicode values of bytes 0x80..0xFF, or nullptr for a code page this capsule does not carry
// (all double-byte ones). Bytes below 0x80 are ASCII in every code page.
[[nodiscard]] const std::uint16_t* HighHalf(unsigned codePage) noexcept;
}
