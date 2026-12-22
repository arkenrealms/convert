#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"
#include <optional>
#include <string_view>

// Image processing over the canonical straight-alpha RGBA8 image model. Memory-only, bounded,
// deterministic (IEEE double arithmetic in a fixed order, no libm). Steps always run in this
// order, whatever order the options were given in:
//   rotate -> flip -> resize -> flatten onto the background -> grayscale
// so width and height describe the finished picture.
namespace arken::fmt::imagefx {
inline constexpr std::string_view revision = "arken-fmt-imagefx-v1-r1";
inline constexpr std::uint32_t maximumTargetDimension = 16384;

enum class Fit : std::uint32_t { contain, cover, stretch };
enum class ResizeFilter : std::uint32_t { lanczos3, bilinear, nearest, box };
enum class Flip : std::uint32_t { none, horizontal, vertical }; // horizontal mirrors left and right
enum class Error : std::uint32_t {
    none, invalid_image, invalid_settings, dimension_limit, source_dimension_limit, pixel_limit, allocation_failed
};
struct Settings {
    std::uint32_t width = 0, height = 0; // 0: derived from the aspect ratio (both 0: no resize)
    Fit fit = Fit::contain;              // matters only when both are given
    ResizeFilter filter = ResizeFilter::lanczos3;
    std::uint32_t rotate = 0;            // clockwise: 0, 90, 180 or 270
    Flip flip = Flip::none;
    std::optional<std::uint32_t> background; // 0xRRGGBB
    bool grayscale = false;
};
struct Limits {
    std::uint64_t maximumPixels = 128ull * 1024 * 1024; // of the output
    std::uint32_t maximumDimension = maximumTargetDimension;         // of a resized output
    std::uint32_t maximumSourceDimension = 262144;                   // of a picture to be resized
};
// Which size a picture becomes, and how much of it a cover crop removes.
struct Plan {
    Error error = Error::none;
    std::uint32_t width = 0, height = 0;
    // Source columns/rows outside the cover crop window, both sides together, rounded up.
    std::uint32_t croppedColumns = 0, croppedRows = 0;
};
struct Result {
    Error error = Error::none;
    arken::image::v1::Image image;
    std::uint32_t fromWidth = 0, fromHeight = 0; // after rotation, before resizing
    std::uint32_t croppedColumns = 0, croppedRows = 0;
    bool resampled = false;      // false when the picture already had the requested size
    bool alphaFlattened = false; // some pixel was not opaque before flattening
    bool colourRemoved = false;  // grayscale changed some pixel
    bool offsetDropped = false;  // a sprite offset did not survive a geometry change
    explicit operator bool() const noexcept { return error == Error::none; }
    [[nodiscard]] bool lossy() const noexcept { return resampled || alphaFlattened || colourRemoved; }
};
// The size computation alone; checks every limit without allocating.
[[nodiscard]] Plan PlanResize(std::uint32_t sourceWidth, std::uint32_t sourceHeight, const Settings&, const Limits& = {}) noexcept;
[[nodiscard]] Result Process(const arken::image::v1::Image&, const Settings&, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::imagefx

// Registers one image filter and no format.
void arken_fmt_imagefx_register(arken::file_conversion::v1::registry::Registry&);
