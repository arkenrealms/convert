#pragma once
#include "api.hpp"
namespace arken::image::v1 {
// Full-frame source replacement: <=240 frames, <=128MiB decoded, <=16MiB
// encoded.
PngEncodeResult EncodeAnimatedPng(std::span<const Image> frames,
                                  std::uint16_t fps) noexcept;
} // namespace arken::image::v1
