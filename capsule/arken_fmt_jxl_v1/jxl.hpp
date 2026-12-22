#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

// JPEG XL still images (ISO/IEC 18181) over the pinned libjxl: bare codestreams and the
// ISO BMFF container on read, bare codestreams on write. Memory-only, bounded, single-threaded.
namespace arken::fmt::jxl {
inline constexpr std::string_view revision = "arken-fmt-jxl-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, invalid_container, corrupt, dimension_limit, pixel_limit,
    frame_limit, hdr_unsupported, unsupported_color_space, color_transform_failed, memory_limit, work_limit,
    invalid_image, invalid_options, output_limit, encoder_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumPixels = 64ull * 1024 * 1024;  // of the displayed image
    std::uint32_t maximumDimension = 65535;
    std::uint64_t maximumFrames = 100'000;              // animation frames counted
    std::uint64_t maximumWorkBytes = 3ull << 30;        // live codec image memory
    // Codec image memory requested over a whole decode. Every coded frame, shown or not, needs
    // its planes, so this bounds the time a file with many hidden full-size frames can take.
    // The budget is workBaseBytes + workBytesPerPixel * pixels, at most maximumTotalWorkBytes.
    std::uint64_t workBaseBytes = 4ull << 30;
    std::uint64_t workBytesPerPixel = 4096;
    std::uint64_t maximumTotalWorkBytes = 64ull << 30;
};
struct DecodeOptions {
    // PQ and HLG images are refused unless this is set; then libjxl's tone mapping (BT.2408 for
    // PQ, the BT.2100 OOTF for HLG) brings them to a 255 cd/m2 display before conversion to sRGB.
    bool toneMap = false;
};
enum class Colour : std::uint32_t { srgb, enumerated, icc, cmyk }; // the space the samples were stored in
struct DecodeInfo {
    bool container = false, xyb = false, toneMapped = false, floatSamples = false, orientationApplied = false;
    Colour colour = Colour::srgb;
    std::uint32_t bitsPerSample = 8;
    std::uint64_t frames = 1;               // Image::frameCount; only the first is decoded
    std::uint32_t spotChannels = 0;         // rendered into the colour channels
    std::uint32_t extraChannelsDropped = 0; // depth, selection mask, thermal, further alpha channels, ...
    std::uint32_t metadataBoxesDropped = 0; // Exif, XMP, JUMBF, gain map and unknown boxes
    bool jpegReconstructionDropped = false, previewDropped = false;
    std::uint64_t trailingBytes = 0;        // after the end of the codestream
    std::uint64_t clampedSamples = 0;       // floating-point sources only: outside 0..1 or not a number
};
struct DecodeResult {
    Error error = Error::none;
    arken::image::v1::Image image;
    DecodeInfo info;
    explicit operator bool() const noexcept { return error == Error::none; }
};
struct EncodeOptions {
    float distance = 0.0f; // 0 = lossless, exact RGBA; otherwise a Butteraugli distance up to 25. Alpha is always exact.
    int effort = 7;        // 1 (fastest) .. 9 (smallest)
};
struct EncodeResult {
    Error error = Error::none;
    std::vector<std::byte> bytes;
    bool alphaStored = false;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] bool Sniff(std::span<const std::byte>) noexcept;
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const DecodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] EncodeResult Encode(const arken::image::v1::Image&, const EncodeOptions& = {}, const Limits& = {}) noexcept;
// libjxl's mapping from a JPEG-style quality (1..100) to a distance; 100 is lossless.
[[nodiscard]] float DistanceFromQuality(int quality) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::jxl

// Registers the format, its decoder/encoder and samples with the converter's registry.
void arken_fmt_jxl_register(arken::file_conversion::v1::registry::Registry&);
