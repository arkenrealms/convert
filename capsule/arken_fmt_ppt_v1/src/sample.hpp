#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Minimal writers for the built-in sample and the tests; not part of the public API.
namespace arken::fmt::ppt::sample {
using Data = std::vector<std::byte>;
void Put(Data&, std::uint64_t value, unsigned width);              // little-endian
[[nodiscard]] Data Join(std::initializer_list<Data>);
[[nodiscard]] Data Record(std::uint32_t version, std::uint32_t instance, std::uint32_t type, const Data& body);
[[nodiscard]] Data Words(std::initializer_list<std::uint32_t>);    // 32-bit values
[[nodiscard]] Data Utf16(std::u16string_view);
[[nodiscard]] Data Latin1(std::string_view);
struct Stream {
    std::string name; // ASCII, at most 31 characters
    Data bytes;
};
// Version 3 compound file with these root streams (at most four, each non-empty) and no storages.
[[nodiscard]] Data Compound(const std::vector<Stream>&);
[[nodiscard]] Data CurrentUser(std::uint32_t editOffset, bool encrypted = false);
[[nodiscard]] Data File(); // two slides: title, bulleted body with a nested level, text box, notes
} // namespace arken::fmt::ppt::sample
