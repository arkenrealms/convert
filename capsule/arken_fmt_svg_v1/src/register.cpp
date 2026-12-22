#include "arken_fmt_svg_v1/svg.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <algorithm>
#include <charconv>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace svg = arken::fmt::svg;

svg::Limits Bounded(const registry::Limits& limits) {
    svg::Limits bounded;
    bounded.maximumSourceBytes = std::min(bounded.maximumSourceBytes, limits.maximumSourceBytes);
    bounded.maximumElements = std::uint32_t(std::min<std::uint64_t>(bounded.maximumElements, limits.maximumItems));
    bounded.maximumExpandedElements = std::min(bounded.maximumExpandedElements, limits.maximumItems);
    bounded.maximumPixels = std::min(bounded.maximumPixels, limits.maximumModelBytes / 4);
    bounded.maximumLayerBytes = std::min(bounded.maximumLayerBytes, limits.maximumModelBytes);
    bounded.maximumAttributeBytes = std::min(bounded.maximumAttributeBytes, limits.maximumModelBytes);
    return bounded;
}
bool ParseOptions(const registry::Options& options, svg::Options& out) {
    std::int64_t width = 0, height = 0;
    if (!options.integer("width", 1, 8192, width) || !options.integer("height", 1, 8192, height)) return false;
    out.width = std::uint32_t(width);
    out.height = std::uint32_t(height);
    if (const auto text = options.text("scale")) {
        const auto result = arken::number_text::FromChars(text->data(), text->data() + text->size(), out.scale, std::chars_format::fixed);
        if (result.ec != std::errc{} || result.ptr != text->data() + text->size() || !(out.scale >= 0.1 && out.scale <= 16)) return false;
        if (width || height) return false;
    }
    if (const auto text = options.text("background"); text && *text != "transparent") {
        std::uint32_t colour = 0;
        if (text->size() != 7 || text->front() != '#') return false;
        const auto result = std::from_chars(text->data() + 1, text->data() + 7, colour, 16);
        if (result.ec != std::errc{} || result.ptr != text->data() + 7) return false;
        out.background = colour;
    }
    return true;
}
std::string Decimal(double value) {
    char buffer[64];
    const auto result = arken::number_text::ToChars(buffer, buffer + sizeof buffer, value, std::chars_format::general, 7);
    return std::string(buffer, result.ptr);
}
registry::Decoded Run(registry::Bytes source, const registry::Options& options, const registry::Limits& limits, bool compressed) {
    const auto failed = [](svg::Error error) {
        return registry::DecodeFailure(std::string(svg::ErrorCode(error)), std::string(svg::ErrorMessage(error)));
    };
    svg::Options parsed;
    if (!ParseOptions(options, parsed)) return failed(svg::Error::invalid_options);
    if (compressed && (source.size() < 2 || source[0] != std::byte{0x1f} || source[1] != std::byte{0x8b})) return failed(svg::Error::not_gzip);
    auto decoded = svg::Decode(source, parsed, Bounded(limits));
    if (!decoded) return failed(decoded.error);
    registry::Decoded result;
    auto& report = result.report;
    report = {{"rasterised", "true"}, {"lossy", "true"}, {"width", std::to_string(decoded.image.width)}, {"height", std::to_string(decoded.image.height)},
        {"intrinsic_width", Decimal(decoded.intrinsicWidth)}, {"intrinsic_height", Decimal(decoded.intrinsicHeight)},
        {"elements", std::to_string(decoded.elements)}, {"embedded_images", std::to_string(decoded.embeddedImages)}};
    const auto& o = decoded.omissions;
    const std::pair<const char*, std::uint32_t> omitted[] = {
        {"text_elements_unrendered", o.textElements}, {"foreign_objects_unrendered", o.foreignObjects}, {"images_unrendered", o.images},
        {"filters_ignored", o.filters}, {"scripts_ignored", o.scripts}, {"animations_ignored", o.animations},
        {"external_references_blocked", o.externalReferences}, {"css_rules_ignored", o.cssRules}, {"css_properties_ignored", o.cssProperties},
        {"conditional_elements_skipped", o.conditional}, {"unsupported_elements", o.unsupportedElements}, {"foreign_elements_skipped", o.foreignElements}};
    for (const auto& [name, count] : omitted)
        if (count) report.push_back({name, std::to_string(count)});
    result.model = registry::MakeModel(registry::kind::image, std::move(decoded.image));
    return result;
}
constexpr std::string_view notes =
    "Lossy: vector graphics are rasterised (shapes, paths, strokes, gradients, patterns, markers, clip paths, masks, use, CSS, inline base64 PNG/JPEG/GIF/BMP). "
    "Text, filters, foreignObject, scripts and animation are not rendered and are reported. External references are never opened. "
    "Documents without a size, with an internal DTD subset, or beyond the element, nesting, pixel and work limits are rejected.";

