#pragma once
#include "arken_file_conversion_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"
#include <string>

// GIMP native images (.xcf): the visible layer stack composited into one RGBA8 image.
// Memory-only and bounded. See NOTES.md for the profile, the blend modes and the rejections.
namespace arken::fmt::xcf {
inline constexpr std::string_view revision = "arken-fmt-xcf-v1-r1";
inline constexpr std::uint32_t maximumVersion = 27; // newest container version whose layout is known

enum class Error : std::uint32_t {
    none, source_limit, truncated, wrong_magic, unsupported_version, unsupported_precision,
    unsupported_compression, unsupported_blend_mode, unsupported_color_space, unsupported_layer_effect,
    unsupported_floating_selection, unsupported_link_layer, invalid_dimensions, invalid_layout,
    invalid_colormap, invalid_layer_tree, invalid_tile, canvas_limit, layer_limit, depth_limit,
    tile_limit, property_limit, decoded_limit, memory_limit, allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 256ull * 1024 * 1024;
    std::uint64_t maximumPixels = 64ull * 1024 * 1024;       // canvas
    std::uint32_t maximumDimension = 32768;                  // canvas width and height
    std::uint32_t maximumLayers = 10000;                     // layers plus channels
    std::uint32_t maximumDepth = 32;                         // nested groups
    std::uint64_t maximumTiles = 4ull * 1024 * 1024;         // tiles declared by all levels
    std::uint64_t maximumProperties = 1024ull * 1024;        // properties over the whole file
    std::uint64_t maximumDecodedBytes = 2048ull * 1024 * 1024; // expanded tile bytes and whole-buffer passes
    std::uint64_t maximumWorkingBytes = 1536ull * 1024 * 1024; // live compositing buffers
};
struct DecodeOptions {
    bool ignoreBlendModes = false; // composite an unsupported mode as Normal instead of failing
    bool ignoreEffects = false;    // composite a layer without its visible GIMP 3 filters instead of failing
};
struct Summary {
    std::uint32_t version = 0;
    std::uint32_t bitsPerChannel = 8;
    std::string_view baseType, sampleType, transfer, compression;
    std::uint32_t layers = 0, layersComposited = 0, layersHidden = 0, layersEmpty = 0, groups = 0;
    std::uint32_t masksApplied = 0, masksDisabled = 0, masksShown = 0;
    std::uint32_t passThroughAsNormal = 0, blendModesIgnored = 0, effectsDropped = 0;
    std::uint32_t channelsDropped = 0, pathsDropped = 0, parasitesDropped = 0;
    std::uint32_t textLayersRasterized = 0;
    std::uint64_t nonFiniteSamples = 0;
    bool iccProfileIgnored = false, grayscaleColormapSubstituted = false;
    std::vector<std::string> ignoredModes; // distinct names, file order
};
struct DecodeResult {
    Error error = Error::none;
    std::string detail; // blend mode name, precision or version number; never source bytes
    arken::image::v1::Image image;
    Summary summary;
    explicit operator bool() const noexcept { return error == Error::none; }
};
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const DecodeOptions& = {}, const Limits& = {}) noexcept;
[[nodiscard]] bool Sniff(std::span<const std::byte>) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string ErrorMessage(const DecodeResult&);
} // namespace arken::fmt::xcf

// Registers the format, its decoder and samples with the converter's registry.
void arken_fmt_xcf_register(arken::file_conversion::v1::registry::Registry&);
