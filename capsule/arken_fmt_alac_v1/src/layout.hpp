#pragma once
#include <array>
#include <cstdint>

// ALAC's one channel order per channel count, as WAVE speaker bits in stream order.
namespace arken::fmt::alac::internal {
inline constexpr std::uint32_t FL = 0x1, FR = 0x2, FC = 0x4, LFE = 0x8, BL = 0x10, BR = 0x20, FLC = 0x40, FRC = 0x80, BC = 0x100, SL = 0x200, SR = 0x400;
struct Layout {
    std::uint32_t tag = 0; // CoreAudio channel layout tag
    std::array<std::uint32_t, 8> speakers{};
};
inline constexpr std::array<Layout, 8> kLayouts = {{
    {(100u << 16) | 1, {FC}},
    {(101u << 16) | 2, {FL, FR}},
    {(113u << 16) | 3, {FC, FL, FR}},
    {(116u << 16) | 4, {FC, FL, FR, BC}},
    {(120u << 16) | 5, {FC, FL, FR, BL, BR}},
    {(124u << 16) | 6, {FC, FL, FR, BL, BR, LFE}},
    {(142u << 16) | 7, {FC, FL, FR, BL, BR, BC, LFE}},
    {(127u << 16) | 8, {FC, FLC, FRC, FL, FR, BL, BR, LFE}}}};
inline constexpr std::uint32_t kDiscreteInOrder = 147u << 16; // | channel count: no speaker positions
[[nodiscard]] constexpr std::uint32_t Mask(const Layout& layout) noexcept {
    std::uint32_t mask = 0;
    for (const auto bit : layout.speakers) mask |= bit;
    return mask;
}
// Position of a speaker among the set bits of a WAVE mask.
[[nodiscard]] constexpr std::uint32_t WaveIndex(std::uint32_t mask, std::uint32_t speaker) noexcept {
    std::uint32_t index = 0;
    for (std::uint32_t bit = 1; bit < speaker; bit <<= 1) index += (mask & bit) ? 1 : 0;
    return index;
}
} // namespace arken::fmt::alac::internal
