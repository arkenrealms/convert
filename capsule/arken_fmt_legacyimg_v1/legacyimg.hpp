#pragma once
#include "arken_format_contract_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"

// Legacy raster formats over the canonical image model (straight-alpha RGBA8, top-left):
// X BitMap, X PixMap, SGI, Sun raster, WBMP and farbfeld. Memory-only, bounded and
// deterministic; no third-party code. NOTES.md states the exact profile of each format.
namespace arken::fmt::legacyimg {
inline constexpr std::string_view revision = "arken-fmt-legacyimg-v1-r1";

enum class Format : std::uint32_t { xbm, xpm, sgi, ras, wbmp, farbfeld };
enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, invalid_header, invalid_dimensions, limit_exceeded,
    unsupported_variant, invalid_run, invalid_data, unknown_color, invalid_image, color_limit,
    alpha_unrepresentable, not_bilevel, output_limit, allocation_failed
};
inline constexpr std::uint32_t maximumXpmColors = 65536; // palette entries the XPM writer emits, None included
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumPixels = 8ull * 1024 * 1024;
    std::uint32_t maximumDimension = 8192;
    std::uint64_t maximumPaletteEntries = 1'000'000; // XPM colour lines read
};
// Sun raster 32-bit pixels carry a pad byte that some writers (ImageMagick) use as alpha.
enum class RasAlpha : std::uint32_t { automatic, ignore, use }; // automatic: alpha unless every pad byte is zero
struct DecodeOptions { RasAlpha rasAlpha = RasAlpha::automatic; };
struct EncodeOptions {
    bool sgiRle = true;
    // XBM and WBMP: composite on white and threshold luminance instead of rejecting a source
    // that is not purely opaque black and white.
    bool bilevelThreshold = false;
};
using Report = arken::file_conversion::v1::registry::Report;
struct DecodeResult {
    Error error = Error::none;
    std::string_view message; // static text naming the reason
    arken::image::v1::Image image;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeResult {
    Error error = Error::none;
    std::string_view message;
    std::vector<std::byte> bytes;
    Report report;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(Format, std::span<const std::byte>, const Limits& = {}, const DecodeOptions& = {}) noexcept;
[[nodiscard]] EncodeResult Encode(Format, const arken::image::v1::Image&, const Limits& = {}, const EncodeOptions& = {}) noexcept;
// Plausibility of the leading bytes; for the text formats and WBMP this examines the header.
[[nodiscard]] bool Sniff(Format, std::span<const std::byte>) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
} // namespace arken::fmt::legacyimg

// Registers xbm, xpm, sgi, ras, wbmp and farbfeld with the converter's registry.
void arken_fmt_legacyimg_register(arken::file_conversion::v1::registry::Registry&);
