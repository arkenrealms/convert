#include "internal.hpp"
#include <jxl/encode.h>
#include <cstdlib>

namespace arken::fmt::jxl {
namespace detail {
namespace {
constexpr std::size_t header = alignof(std::max_align_t) > 16 ? alignof(std::max_align_t) : 16;
}
void* Budget::Allocate(void* opaque, std::size_t size) noexcept {
    auto& self = *static_cast<Budget*>(opaque);
    if (size > self.maximumLive_ || self.live_ > self.maximumLive_ - size || size > SIZE_MAX - header) {
        if (self.exceeded_ == Error::none) self.exceeded_ = Error::memory_limit;
        return nullptr;
    }
    if (size > self.maximumTotal_ || self.total_ > self.maximumTotal_ - size) {
        if (self.exceeded_ == Error::none) self.exceeded_ = Error::work_limit;
        return nullptr;
    }
    auto* block = static_cast<unsigned char*>(std::malloc(size + header));
    if (!block) {
        if (self.exceeded_ == Error::none) self.exceeded_ = Error::memory_limit;
        return nullptr;
    }
    *reinterpret_cast<std::size_t*>(block) = size;
    self.live_ += size;
    self.total_ += size;
    return block + header;
}
void Budget::Free(void* opaque, void* address) noexcept {
    if (!address) return;
    auto* block = static_cast<unsigned char*>(address) - header;
    static_cast<Budget*>(opaque)->live_ -= *reinterpret_cast<std::size_t*>(block);
    std::free(block);
}
} // namespace detail

float DistanceFromQuality(int quality) noexcept {
    if (quality < 1) quality = 1;
    return quality >= 100 ? 0.0f : JxlEncoderDistanceFromQuality(static_cast<float>(quality));
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::wrong_magic: return "wrong_magic";
        case Error::invalid_container: return "invalid_container";
        case Error::corrupt: return "corrupt";
        case Error::dimension_limit: return "dimension_limit";
        case Error::pixel_limit: return "pixel_limit";
        case Error::frame_limit: return "frame_limit";
        case Error::hdr_unsupported: return "hdr_unsupported";
        case Error::unsupported_color_space: return "unsupported_color_space";
        case Error::color_transform_failed: return "color_transform_failed";
        case Error::memory_limit: return "memory_limit";
        case Error::work_limit: return "work_limit";
        case Error::invalid_image: return "invalid_image";
        case Error::invalid_options: return "invalid_options";
        case Error::output_limit: return "output_limit";
        case Error::encoder_failed: return "encoder_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "JPEG XL image converted.";
        case Error::source_limit: return "The JPEG XL file is larger than this conversion admits.";
        case Error::truncated: return "The JPEG XL file is truncated.";
        case Error::wrong_magic: return "The file is not a JPEG XL image.";
        case Error::invalid_container: return "The JPEG XL container is inconsistent.";
        case Error::corrupt: return "The JPEG XL codestream is corrupt.";
        case Error::dimension_limit: return "The image is wider or taller than this conversion admits.";
        case Error::pixel_limit: return "The image has more pixels than this conversion admits.";
        case Error::frame_limit: return "The animation has more frames than this conversion admits.";
        case Error::hdr_unsupported: return "The image is HDR (PQ or HLG); set tone_map to true to convert it to standard range. HDR described only by an ICC profile is not supported.";
        case Error::unsupported_color_space: return "The image's colour space is not defined well enough to convert to sRGB.";
        case Error::color_transform_failed: return "The image's colour profile cannot be converted to sRGB.";
        case Error::memory_limit: return "Converting the image needs more memory than this conversion admits.";
        case Error::work_limit: return "Decoding the image needs more work than this conversion admits.";
        case Error::invalid_image: return "The image is empty or inconsistent with its declared size.";
        case Error::invalid_options: return "The JPEG XL options are out of range.";
        case Error::output_limit: return "The JPEG XL output is larger than this conversion admits.";
        case Error::encoder_failed: return "The image could not be encoded as JPEG XL.";
    }
    return "JPEG XL conversion failed.";
}
} // namespace arken::fmt::jxl