registry::Decoder MakeDecoder(std::string id, bool compressed) {
    registry::Decoder decoder;
    decoder.format = std::move(id);
    decoder.model = std::string(registry::kind::image);
    decoder.options = {
        {"width", "integer:1..8192", "", "Output width in pixels; the height follows the aspect ratio unless given."},
        {"height", "integer:1..8192", "", "Output height in pixels; the width follows the aspect ratio unless given."},
        {"scale", "text", "1", "Scale factor from 0.1 to 16 applied to the intrinsic size; not together with width or height."},
        {"background", "text", "transparent", "transparent, or an opaque colour as #rrggbb."}};
    decoder.notes = std::string(notes);
    decoder.run = [compressed](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        return Run(source, options, limits, compressed);
    };
    return decoder;
}
// 4x4: a red square with a half-transparent blue lower right quarter.
constexpr std::string_view sampleText = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"4\" height=\"4\">"
    "<path fill=\"#f00\" d=\"M0 0h4v4h-4z\"/><rect x=\"2\" y=\"2\" width=\"2\" height=\"2\" fill=\"#00f\" fill-opacity=\".5\"/></svg>\n";
// gzip member with one stored deflate block, so the sample needs no compressor.
std::vector<std::byte> StoredGzip(std::string_view text) {
    std::vector<std::byte> out;
    const auto put = [&out](std::uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) out.push_back(std::byte((value >> (8 * i)) & 0xff));
    };
    std::uint32_t crc = 0xffffffffu;
    for (const char c : text) {
        crc ^= static_cast<std::uint8_t>(c);
        for (int k = 0; k < 8; ++k) crc = (crc & 1) ? 0xedb88320u ^ (crc >> 1) : crc >> 1;
    }
    const auto size = std::uint32_t(text.size());
    put(0x00088b1f, 4); put(0, 4); put(0xff00, 2);
    put(1, 1); put(size, 2); put(~size & 0xffff, 2);
    for (const char c : text) out.push_back(std::byte(c));
    put(~crc, 4); put(size, 4);
    return out;
}
}

void arken_fmt_svg_register(registry::Registry& target) {
    registry::FormatInfo plain;
    plain.id = "svg"; plain.name = "Scalable Vector Graphics"; plain.family = "image";
    plain.extensions = {"svg"}; plain.mediaType = "image/svg+xml"; plain.sniff = svg::LooksLikeSvg;
    target.addFormat(std::move(plain));
    registry::FormatInfo compressed;
    compressed.id = "svgz"; compressed.name = "Compressed Scalable Vector Graphics (SVGZ)"; compressed.family = "image";
    compressed.extensions = {"svgz"}; compressed.mediaType = "image/svg+xml"; compressed.sniff = svg::LooksLikeSvgz;
    target.addFormat(std::move(compressed));
    target.addDecoder(MakeDecoder("svg", false));
    target.addDecoder(MakeDecoder("svgz", true));

    registry::Sample sample;
    sample.format = "svg"; sample.name = "shapes";
    for (const char c : sampleText) sample.bytes.push_back(std::byte(c));
    target.addSample(std::move(sample));
    registry::Sample packed;
    packed.format = "svgz"; packed.name = "shapes-stored"; packed.bytes = StoredGzip(sampleText);
    target.addSample(std::move(packed));
}
