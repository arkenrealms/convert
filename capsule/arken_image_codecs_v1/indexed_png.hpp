#pragma once
#include "api.hpp"
namespace arken::image::v1 {
// Replace a static indexed PNG's palette and alpha table in index order.
// Compressed scanlines, pixel indices, profile, and frame dimensions are preserved.
PngEncodeResult RecolorIndexedPng(std::span<const std::byte> png,
                                  std::span<const std::uint8_t> rgba) noexcept;
}
