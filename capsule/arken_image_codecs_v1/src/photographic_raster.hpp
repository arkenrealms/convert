#pragma once
#include "arken_image_codecs_v1/api.hpp"

namespace arken::image::v1::detail {
// 64M RGBA16 pixels plus PNG filter bytes, including the extra rows of an interlaced image.
inline constexpr std::size_t maximumPhotographicAllocation=512u*1024u*1024u+1024u*1024u;
// PNG, JPEG or GIF (first frame) as RGBA8, and PNG as RGBA16, for RasterProfile::photographic.
// Called only after the shared raster owner has admitted format, metadata and dimensions. The
// caller releases the pixels with std::free. nullptr on failure; errno is ENOMEM when memory ran
// out and EOVERFLOW when the allocation policy refused a request.
[[nodiscard]] std::uint8_t* LoadPhotographic8(std::span<const std::byte>,int& width,int& height);
[[nodiscard]] std::uint16_t* LoadPhotographic16(std::span<const std::byte>,int& width,int& height);
}
