#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"

// Quite OK Image format (.qoi), https://qoiformat.org/qoi-specification.pdf: a 14-byte header,
// a stream of one- to five-byte chunks and an 8-byte end marker. Memory-only, bounded.
namespace arken::fmt::qoi {
inline constexpr std::string_view revision = "arken-fmt-qoi-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, invalid_dimensions, invalid_channels, invalid_colorspace,
    dimension_limit, pixel_limit, run_overflow, invalid_end_marker, trailing_data, invalid_image,
    output_limit, allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumPixels = 128ull * 1024 * 1024; // the reference codec stops at 400 million
    std::uint32_t maximumDimension = 262144;
};
enum class Colorspace : std::uint8_t { srgb = 0, linear = 1 };
struct DecodeResult {
    Error error = Error::none;
    arken::image::v1::Image image;
    std::uint8_t channels = 0; // as declared by the header, 3 or 4
    Colorspace colorspace = Colorspace::srgb;
    // Pixels of a 3-channel file whose chunks set an alpha below 255. The header wins: they are
    // opaque in the image, exactly as in the reference decoder.
    std::uint64_t ignoredAlphaPixels = 0;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    std::uint8_t channels = 0;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// Every chunk type. Sample values are returned as stored; linear files are not converted.
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const Limits& = {}) noexcept;
// 3 channels when every pixel is opaque, else 4; colorspace 0 (sRGB). Byte-identical to the
// reference encoder given the same pixels and channel count.
[[nodiscard]] EncodeResult Encode(const arken::image::v1::Image&, const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::qoi

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_qoi_register(arken::file_conversion::v1::registry::Registry&);
