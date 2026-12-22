#pragma once
#include "arken_format_contract_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"

// OpenRaster (.ora) and Krita (.kra) packages, read only. Both are ZIP packages that store a
// flattened full-resolution mergedimage.png; that image is what is decoded. An OpenRaster file
// without a usable merged image is composited from its PNG layers (normal blending only).
// Memory-only and bounded; see NOTES.md for the profile.
namespace arken::fmt::ora {
inline constexpr std::string_view revision = "arken-fmt-ora-v1-r1";
using arken::file_conversion::v1::registry::Failure;

struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumPixels = 32ull * 1024 * 1024; // canvas, merged image and each layer
    std::uint32_t maximumDimension = 8192;
    std::uint64_t maximumMemberBytes = 160ull * 1024 * 1024;  // one inflated PNG member
    std::uint64_t maximumInflatedBytes = 1024ull * 1024 * 1024; // all members read by one decode
    std::uint64_t maximumXmlBytes = 8ull * 1024 * 1024;       // stack.xml or maindoc.xml
    std::uint32_t maximumLayers = 4096;                       // layers plus groups in stack.xml
    std::uint32_t maximumXmlDepth = 128;
    std::uint64_t maximumCanvasBytes = 512ull * 1024 * 1024;  // compositor accumulation buffers alive at once
    std::uint64_t maximumCompositedPixels = 256ull * 1024 * 1024; // decoded layer and group pixels, summed
};
enum class Source : std::uint32_t { mergedImage, layers };
struct DecodeResult {
    std::optional<Failure> failure;
    arken::image::v1::Image image;
    Source source = Source::mergedImage;
    std::uint32_t canvasWidth = 0, canvasHeight = 0; // as declared by stack.xml or maindoc.xml
    std::uint32_t layers = 0, groups = 0;            // every declared layer and layer group, hidden ones included
    std::uint32_t hidden = 0;                        // layers and groups marked hidden themselves
    std::uint32_t animatedLayers = 0;                // KRA layers with key frames; only the stored frame is read
    std::uint32_t extensionElements = 0;             // unknown stack.xml elements inside a stack
    std::uint32_t members = 0, membersRead = 0;
    bool mergedImageMismatch = false;                // mergedimage.png is not the size of the canvas
    bool legacyMimetype = false;                     // old Krita file with an empty or application/zip mimetype
    bool grayProfileApplied = false;
    explicit operator bool() const noexcept { return !failure; }
};
[[nodiscard]] DecodeResult DecodeOra(std::span<const std::byte>, const Limits& = {}) noexcept;
// Skips mergedimage.png and always composites the layers.
[[nodiscard]] DecodeResult CompositeOra(std::span<const std::byte>, const Limits& = {}) noexcept;
[[nodiscard]] DecodeResult DecodeKra(std::span<const std::byte>, const Limits& = {}) noexcept;
// True when the ZIP directory is readable and the package declares itself to be the format.
[[nodiscard]] bool SniffOra(std::span<const std::byte>) noexcept;
[[nodiscard]] bool SniffKra(std::span<const std::byte>) noexcept;
} // namespace arken::fmt::ora

// Registers the formats ora and kra, their decoders and samples with the converter's registry.
void arken_fmt_ora_register(arken::file_conversion::v1::registry::Registry&);
