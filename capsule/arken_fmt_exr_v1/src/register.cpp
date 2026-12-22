#include "arken_fmt_exr_v1/exr.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace exr = arken::fmt::exr;

exr::Limits Bounded(const registry::Limits& limits) {
    exr::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumPixels = std::min(bounded.maximumPixels, limits.maximumModelBytes / 4); // canonical pixels are RGBA8
    if (limits.maximumModelBytes < bounded.maximumExpandedBytes / 4) bounded.maximumExpandedBytes = limits.maximumModelBytes * 4;
    bounded.maximumParts = static_cast<std::uint32_t>(std::min<std::uint64_t>(bounded.maximumParts, limits.maximumItems));
    return bounded;
}
template <class T> std::string Number(T value) {
    char text[64];
    const auto end = arken::number_text::ToChars(text, text + sizeof text, value).ptr;
    return std::string(text, end);
}
std::string WindowText(const std::int32_t (&window)[4]) {
    return std::to_string(window[0]) + "," + std::to_string(window[1]) + "," + std::to_string(window[2]) + "," + std::to_string(window[3]);
}
registry::Decoded Run(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    exr::Options chosen;
    std::string tonemap = "clamp", window = "display";
    if (!options.choice("tonemap", {"clamp", "reinhard"}, tonemap)) return registry::DecodeFailure("invalid_options", "tonemap must be clamp or reinhard.");
    if (!options.choice("window", {"display", "data"}, window)) return registry::DecodeFailure("invalid_options", "window must be display or data.");
    if (!options.boolean("premultiplied", chosen.premultiplied)) return registry::DecodeFailure("invalid_options", "premultiplied must be true or false.");
    if (const auto stops = options.text("exposure_stops")) {
        const auto parsed = arken::number_text::FromChars(stops->data(), stops->data() + stops->size(), chosen.exposureStops, std::chars_format::fixed);
        if (parsed.ec != std::errc{} || parsed.ptr != stops->data() + stops->size() || !(std::fabs(chosen.exposureStops) <= 32))
            return registry::DecodeFailure("invalid_options", "exposure_stops must be a decimal number between -32 and 32.");
    }
    if (const auto layer = options.text("layer")) {
        if (layer->size() > 255) return registry::DecodeFailure("invalid_options", "layer must be at most 255 characters.");
        chosen.layer = *layer;
    }
    chosen.tonemap = tonemap == "reinhard" ? exr::Tonemap::reinhard : exr::Tonemap::clamp;
    chosen.dataWindow = window == "data";
    auto decoded = exr::Decode(source, chosen, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(std::string(exr::ErrorCode(decoded.error)), decoded.message);

    const auto& info = decoded.info;
    registry::Decoded result;
    auto& report = result.report;
    const auto add = [&](const char* name, std::string value) { report.emplace_back(name, std::move(value)); };
    const auto count = [&](const char* name, std::uint64_t value) { if (value) add(name, std::to_string(value)); };
    add("lossy_output", "true"); // floating-point light becomes 8 bits per channel
    add("compression", info.compression);
    add("storage", info.tiled ? "tiles" : "scanlines");
    add("color_model", info.colorModel);
    add("pixel_type", info.pixelType);
    add("source_bits_per_channel", std::to_string(decoded.image.sourceBitsPerChannel));
    if (!info.layer.empty()) add("layer", info.layer);
    add("color_layers", std::to_string(info.layers));
    if (info.parts > 1) {
        add("parts", std::to_string(info.parts));
        add("part_index", std::to_string(info.partIndex));
        add("parts_dropped", std::to_string(info.parts - 1));
    }
    if (!info.partName.empty()) add("part_name", info.partName);
    count("deep_parts_dropped", info.deepParts);
    count("channels_dropped", info.channelsDropped);
    if (info.channelsDropped) add("channels_dropped_names", info.droppedChannels);
    count("color_channels_missing", info.missingColorChannels);
    count("levels_dropped", info.levelsDropped);
    count("metadata_attributes_dropped", info.attributesDropped);
    add("tonemap", tonemap);
    add("exposure_stops", Number(chosen.exposureStops));
    add("max_luminance", Number(static_cast<float>(info.maxLuminance)));
    add("clipped_pixels", std::to_string(info.clippedPixels));
    count("negative_pixels", info.negativePixels);
    count("non_finite_pixels", info.nonFinitePixels);
    if (info.alphaUnassociated) add("alpha_unassociated", "true");
    if (!std::equal(std::begin(info.dataWindow), std::end(info.dataWindow), std::begin(info.displayWindow))) {
        add("data_window", WindowText(info.dataWindow));
        add("display_window", WindowText(info.displayWindow));
    }
    count("pixels_outside_window", info.croppedPixels);
    count("pixels_without_data", info.uncoveredPixels);
    if (info.pixelAspectRatio != 1) add("pixel_aspect_ratio_not_applied", Number(info.pixelAspectRatio));
    if (info.foreignChromaticities) {
        std::string text;
        for (const auto value : info.chromaticities) text += (text.empty() ? "" : ",") + Number(value);
        add("chromaticities_not_converted", text);
    }
    result.model = registry::MakeModel(registry::kind::image, std::move(decoded.image));
    return result;
}

// Minimal writer for the samples: one part, uncompressed, one 4x2 half image per call.
class Sample {
public:
    explicit Sample(std::uint32_t version) { u32(20000630); u32(version); }
    void u8(std::uint32_t v) { bytes_.push_back(static_cast<std::byte>(v & 0xff)); }
    void u16(std::uint32_t v) { u8(v); u8(v >> 8); }
    void u32(std::uint32_t v) { u16(v & 0xffff); u16(v >> 16); }
    void text(std::string_view v) { for (const char c : v) u8(static_cast<unsigned char>(c)); u8(0); }
    void attribute(std::string_view name, std::string_view type, std::uint32_t size) { text(name); text(type); u32(size); }
    void header(std::initializer_list<std::string_view> channels, bool tiled) {
        std::uint32_t size = 1;
        for (const auto channel : channels) size += static_cast<std::uint32_t>(channel.size()) + 17;
        attribute("channels", "chlist", size);
        for (const auto channel : channels) { text(channel); u32(1); u32(0); u32(1); u32(1); }
        u8(0);
        attribute("compression", "compression", 1); u8(0);
        for (const auto window : {"dataWindow", "displayWindow"}) { attribute(window, "box2i", 16); u32(0); u32(0); u32(3); u32(1); }
        attribute("lineOrder", "lineOrder", 1); u8(0);
        attribute("pixelAspectRatio", "float", 4); u32(0x3f800000);
        attribute("screenWindowCenter", "v2f", 8); u32(0); u32(0);
        attribute("screenWindowWidth", "float", 4); u32(0x3f800000);
        if (tiled) { attribute("tiles", "tiledesc", 9); u32(4); u32(2); u8(0); }
        u8(0);
    }
    [[nodiscard]] std::uint32_t size() const { return static_cast<std::uint32_t>(bytes_.size()); }
    [[nodiscard]] std::vector<std::byte> take() { return std::move(bytes_); }

private:
    std::vector<std::byte> bytes_;
};
constexpr std::uint16_t zero = 0, tenth = 0x2e66, half = 0x3800, one = 0x3c00, four = 0x4400;

std::vector<std::byte> ScanlineSample() {
    Sample out(2);
    out.header({"A", "B", "G", "R"}, false);
    const auto data = out.size() + 16;
    for (std::uint32_t line = 0; line < 2; ++line) { out.u32(data + line * 40); out.u32(0); }
    const std::uint16_t pixels[2][16] = {
        {one, one, one, one, zero, zero, one, tenth, zero, one, zero, tenth, one, zero, zero, tenth},
        {one, one, half, zero, half, four, zero, zero, half, four, half, zero, half, four, zero, zero}};
    for (std::uint32_t line = 0; line < 2; ++line) {
        out.u32(line); out.u32(32);
        for (const auto value : pixels[line]) out.u16(value);
    }
    return out.take();
}
std::vector<std::byte> TiledLuminanceSample() {
    Sample out(0x202);
    out.header({"Y"}, true);
    out.u32(out.size() + 8); out.u32(0);
    for (int i = 0; i < 4; ++i) out.u32(0);
    out.u32(16);
    for (const std::uint16_t value : {zero, tenth, half, one, one, half, tenth, zero}) out.u16(value);
    return out.take();
}
}

