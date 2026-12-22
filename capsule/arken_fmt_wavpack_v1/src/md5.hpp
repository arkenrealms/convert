#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace arken::fmt::wavpack::detail {
// RFC 1321. Used only to check and write WavPack's stored audio signature.
class Md5Hash {
public:
    void update(std::span<const std::uint8_t>) noexcept;
    [[nodiscard]] std::array<std::uint8_t, 16> finish() noexcept;
private:
    void block(const std::uint8_t*) noexcept;
    std::array<std::uint32_t, 4> state_{0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
    std::array<std::uint8_t, 64> pending_{};
    std::uint64_t bytes_ = 0;
};
} // namespace arken::fmt::wavpack::detail
