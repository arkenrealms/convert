#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"

// GIF89a writer: one still frame from a straight-alpha RGBA8 image. Memory-only, bounded,
// deterministic. Reading GIF belongs to arken_image_codecs_v1; animation is owned elsewhere.
namespace arken::fmt::gifw {
inline constexpr std::string_view revision = "arken-fmt-gifw-v1-r1";

enum class Error : std::uint32_t {
    none, invalid_image, unsupported_content, dimension_limit, pixel_limit, output_limit,
    invalid_options, allocation_failed
};
struct Limits {
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumPixels = 128ull * 1024 * 1024; // 512 MiB of RGBA8
};
struct Options {
    // Palette entries, 2..256, including the transparent index when one is needed.
    std::uint32_t colors = 256;
    // 0..255: pixels with alpha below this become transparent, all others opaque.
    std::uint32_t alphaThreshold = 128;
    // Serpentine Floyd-Steinberg error diffusion; only acts when the image is quantised.
    bool dither = false;
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    std::uint32_t colorsBefore = 0;  // distinct RGB values among the opaque pixels
    std::uint32_t colorsAfter = 0;   // opaque palette entries used by the output
    bool quantized = false, dithered = false, transparent = false;
    std::uint64_t alphaThresholded = 0;       // pixels whose alpha changed (became 0 or 255)
    std::uint64_t transparentPixels = 0;      // pixels written as the transparent index
    std::uint64_t transparentRgbDropped = 0;  // of those, pixels with a non-black hidden colour
    [[nodiscard]] bool lossy() const noexcept { return quantized || alphaThresholded != 0; }
    explicit operator bool() const noexcept { return error == Error::none; }
};
// Exact when the opaque colours (plus one transparent index if any pixel needs it) fit in
// Options::colors; otherwise median cut. Dimensions 1..65535.
[[nodiscard]] EncodeResult Encode(const arken::image::v1::Image&, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::gifw

// Adds the image encoder for the built-in format id "gif" and samples. The format itself is
// registered by its owner, so this never calls addFormat.
void arken_fmt_gifw_register(arken::file_conversion::v1::registry::Registry&);
