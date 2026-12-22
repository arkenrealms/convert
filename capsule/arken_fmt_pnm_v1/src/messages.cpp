#include "arken_fmt_pnm_v1/pnm.hpp"

namespace arken::fmt::pnm {
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::wrong_magic:
        case Error::magic_is_pam:
        case Error::magic_is_pfm:
        case Error::magic_is_pnm: return "wrong_magic";
        case Error::xv_thumbnail:
        case Error::pfm_variant: return "unsupported_variant";
        case Error::invalid_header: return "invalid_header";
        case Error::header_limit: return "header_limit";
        case Error::invalid_dimensions: return "invalid_dimensions";
        case Error::dimension_limit: return "dimension_limit";
        case Error::pixel_limit: return "pixel_limit";
        case Error::invalid_maxval: return "invalid_maxval";
        case Error::invalid_scale: return "invalid_scale";
        case Error::invalid_sample: return "invalid_sample";
        case Error::unsupported_tuple_type: return "unsupported_tuple_type";
        case Error::unsupported_depth: return "unsupported_depth";
        case Error::frame_limit: return "frame_limit";
        case Error::invalid_image: return "invalid_image";
        case Error::alpha_unsupported: return "alpha_unsupported";
        case Error::not_bilevel: return "not_bilevel";
        case Error::not_grayscale: return "not_grayscale";
        case Error::ascii_unavailable: return "invalid_options";
        case Error::output_limit: return "output_limit";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "Netpbm picture converted.";
        case Error::source_limit: return "The Netpbm file is larger than this conversion admits.";
        case Error::truncated: return "The Netpbm file ends before its picture is complete.";
        case Error::wrong_magic: return "The file does not begin with the magic number of this Netpbm format.";
        case Error::magic_is_pam: return "The file is a PAM picture (P7); read it as pam.";
        case Error::magic_is_pfm: return "The file is a PFM picture (Pf or PF); read it as pfm.";
        case Error::magic_is_pnm: return "The file is a PBM, PGM or PPM picture (P1 to P6); read it as pnm.";
        case Error::xv_thumbnail: return "The file is an XV thumbnail (P7 332), not a PAM picture; that format is not supported.";
        case Error::pfm_variant: return "Only Pf and PF pictures are supported, not the PF4 (four-channel) or PH/Ph (half-float) variants.";
        case Error::invalid_header: return "The Netpbm header is malformed.";
        case Error::header_limit: return "The Netpbm header, comments included, is longer than this conversion admits.";
        case Error::invalid_dimensions: return "The picture's width or height is zero.";
        case Error::dimension_limit: return "The picture's width or height is larger than this conversion admits.";
        case Error::pixel_limit: return "The picture has more pixels than this conversion admits.";
        case Error::invalid_maxval: return "The maximum sample value must be from 1 to 65535.";
        case Error::invalid_scale: return "The PFM scale must be a finite decimal number other than zero.";
        case Error::invalid_sample: return "A sample is not a number or is above the declared maximum value.";
        case Error::unsupported_tuple_type: return "Only the PAM tuple types BLACKANDWHITE, GRAYSCALE and RGB and their _ALPHA forms are supported.";
        case Error::unsupported_depth: return "The PAM depth must be from 1 to 4 and match the tuple type.";
        case Error::frame_limit: return "The file holds more pictures than this conversion admits.";
        case Error::invalid_image: return "The image is empty or inconsistent with its dimensions.";
        case Error::alpha_unsupported: return "The image has transparency, which this format cannot hold; write pam, or flatten it with the background option.";
        case Error::not_bilevel: return "PBM holds pure black and white only; write pgm, ppm or pnm instead.";
        case Error::not_grayscale: return "PGM holds gray only and the image has colour; write ppm or pnm, or set the grayscale option.";
        case Error::ascii_unavailable: return "PAM and PFM have no plain ASCII form.";
        case Error::output_limit: return "The Netpbm output is larger than this conversion admits.";
    }
    return "Netpbm conversion failed.";
}
} // namespace arken::fmt::pnm