void arken_fmt_exr_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "exr"; info.name = "OpenEXR image"; info.family = "image";
    info.extensions = {"exr"}; info.mediaType = "image/x-exr";
    info.sniff = [](registry::Bytes bytes) { return exr::Sniff(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "exr"; decoder.model = std::string(registry::kind::image);
    decoder.options = {
        {"tonemap", "choice:clamp|reinhard", "clamp", "How linear light above 1 becomes 8 bits: cut off, or compressed as x/(1+x)."},
        {"exposure_stops", "text", "0", "Exposure change applied first, in stops: a decimal number from -32 to 32."},
        {"layer", "text", "", "Layer (channel name prefix) or part to convert; by default the unnamed or first layer with colour."},
        {"premultiplied", "boolean", "true", "Colour is stored multiplied by alpha, as OpenEXR specifies, and is divided by it."},
        {"window", "choice:display|data", "display", "Convert the display window, or all stored pixels (the data window)."}};
    decoder.notes = "Scanline and tiled flat images, single or multipart (first part with colour), half/float/uint, RGB, luminance and "
        "luminance-chroma with alpha; NONE, RLE, ZIPS, ZIP, PIZ, PXR24, B44, B44A. Exposure, tone curve and sRGB transfer to 8 bits. "
        "Deep images and DWAA, DWAB and HTJ2K compression are rejected.";
    decoder.run = Run;
    target.addDecoder(std::move(decoder));

    target.addSample({"exr", "rgba-half-scanline", ScanlineSample()});
    target.addSample({"exr", "luminance-half-tiled", TiledLuminanceSample()});
}
