#include "arken_fmt_qoi_v1/qoi.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace qoi = arken::fmt::qoi;

qoi::Limits Bounded(const registry::Limits& limits) {
    qoi::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumPixels = std::min(bounded.maximumPixels, limits.maximumModelBytes / 4); // RGBA8
    return bounded;
}
registry::Decoded Read(registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
    auto decoded = qoi::Decode(source, Bounded(limits));
    if (!decoded) return registry::DecodeFailure(std::string(qoi::ErrorCode(decoded.error)), std::string(qoi::ErrorMessage(decoded.error)));
    const bool linear = decoded.colorspace == qoi::Colorspace::linear;
    registry::Decoded result;
    result.report = {{"width", std::to_string(decoded.image.width)}, {"height", std::to_string(decoded.image.height)},
        {"source_channels", std::to_string(decoded.channels)}, {"source_colorspace", linear ? "linear" : "srgb"}};
    if (linear) result.report.push_back({"linear_values_not_converted", "true"});
    if (decoded.ignoredAlphaPixels) result.report.push_back({"alpha_ignored_pixels", std::to_string(decoded.ignoredAlphaPixels)});
    result.model = registry::MakeModel(registry::kind::image, std::move(decoded.image));
    return result;
}
registry::Encoded Write(const registry::Model& model, const registry::Options&, const registry::Limits& limits) {
    const auto& image = registry::ModelAs<arken::image::v1::Image>(model);
    auto encoded = qoi::Encode(image, Bounded(limits));
    if (!encoded) return registry::EncodeFailure(std::string(qoi::ErrorCode(encoded.error)), std::string(qoi::ErrorMessage(encoded.error)));
    registry::Encoded result;
    result.bytes = std::move(encoded.bytes);
    result.report = {{"output_channels", std::to_string(encoded.channels)}};
    if (image.offsetX || image.offsetY) result.report.push_back({"sprite_offset_dropped", "true"});
    return result;
}
void AddSample(registry::Registry& target, std::string name, std::uint8_t width, std::uint8_t height, std::uint8_t channels,
               std::uint8_t colorspace, std::initializer_list<std::uint8_t> chunks) {
    registry::Sample sample;
    sample.format = "qoi";
    sample.name = std::move(name);
    for (const std::uint8_t b : {std::uint8_t{'q'}, std::uint8_t{'o'}, std::uint8_t{'i'}, std::uint8_t{'f'}}) sample.bytes.push_back(std::byte{b});
    for (const std::uint8_t side : {width, height}) {
        sample.bytes.insert(sample.bytes.end(), 3, std::byte{0});
        sample.bytes.push_back(std::byte{side});
    }
    sample.bytes.push_back(std::byte{channels});
    sample.bytes.push_back(std::byte{colorspace});
    for (const auto b : chunks) sample.bytes.push_back(std::byte{b});
    sample.bytes.insert(sample.bytes.end(), 7, std::byte{0});
    sample.bytes.push_back(std::byte{1});
    target.addSample(std::move(sample));
}
}

void arken_fmt_qoi_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "qoi";
    info.name = "Quite OK Image";
    info.family = "image";
    info.extensions = {"qoi"};
    info.mediaType = "image/qoi";
    info.sniff = [](registry::Bytes bytes) {
        return bytes.size() >= 14 && bytes[0] == std::byte{'q'} && bytes[1] == std::byte{'o'} && bytes[2] == std::byte{'i'}
            && bytes[3] == std::byte{'f'} && (bytes[12] == std::byte{3} || bytes[12] == std::byte{4}) && bytes[13] <= std::byte{1};
    };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "qoi";
    decoder.model = std::string(registry::kind::image);
    decoder.notes = "All chunk types, 3 or 4 channels. The end marker is required; truncated files and trailing data are rejected. "
        "Files marked linear are read as stored (source_colorspace, linear_values_not_converted), not converted to sRGB.";
    decoder.run = Read;
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = "qoi";
    encoder.model = std::string(registry::kind::image);
    encoder.notes = "Lossless RGBA8, marked sRGB: 3 channels when every pixel is opaque, 4 otherwise. Same bytes as the reference encoder.";
    encoder.run = Write;
    target.addEncoder(std::move(encoder));

    // RUN 1, DIFF, LUMA, RGB, INDEX, RUN 7.
    AddSample(target, "rgb-every-chunk", 4, 3, 3, 0, {0xc0, 0x7f, 0xaa, 0x5c, 0xfe, 200, 100, 50, 0x04, 0xc6});
    // Half-transparent, transparent black (the empty table entry), white twice.
    AddSample(target, "rgba", 2, 2, 4, 0, {0xff, 10, 20, 30, 128, 0x00, 0xff, 255, 255, 255, 255, 0xc0});
    AddSample(target, "linear-grey", 1, 1, 3, 1, {0xfe, 188, 188, 188});
}
