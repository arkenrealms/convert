#pragma once
#include "arken_fmt_woff2_v1/woff2.hpp"

// Private: bounded sfnt parsing, validation and writing shared by the decoder and encoder.
namespace arken::fmt::woff2::sfnt {
using Bytes = std::span<const std::byte>;
constexpr std::uint32_t Tag(char a, char b, char c, char d) {
    return (std::uint32_t(static_cast<unsigned char>(a)) << 24) | (std::uint32_t(static_cast<unsigned char>(b)) << 16)
         | (std::uint32_t(static_cast<unsigned char>(c)) << 8) | std::uint32_t(static_cast<unsigned char>(d));
}
inline constexpr std::uint32_t glyfTag = Tag('g','l','y','f'), locaTag = Tag('l','o','c','a'), headTag = Tag('h','e','a','d'),
    maxpTag = Tag('m','a','x','p'), hheaTag = Tag('h','h','e','a'), hmtxTag = Tag('h','m','t','x'), cmapTag = Tag('c','m','a','p'),
    dsigTag = Tag('D','S','I','G'), ttcfTag = Tag('t','t','c','f');

inline std::uint32_t Be16(Bytes b, std::size_t p) {
    return (std::uint32_t(std::to_integer<std::uint8_t>(b[p])) << 8) | std::to_integer<std::uint8_t>(b[p + 1]);
}
inline std::uint32_t Be32(Bytes b, std::size_t p) { return (Be16(b, p) << 16) | Be16(b, p + 2); }

struct Table { std::uint32_t tag = 0; Bytes data; };
struct Face {
    std::uint32_t flavor = 0;
    std::vector<Table> tables; // sorted by tag, tags unique
    [[nodiscard]] const Table* find(std::uint32_t tag) const noexcept;
    [[nodiscard]] Table* find(std::uint32_t tag) noexcept;
};
[[nodiscard]] bool SupportedFlavor(std::uint32_t flavor) noexcept; // TrueType, OTTO, 'true'
[[nodiscard]] bool PrintableTag(std::uint32_t tag) noexcept;
// Reads the offset table at `offset` of `file` (table offsets are relative to the file).
[[nodiscard]] Error Parse(Bytes file, std::size_t offset, const Limits&, Face& out);
// Required tables and head/maxp/loca/hmtx consistency of a parsed face.
[[nodiscard]] Error Check(const Face&) noexcept;
[[nodiscard]] std::uint64_t SizeOf(const Face&) noexcept;
// Writes a standalone sfnt: directory and tables in tag order, zero padding, fresh checksums.
[[nodiscard]] std::vector<std::byte> Write(const Face&);
void Put16(std::vector<std::byte>&, std::size_t at, std::uint32_t) noexcept;
void Put32(std::vector<std::byte>&, std::size_t at, std::uint32_t) noexcept;
// Writes a 12-byte offset table header at `at`.
void PutHeader(std::vector<std::byte>&, std::size_t at, std::uint32_t flavor, std::size_t tables) noexcept;
constexpr std::uint64_t Align4(std::uint64_t n) noexcept { return (n + 3) & ~std::uint64_t(3); }
inline constexpr std::uint64_t absoluteMaximum = 1ull << 30;
} // namespace arken::fmt::woff2::sfnt
