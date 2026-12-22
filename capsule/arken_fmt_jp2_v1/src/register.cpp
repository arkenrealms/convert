#include "arken_fmt_jp2_v1/jp2.hpp"
#include "internal.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace jp2 = arken::fmt::jp2;
jp2::Limits Bounded(const registry::Limits& limits) {
    jp2::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumPixels = std::min(bounded.maximumPixels, limits.maximumModelBytes / 4);
    return bounded;
}
std::string Text(std::string_view value) { return std::string(value); }
std::string_view Name(jp2::Container value) {
    switch (value) {
    case jp2::Container::codestream: return "codestream";
    case jp2::Container::jp2: return "jp2";
    case jp2::Container::jpx: return "jpx";
    case jp2::Container::jph: return "jph";
    }
    return "unknown";
}
std::string_view Name(jp2::ColourSource value) {
    switch (value) {
    case jp2::ColourSource::srgb: return "srgb";
    case jp2::ColourSource::gray: return "gray";
    case jp2::ColourSource::sycc: return "sycc";
    case jp2::ColourSource::icc: return "icc";
    case jp2::ColourSource::assumed_gray: return "assumed_gray";
    case jp2::ColourSource::assumed_rgb: return "assumed_rgb";
    case jp2::ColourSource::assumed_sycc: return "assumed_sycc";
    }
    return "unknown";
}
std::string_view Name(jp2::Alpha value) {
    switch (value) {
    case jp2::Alpha::none: return "none";
    case jp2::Alpha::straight: return "straight";
    case jp2::Alpha::premultiplied: return "premultiplied";
    case jp2::Alpha::assumed: return "assumed";
    }
    return "unknown";
}
registry::Decoded Decode(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    jp2::DecodeOptions selected;
    if (!options.boolean("ignore_icc_profile", selected.ignoreProfile)) return registry::DecodeFailure("invalid_options", "Option 'ignore_icc_profile' must be true or false.");
    auto decoded = jp2::Decode(source, Bounded(limits), selected);
    if (!decoded) return registry::DecodeFailure(Text(jp2::ErrorCode(decoded.error)), Text(jp2::ErrorMessage(decoded.error)));
    const auto& info = decoded.info;
    registry::Decoded result;
    auto& report = result.report;
    report = {{"width", std::to_string(decoded.image.width)}, {"height", std::to_string(decoded.image.height)},
        {"container", Text(Name(info.container))}, {"components", std::to_string(info.components)},
        {"source_bits_per_channel", std::to_string(info.bitsPerChannel)}, {"colour", Text(Name(info.colour))},
        {"alpha", Text(Name(info.alpha))}, {"tiles", std::to_string(info.tiles)}, {"quality_layers", std::to_string(info.layers)},
        {"reversible_transform", info.reversible ? "true" : "false"}};
    const auto count = [&](std::string_view name, std::uint64_t value) {
        if (value) report.push_back({Text(name), std::to_string(value)});
    };
    const auto flag = [&](std::string_view name, bool value) {
        if (value) report.push_back({Text(name), "true"});
    };
    flag("high_throughput", info.highThroughput);
    flag("samples_rounded_to_8_bits", info.bitsPerChannel > 8);
    count("signed_components_offset", info.signedComponents);
    count("components_upsampled", info.upsampledComponents);
    count("palette_entries", info.paletteEntries);
    count("palette_indices_clamped", info.paletteIndicesClamped);
    flag("palette_depth_corrected", info.paletteDepthCorrected);
    flag("icc_profile_ignored", info.profileIgnored);
    flag("component_mapping_assumed", info.componentMappingAssumed);
    count("channels_dropped", info.channelsDropped);
    count("colour_specifications_ignored", info.colourSpecificationsIgnored);
    count("metadata_boxes_dropped", info.metadataBoxesDropped);
    count("codestreams_ignored", info.codestreamsIgnored);
    count("trailing_bytes_ignored", info.trailingBytesIgnored);
    flag("header_mismatch", info.headerMismatch);
    flag("missing_end_marker", info.missingEndMarker);
    count("codec_warnings", info.codecWarnings);
    result.model = registry::MakeModel(registry::kind::image, std::move(decoded.image));
    return result;
}
registry::Encoded Encode(bool container, const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    const auto& image = registry::ModelAs<arken::image::v1::Image>(model);
    std::int64_t quality = 0, rate = 0;
    if (!options.integer("quality", 20, 100, quality)) return registry::EncodeFailure("invalid_options", "Option 'quality' must be a whole number from 20 to 100 (dB).");
    if (!options.integer("rate", 2, 1000, rate)) return registry::EncodeFailure("invalid_options", "Option 'rate' must be a whole number from 2 to 1000.");
    if (quality && rate) return registry::EncodeFailure("invalid_options", "Options 'quality' and 'rate' exclude each other.");
    jp2::EncodeOptions selected;
    selected.container = container;
    selected.quality = static_cast<std::uint32_t>(quality);
    selected.rate = static_cast<std::uint32_t>(rate);
    auto encoded = jp2::Encode(image, selected, Bounded(limits));
    if (!encoded) return registry::EncodeFailure(Text(jp2::ErrorCode(encoded.error)), Text(jp2::ErrorMessage(encoded.error)));
    registry::Encoded result;
    result.bytes = std::move(encoded.bytes);
    result.report.push_back({"output_components", std::to_string(encoded.components)});
    if (quality || rate) result.report.push_back({"lossy_output", "true"});
    return result;
}
void AddSample(registry::Registry& target, std::string format, std::string name, std::vector<std::byte> bytes) {
    registry::Sample sample;
    sample.format = std::move(format);
    sample.name = std::move(name);
    sample.bytes = std::move(bytes);
    target.addSample(std::move(sample));
}
} // namespace

