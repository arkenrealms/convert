#pragma once
#include "arken_format_contract_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"
#include <string>

// OpenEXR (.exr) -> RGBA8. Memory-only and bounded. The file structure (version, headers,
// channel list, windows, tile description, offset tables, chunk headers) is parsed and
// validated here; the pinned tinyexr supplies only chunk codecs. See NOTES.md for the profile.
namespace arken::fmt::exr {
inline constexpr std::string_view revision = "arken-fmt-exr-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, unsupported_version, invalid_header, header_limit,
    dimension_limit, unsupported_compression, deep_unsupported, unsupported_sampling, no_color_channels,
    layer_not_found, incomplete_file, corrupt_data, expansion_limit, empty_display_window,
    invalid_options, allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumPixels = 64ull * 1024 * 1024;           // data window and canvas, each
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024;      // canvas plus float working planes
    std::uint64_t maximumExpandedBytes = 2048ull * 1024 * 1024;  // sum of all decompressed chunks
    std::uint64_t maximumChunkBytes = 256ull * 1024 * 1024;      // one decompressed chunk
    std::uint32_t maximumDimension = 16384;
    std::uint32_t maximumChunks = 131072;                        // chunks decoded
    std::uint32_t maximumParts = 1024;
    std::uint32_t maximumAttributes = 4096;                      // per part
    std::uint32_t maximumChannels = 1024;                        // per part
};
enum class Tonemap : std::uint32_t { clamp, reinhard };
struct Options {
    Tonemap tonemap = Tonemap::clamp;
    double exposureStops = 0;   // linear values are multiplied by 2^stops first; -32..32
    std::string layer;          // empty: the unnamed layer, or the first one with colour
    bool premultiplied = true;  // colour is associated with alpha (the OpenEXR convention)
    bool dataWindow = false;    // canvas is the data window instead of the display window
};
struct Info {
    std::string compression, layer, partName;   // names reduced to printable ASCII
    std::string colorModel;                     // "rgb", "luminance" or "luminance-chroma"
    std::string pixelType;                      // widest selected channel: "half", "uint", "float"
    std::string droppedChannels;                // up to 16 names
    std::uint32_t parts = 0, partIndex = 0, deepParts = 0;
    std::uint32_t layers = 0;                   // colour layers over all flat parts
    std::uint32_t channels = 0, channelsDropped = 0, missingColorChannels = 0; // of the selected part
    std::uint32_t levelsDropped = 0;            // mipmap/ripmap levels after the first
    std::uint32_t attributesDropped = 0;        // descriptive attributes of the selected part
    std::int32_t dataWindow[4] = {}, displayWindow[4] = {};
    float pixelAspectRatio = 1;
    float chromaticities[8] = {};               // as declared (or Rec.709)
    bool tiled = false, foreignChromaticities = false, alphaUnassociated = false;
    std::uint64_t croppedPixels = 0;            // data pixels outside the canvas
    std::uint64_t uncoveredPixels = 0;          // canvas pixels without data: transparent black
    std::uint64_t clippedPixels = 0;            // a colour value above 1 after exposure and tone curve
    std::uint64_t negativePixels = 0;           // a colour value below 0, written as 0
    std::uint64_t nonFinitePixels = 0;          // NaN written as 0, infinity as the clamped extreme
    double maxLuminance = 0;                    // largest finite stored luminance, before exposure
};
struct DecodeResult {
    Error error = Error::none;
    std::string message;
    arken::image::v1::Image image;
    Info info;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const Options& = {}, const Limits& = {}) noexcept;
[[nodiscard]] bool Sniff(std::span<const std::byte>) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
} // namespace arken::fmt::exr

// Registers the format, its decoder and samples with the converter's registry.
void arken_fmt_exr_register(arken::file_conversion::v1::registry::Registry&);
