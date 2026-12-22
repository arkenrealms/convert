#include "arken_fmt_radiance_v1/radiance.hpp"

namespace arken::fmt::radiance {
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::wrong_magic: return "wrong_magic";
        case Error::invalid_header: return "invalid_header";
        case Error::header_limit: return "header_limit";
        case Error::unsupported_variant: return "unsupported_variant";
        case Error::invalid_resolution: return "invalid_resolution";
        case Error::dimension_limit: return "dimension_limit";
        case Error::pixel_limit: return "pixel_limit";
        case Error::corrupt_scanline: return "corrupt_scanline";
        case Error::invalid_options: return "invalid_options";
        case Error::invalid_image: return "invalid_image";
        case Error::alpha_requires_background: return "alpha_requires_background";
        case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "Radiance picture converted.";
        case Error::source_limit: return "The Radiance picture is larger than this conversion admits.";
        case Error::truncated: return "The Radiance picture ends before its header or pixels are complete.";
        case Error::wrong_magic: return "The file is not a Radiance picture (no #?RADIANCE or #?RGBE line, Radiance FORMAT line or resolution string).";
        case Error::invalid_header: return "The Radiance header holds a NUL byte or contradictory FORMAT lines.";
        case Error::header_limit: return "The Radiance header is longer than this conversion admits.";
        case Error::unsupported_variant: return "Only 32-bit_rle_rgbe and 32-bit_rle_xyze Radiance pictures are supported.";
        case Error::invalid_resolution: return "The Radiance resolution string is malformed.";
        case Error::dimension_limit: return "The Radiance picture is wider or taller than this conversion admits.";
        case Error::pixel_limit: return "The Radiance picture has more pixels than this conversion admits.";
        case Error::corrupt_scanline: return "A run-length encoded scanline does not match the picture width.";
        case Error::invalid_options: return "exposure_stops must be a decimal number from -32 to 32.";
        case Error::invalid_image: return "The image pixels are inconsistent with its dimensions.";
        case Error::alpha_requires_background: return "Radiance pictures have no transparency; set the background option (#rrggbb) to flatten the image.";
        case Error::output_limit: return "The Radiance output is larger than this conversion admits.";
        case Error::allocation_failed: return "The Radiance conversion ran out of memory.";
    }
    return "Radiance conversion failed.";
}
} // namespace arken::fmt::radiance
