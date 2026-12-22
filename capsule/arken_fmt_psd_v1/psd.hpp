#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"

// Adobe Photoshop documents (.psd version 1, .psb version 2): the flattened composite image
// only. Layers are counted, never rendered. Memory-only, bounded. Profile: NOTES.md.
namespace arken::fmt::psd {
inline constexpr std::string_view revision = "arken-fmt-psd-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, unsupported_version, invalid_header, unsupported_mode,
    unsupported_depth, dimension_limit, pixel_limit, invalid_palette, invalid_resources,
    unsupported_compression, corrupt_data, no_composite, allocation_failed
};
enum class Mode : std::uint16_t {
    bitmap = 0, gray = 1, indexed = 2, rgb = 3, cmyk = 4, multichannel = 7, duotone = 8, lab = 9
};
// Which stored channel becomes the alpha of the result.
enum class AlphaPolicy : std::uint32_t {
    first,        // merged transparency, otherwise the first extra channel unless it is a spot colour
    transparency, // merged transparency only; saved selections are not alpha
    ignore        // always opaque
};
enum class AlphaSource : std::uint32_t { none, mergedTransparency, extraChannel, paletteIndex };
enum class ProfileUse : std::uint32_t {
    absent,
    applied,       // converted to sRGB through the embedded profile
    unusable,      // present but malformed, too large or for another colour space: the default was used
    notApplicable  // present in a mode that has no use for it (bitmap, duotone, Lab, 32-bit gray)
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumPixels = 128ull * 1024 * 1024;
    std::uint32_t maximumDimension = 300'000; // the format's own bound; 30,000 for version 1
};
// What the decoder selected, dropped or approximated.
struct Info {
    std::uint32_t version = 0, channels = 0, bitsPerChannel = 0, compression = 0;
    Mode mode = Mode::rgb;
    std::uint32_t layers = 0;                 // layer records in the file, group markers included
    bool layerCountKnown = true;              // false when the skipped section could not be read
    bool compositeDeclared = true;            // resource 1057 "has real merged data"
    AlphaSource alpha = AlphaSource::none;
    std::uint32_t droppedChannels = 0;        // stored channels that are neither colour nor alpha
    std::uint32_t spotChannels = 0;           // of those, declared spot colours
    ProfileUse profile = ProfileUse::absent;
    bool transparentIndexIgnored = false;     // indexed: another channel is the alpha, or the policy is ignore
    std::uint32_t metadataBlocks = 0;         // IPTC, Exif and XMP resources, not carried
    std::uint32_t paths = 0;                  // saved and working vector paths, not carried
    bool pixelAspectIgnored = false;          // the document's pixels are not square; no resampling is done
    std::uint64_t unmattedPixels = 0;         // white matte removed from partly transparent pixels
    std::uint64_t clippedSamples = 0;         // 32-bit samples outside 0..1 (or not a number)
    std::uint64_t trailingBytes = 0;          // after the composite, not read
};
struct DecodeResult {
    Error error = Error::none;
    arken::image::v1::Image image; // empty on failure
    Info info;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, AlphaPolicy = AlphaPolicy::first,
                                  const Limits& = {}) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
[[nodiscard]] std::string_view ModeName(Mode) noexcept;
} // namespace arken::fmt::psd

// Registers psd and psb, their decoders and samples with the converter's registry.
void arken_fmt_psd_register(arken::file_conversion::v1::registry::Registry&);