void arken_fmt_jp2_register(registry::Registry& target) {
    using namespace jp2::detail;
    constexpr std::uint32_t jpx = 0x6a707820; // "jpx "
    const auto format = [&](std::string id, std::string name, std::vector<std::string> extensions, std::string mediaType, bool (*sniff)(registry::Bytes)) {
        registry::FormatInfo info;
        info.id = std::move(id);
        info.name = std::move(name);
        info.family = "image";
        info.extensions = std::move(extensions);
        info.mediaType = std::move(mediaType);
        info.sniff = sniff;
        target.addFormat(std::move(info));
    };
    format("jp2", "JPEG 2000 (JP2)", {"jp2"}, "image/jp2", [](registry::Bytes b) { return IsContainer(b) && Brand(b) != jpx; });
    format("j2k", "JPEG 2000 codestream", {"j2k", "j2c", "jpc"}, "image/x-jp2-codestream", [](registry::Bytes b) { return IsCodestream(b); });
    format("jpx", "JPEG 2000 Part 2 (JPX)", {"jpx", "jpf"}, "image/jpx", [](registry::Bytes b) { return Brand(b) == jpx; });

    // Files are often named after the wrong member of the family, so every id reads all of them.
    for (const char* id : {"jp2", "j2k", "jpx"}) {
        registry::Decoder decoder;
        decoder.format = id;
        decoder.model = Text(registry::kind::image);
        decoder.notes = "JP2, JPH and single-codestream JPX files or a bare codestream (including HTJ2K): gray, RGB and sYCC with optional alpha, "
            "1 to 16 bits (rounded to 8), palettes, channel definitions, 4:4:4/4:2:2/4:2:0, gray and RGB ICC profiles converted to sRGB. "
            "CMYK, CIELab, more than four components and multi-image JPX are rejected.";
        decoder.options = {{"ignore_icc_profile", "boolean", "false", "Read the samples as sRGB or gray instead of converting them with the embedded ICC profile."}};
        decoder.run = Decode;
        target.addDecoder(std::move(decoder));
    }
    for (const bool container : {true, false}) {
        registry::Encoder encoder;
        encoder.format = container ? "jp2" : "j2k";
        encoder.model = Text(registry::kind::image);
        encoder.options = {
            {"quality", "integer:20..100", "", "Lossy output at this peak signal-to-noise ratio in dB (irreversible 9/7 wavelet)."},
            {"rate", "integer:2..1000", "", "Lossy output at this compression ratio (irreversible 9/7 wavelet). Excludes quality."}};
        encoder.notes = Text("Lossless (reversible 5/3 wavelet) unless quality or rate is given. Gray and opaque images use fewer components. ")
            + (container ? "sRGB or grayscale JP2 file with the opacity channel defined." : "Bare codestream: colour space and opacity follow from the component count.");
        encoder.run = [container](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
            return Encode(container, model, options, limits);
        };
        target.addEncoder(std::move(encoder));
    }

    // Tiny sources written by this capsule's own encoder: 8x8 with a colour and alpha ramp.
    arken::image::v1::Image image;
    image.width = image.height = 8;
    for (std::uint32_t y = 0; y < 8; ++y)
        for (std::uint32_t x = 0; x < 8; ++x)
            for (const std::uint32_t value : {x * 36, y * 36, 255 - x * 20, 255 - y * 16}) image.rgba8.push_back(static_cast<std::uint8_t>(value));
    auto file = jp2::Encode(image).bytes;
    auto extended = file;
    if (extended.size() > 24) extended[22] = std::byte{'x'}; // brand "jpx ", compatible with "jp2 "
    AddSample(target, "jp2", "rgba8", std::move(file));
    AddSample(target, "jpx", "rgba8", std::move(extended));
    AddSample(target, "j2k", "rgba8", jp2::Encode(image, {.container = false}).bytes);
}
