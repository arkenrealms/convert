#pragma once
#include "arken_format_contract_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"
#include <string>

// The Netpbm family: PBM (P1, P4), PGM (P2, P5), PPM (P3, P6), PAM (P7) and PFM (Pf, PF).
// No third-party code. Memory-only, bounded, deterministic. See NOTES.md for the profile.
namespace arken::fmt::pnm {
inline constexpr std::string_view revision = "arken-fmt-pnm-v1-r1";

enum class Format : std::uint32_t { pbm, pgm, ppm, pnm, pam, pfm };
// How PFM's floating-point samples relate to the model's 8-bit samples: srgb means the floats are
// linear light and the 8-bit samples are sRGB-encoded; linear means sample = float * 255.
enum class Transfer : std::uint32_t { srgb, linear };

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, magic_is_pam, magic_is_pfm, magic_is_pnm,
    xv_thumbnail, pfm_variant, invalid_header, header_limit, invalid_dimensions, dimension_limit,
    pixel_limit, invalid_maxval, invalid_scale, invalid_sample, unsupported_tuple_type,
    unsupported_depth, frame_limit, invalid_image, alpha_unsupported, not_bilevel, not_grayscale,
    ascii_unavailable, output_limit
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumPixels = 64ull * 1024 * 1024;
    std::uint64_t maximumFrames = 1'000'000;
    std::uint32_t maximumDimension = 65535;
    std::uint32_t maximumHeaderBytes = 1024 * 1024; // of each picture, comments included
};
struct Details {
    std::string magic;                  // "P1".."P7", "Pf", "PF"
    std::string tupleType;              // PAM: as declared, or as assumed from DEPTH
    bool tupleTypeAssumed = false;
    std::uint32_t maxval = 0;           // 0 for PFM
    double scale = 0;                   // PFM scale line; its sign gives the byte order
    std::uint64_t frames = 1;           // pictures in the file; the first one is decoded
    std::uint64_t comments = 0;         // comment lines of the first picture
    std::uint64_t trailingBytes = 0;    // after the last picture; white space after a plain one excepted
    bool delimiterInferred = false;     // the header's end was settled by the exact file size
    std::uint64_t clampedSamples = 0;   // PFM: below 0 or above 1 (infinities included)
    std::uint64_t notANumberSamples = 0; // PFM: NaN, read as 0
};
struct DecodeResult {
    Error error = Error::none;
    arken::image::v1::Image image;
    Details details;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeOptions {
    bool ascii = false; // plain P1/P2/P3 instead of P4/P5/P6
    Transfer transfer = Transfer::srgb;
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    std::string magic;
    std::string tupleType; // PAM only
    explicit operator bool() const noexcept { return error == Error::none; }
};
// pbm, pgm, ppm and pnm each read any of P1..P6 (the magic number decides, as in every Netpbm
// reader); pam reads P7 and pfm reads Pf and PF.
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, Format, Transfer = Transfer::srgb,
                                  const Limits& = {}) noexcept;
[[nodiscard]] EncodeResult Encode(const arken::image::v1::Image&, Format, const EncodeOptions& = {},
                                  const Limits& = {}) noexcept;
// True when the bytes begin like exactly this format: pnm itself never matches, so that content
// detection names the specific member of the family.
[[nodiscard]] bool Sniff(std::span<const std::byte>, Format) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::pnm

// Registers pbm, pgm, ppm, pnm, pam and pfm with the converter's registry.
void arken_fmt_pnm_register(arken::file_conversion::v1::registry::Registry&);
