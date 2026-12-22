#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Radiance pictures (.hdr, .pic): a text header, a resolution string and scanlines of shared
// exponent pixels (three 8-bit mantissas and one exponent), flat or run-length encoded.
// The model is 8-bit sRGB, so decoding renders: linear light is exposed, tone mapped and passed
// through the sRGB transfer function. Memory-only, bounded, deterministic.
namespace arken::fmt::radiance {
inline constexpr std::string_view revision = "arken-fmt-radiance-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, invalid_header, header_limit, unsupported_variant,
    invalid_resolution, dimension_limit, pixel_limit, corrupt_scanline, invalid_options,
    invalid_image, alpha_requires_background, output_limit, allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumPixels = 64ull * 1024 * 1024;
    std::uint32_t maximumDimension = 65535;
    std::uint32_t maximumHeaderBytes = 1024 * 1024; // up to and including the blank line
};
enum class Tonemap : std::uint32_t { clamp, reinhard };
inline constexpr std::int32_t maximumMilliStops = 32000;
struct DecodeOptions {
    Tonemap tonemap = Tonemap::clamp;
    std::int32_t exposureMilliStops = 0; // thousandths of a stop, -32000..32000
};
// What the header and the pixels held. Nothing here except `xyze` changes the rendering.
struct Details {
    bool signatureMissing = false; // no #?RADIANCE / #?RGBE first line; recognised by FORMAT or resolution
    bool formatAssumed = false;    // no FORMAT line: RGBE, as Radiance itself assumes
    bool xyze = false;
    std::string orientation;       // "-Y +X" is the usual top-left row order
    std::optional<double> exposure, gamma, pixelAspect; // EXPOSURE and PIXASPECT lines multiply
    std::optional<std::array<double, 8>> primaries;
    std::uint64_t otherVariables = 0, comments = 0, malformedLines = 0; // dropped header lines
    std::uint64_t rleScanlines = 0, oldRleScanlines = 0, flatScanlines = 0;
    std::uint64_t trailingBytes = 0;
    std::uint64_t clippedPixels = 0;    // a channel above display white after tone mapping
    std::uint64_t outOfGamutPixels = 0; // a negative linear sRGB channel (XYZE only), set to 0
    double maximumLuminance = 0;        // stored linear luminance, before exposure and tone mapping
};
struct DecodeResult {
    Error error = Error::none;
    arken::image::v1::Image image;
    Details details;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeOptions {
    std::optional<std::array<std::uint8_t, 3>> background; // composites transparency, sRGB values
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    std::uint64_t flattenedPixels = 0;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const DecodeOptions& = {}, const Limits& = {}) noexcept;
// 32-bit_rle_rgbe, -Y +X, run-length scanlines (flat outside 8..32767 pixels wide).
[[nodiscard]] EncodeResult Encode(const arken::image::v1::Image&, const EncodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::radiance

// Registers format "hdr", its decoder, encoder and samples with the converter's registry.
void arken_fmt_radiance_register(arken::file_conversion::v1::registry::Registry&);
