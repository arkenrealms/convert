#pragma once
#include "arken_format_contract_v1/registry.hpp"
#include "arken_image_codecs_v1/api.hpp"
#include <optional>

// SVG and SVGZ rasterisation to straight-alpha RGBA8. Memory-only: external references are
// removed before the renderer sees the document, and no font is ever loaded. See NOTES.md.
namespace arken::fmt::svg {
inline constexpr std::string_view revision = "arken-fmt-svg-v1-r1";

enum class Error : std::uint32_t {
    none, source_limit, truncated, not_svg, malformed_xml, unsupported_encoding, invalid_encoding,
    dtd_internal_subset, undefined_entity, element_limit, depth_limit, attribute_limit,
    missing_size, invalid_size, dimension_limit, pixel_limit, render_limit, memory_limit,
    not_gzip, corrupt_gzip, inflate_limit, invalid_options, render_failed, allocation_failed
};
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumXmlBytes = 32ull * 1024 * 1024; // after gzip inflation and transcoding
    std::uint32_t maximumElements = 250'000;             // start tags in the document
    std::uint32_t maximumDepth = 256;                    // open elements
    std::uint32_t maximumAttributes = 1024;              // on one element
    std::uint32_t maximumDimension = 8192;
    std::uint64_t maximumPixels = 32ull * 1024 * 1024;
    std::uint64_t maximumExpandedElements = 500'000;     // after <use> expansion
    std::uint64_t maximumAttributeBytes = 256ull * 1024 * 1024; // held by the renderer, copies included
    std::uint64_t maximumLayerBytes = 512ull * 1024 * 1024;     // offscreen layers and embedded images
    std::uint64_t maximumWork = 20'000'000'000ull;       // counted rasterisation work, about one per blended pixel
};
struct Options {
    std::uint32_t width = 0, height = 0; // 0: derived; aspect preserved when only one is given
    double scale = 1.0;                  // 0.1 to 16; only without width and height
    std::optional<std::uint32_t> background; // 0xRRGGBB, opaque; absent means transparent
};
// Content that was present in the document but not rendered (or not rendered as authored).
struct Omissions {
    std::uint32_t textElements = 0;
    std::uint32_t foreignObjects = 0;
    std::uint32_t scripts = 0;
    std::uint32_t animations = 0;
    std::uint32_t filters = 0;             // elements or CSS rules drawn without their filter
    std::uint32_t unsupportedElements = 0; // other SVG elements the renderer does not know
    std::uint32_t foreignElements = 0;     // elements of other namespaces (editor metadata)
    std::uint32_t conditional = 0;         // failed systemLanguage/requiredExtensions tests and unselected switch branches
    std::uint32_t externalReferences = 0;  // href, url(), stylesheets, @import; never fetched
    std::uint32_t images = 0;              // <image> not rendered: external, or not a decodable PNG/JPEG/GIF/BMP data URI
    std::uint32_t cssRules = 0;            // selectors or at-rules outside the profile
    std::uint32_t cssProperties = 0;       // visible properties outside the profile (blend modes, var(), ...)
};
struct DecodeResult {
    Error error = Error::none;
    arken::image::v1::Image image;
    double intrinsicWidth = 0, intrinsicHeight = 0; // CSS pixels
    std::uint32_t elements = 0;
    std::uint32_t embeddedImages = 0;
    std::uint64_t work = 0;
    bool compressed = false;
    Omissions omissions;
    explicit operator bool() const noexcept { return error == Error::none; }
};
// Accepts XML text, or a gzip member holding it.
[[nodiscard]] DecodeResult Decode(std::span<const std::byte>, const Options& = {}, const Limits& = {}) noexcept;
// True when the first element of the (possibly UTF-16) document is an svg element.
[[nodiscard]] bool LooksLikeSvg(std::span<const std::byte>) noexcept;
[[nodiscard]] bool LooksLikeSvgz(std::span<const std::byte>) noexcept;
[[nodiscard]] std::string_view ErrorCode(Error) noexcept;
[[nodiscard]] std::string_view ErrorMessage(Error) noexcept;
} // namespace arken::fmt::svg

// Registers svg and svgz, their decoders and samples with the converter's registry.
void arken_fmt_svg_register(arken::file_conversion::v1::registry::Registry&);
