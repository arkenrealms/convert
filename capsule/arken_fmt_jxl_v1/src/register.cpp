#include "arken_fmt_jxl_v1/jxl.hpp"
#include <algorithm>
#include <span>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace jxl = arken::fmt::jxl;
using Image = arken::image::v1::Image;
#include "samples.inc"
jxl::Limits Bounded(const registry::Limits& limits) {
    jxl::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumPixels = std::min(bounded.maximumPixels, limits.maximumModelBytes / 4);
    bounded.maximumFrames = std::min(bounded.maximumFrames, limits.maximumItems);
    return bounded;
}
std::string Flag(bool value) { return value ? "true" : "false"; }
std::string_view Name(jxl::Colour colour) {
    switch (colour) {
        case jxl::Colour::srgb: return "srgb";
        case jxl::Colour::enumerated: return "enumerated";
        case jxl::Colour::icc: return "icc";
        case jxl::Colour::cmyk: return "cmyk";
    }
    return "unknown";
}
// Decimal text with up to four fractional digits, in ten-thousandths; -1 when malformed.
long ParseTenThousandths(std::string_view text) {
    long whole = 0, fraction = 0;
    std::size_t at = 0, digits = 0;
    for (; at < text.size() && text[at] >= '0' && text[at] <= '9'; ++at, ++digits) {
        if (digits == 4) return -1;
        whole = whole * 10 + (text[at] - '0');
    }
    if (!digits) return -1;
    if (at == text.size()) return whole * 10000;
    if (text[at++] != '.') return -1;
    long scale = 1000;
    if (at == text.size()) return -1;
    for (; at < text.size(); ++at, scale /= 10) {
        if (text[at] < '0' || text[at] > '9' || !scale) return -1;
        fraction += (text[at] - '0') * scale;
    }
    return whole * 10000 + fraction;
}

registry::Decoded Read(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    jxl::DecodeOptions decode;
    if (!options.boolean("tone_map", decode.toneMap)) return registry::DecodeFailure("invalid_options", "tone_map must be true or false.");
    auto decoded = jxl::Decode(source, decode, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(std::string(jxl::ErrorCode(decoded.error)), std::string(jxl::ErrorMessage(decoded.error)));
    const auto& info = decoded.info;
    registry::Decoded result;
    auto& report = result.report;
    report = {{"width", std::to_string(decoded.image.width)}, {"height", std::to_string(decoded.image.height)},
        {"source_frames", std::to_string(info.frames)}, {"source_bits_per_channel", std::to_string(info.bitsPerSample)},
        {"source_colour", std::string(Name(info.colour))}, {"container", Flag(info.container)}};
    if (info.frames > 1) report.push_back({"frames_dropped", std::to_string(info.frames - 1)});
    if (info.floatSamples) report.push_back({"source_float_samples", "true"});
    if (info.bitsPerSample > 8) report.push_back({"rounded_to_8_bits", "true"});
    if (info.clampedSamples) report.push_back({"clamped_samples", std::to_string(info.clampedSamples)});
    if (info.orientationApplied) report.push_back({"orientation_applied", "true"});
    if (info.toneMapped) report.push_back({"tone_mapped", "true"});
    if (info.spotChannels) report.push_back({"spot_channels_rendered", std::to_string(info.spotChannels)});
    if (info.extraChannelsDropped) report.push_back({"extra_channels_dropped", std::to_string(info.extraChannelsDropped)});
    if (info.metadataBoxesDropped) report.push_back({"metadata_boxes_dropped", std::to_string(info.metadataBoxesDropped)});
    if (info.jpegReconstructionDropped) report.push_back({"jpeg_reconstruction_dropped", "true"});
    if (info.previewDropped) report.push_back({"preview_dropped", "true"});
    if (info.trailingBytes) report.push_back({"trailing_bytes_ignored", std::to_string(info.trailingBytes)});
    result.model = registry::MakeModel(registry::kind::image, std::move(decoded.image));
    return result;
}
registry::Encoded Write(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    const auto& image = registry::ModelAs<Image>(model);
    jxl::EncodeOptions encode;
    std::int64_t effort = encode.effort, quality = 100;
    if (!options.integer("effort", 1, 9, effort)) return registry::EncodeFailure("invalid_options", "effort must be a whole number from 1 to 9.");
    if (!options.integer("quality", 1, 100, quality)) return registry::EncodeFailure("invalid_options", "quality must be a whole number from 1 to 100.");
    encode.effort = static_cast<int>(effort);
    if (const auto text = options.text("distance")) {
        if (options.has("quality")) return registry::EncodeFailure("invalid_options", "Set distance or quality, not both.");
        const long value = ParseTenThousandths(*text);
        if (value != 0 && (value < 1000 || value > 150000))
            return registry::EncodeFailure("invalid_options", "distance must be 0 (lossless) or a number from 0.1 to 15, with at most four decimals.");
        encode.distance = static_cast<float>(value) / 10000.0f;
    } else encode.distance = jxl::DistanceFromQuality(static_cast<int>(quality));
    auto encoded = jxl::Encode(image, encode, Bounded(limits));
    if (!encoded) return registry::EncodeFailure(std::string(jxl::ErrorCode(encoded.error)), std::string(jxl::ErrorMessage(encoded.error)));
    registry::Encoded result;
    result.bytes = std::move(encoded.bytes);
    result.report = {{"effort", std::to_string(effort)}, {"alpha_stored", Flag(encoded.alphaStored)},
        {"lossy_output", Flag(encode.distance > 0)}};
    return result;
}
}

void arken_fmt_jxl_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "jxl"; info.name = "JPEG XL"; info.family = "image";
    info.extensions = {"jxl"}; info.mediaType = "image/jxl";
    info.sniff = [](registry::Bytes bytes) { return jxl::Sniff(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "jxl"; decoder.model = std::string(registry::kind::image);
    decoder.options = {{"tone_map", "boolean", "false", "Convert PQ and HLG (HDR) images to standard range with libjxl's tone mapping instead of rejecting them."}};
    decoder.notes = "Bare codestreams and the container; lossy and lossless; gray, RGB and CMYK in any sample depth, converted to 8-bit sRGB with "
        "the embedded colour description; orientation, layers and spot colours applied. The first frame of an animation; source_frames reports how "
        "many the file holds. Metadata, JPEG reconstruction data and other extra channels are counted and dropped. HDR (PQ, HLG) is rejected unless tone_map is true.";
    decoder.run = Read;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "jxl"; encoder.model = std::string(registry::kind::image);
    encoder.options = {{"distance", "text", "0", "Visual distance: 0 is lossless, 1 is visually lossless, up to 15; decimals allowed. Exclusive with quality."},
        {"quality", "integer:1..100", "100", "JPEG-style quality mapped to a distance; 100 is lossless. Exclusive with distance."},
        {"effort", "integer:1..9", "7", "Encoder effort: 1 is fastest, 9 is smallest."}};
    encoder.notes = "One 8-bit sRGB still as a bare codestream: exact RGBA by default, lossy colour with exact alpha when distance or quality asks for it.";
    encoder.run = Write;
    target.addEncoder(std::move(encoder));

    const auto add = [&](std::string name, std::span<const unsigned char> bytes) {
        registry::Sample sample;
        sample.format = "jxl"; sample.name = std::move(name);
        for (const auto b : bytes) sample.bytes.push_back(std::byte{b});
        target.addSample(std::move(sample));
    };
    add("lossless-rgba16", sampleRgba16);     // 12 x 8, container
    add("lossy-rgb", sampleLossy);            // 16 x 16, bare codestream
    add("animation-container", sampleAnimation); // 5 x 6, three frames
}
