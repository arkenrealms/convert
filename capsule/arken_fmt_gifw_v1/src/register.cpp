#include "arken_fmt_gifw_v1/gifw.hpp"
#include <initializer_list>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace gifw = arken::fmt::gifw;
std::string Flag(bool value) { return value ? "true" : "false"; }
registry::Encoded Run(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    gifw::Options selected;
    std::int64_t colors = selected.colors, threshold = selected.alphaThreshold;
    if (!options.integer("colors", 2, 256, colors))
        return registry::EncodeFailure("invalid_options", "Option 'colors' must be an integer from 2 to 256.");
    if (!options.integer("alpha_threshold", 0, 255, threshold))
        return registry::EncodeFailure("invalid_options", "Option 'alpha_threshold' must be an integer from 0 to 255.");
    if (!options.boolean("dither", selected.dither))
        return registry::EncodeFailure("invalid_options", "Option 'dither' must be true or false.");
    selected.colors = static_cast<std::uint32_t>(colors);
    selected.alphaThreshold = static_cast<std::uint32_t>(threshold);
    gifw::Limits bounded;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumPixels = limits.maximumModelBytes / 4;

    const auto& image = registry::ModelAs<arken::image::v1::Image>(model);
    auto encoded = gifw::Encode(image, selected, bounded);
    if (!encoded) return registry::EncodeFailure(std::string(gifw::ErrorCode(encoded.error)), std::string(gifw::ErrorMessage(encoded.error)));
    registry::Encoded result;
    result.bytes = std::move(encoded.bytes);
    result.report = {{"colors_before", std::to_string(encoded.colorsBefore)}, {"colors_after", std::to_string(encoded.colorsAfter)},
        {"quantized", Flag(encoded.quantized)}, {"dithered", Flag(encoded.dithered)},
        {"alpha_thresholded", std::to_string(encoded.alphaThresholded)},
        {"transparent_pixels", std::to_string(encoded.transparentPixels)}, {"lossy_output", Flag(encoded.lossy())}};
    if (encoded.transparentRgbDropped)
        result.report.push_back({"transparent_rgb_dropped", std::to_string(encoded.transparentRgbDropped)});
    // Directional sprites hold frameCount frames in each direction.
    const std::uint64_t frames = std::uint64_t(image.frameCount) * image.directionCount;
    if (frames > 1) result.report.push_back({"frames_not_written", std::to_string(frames - 1)});
    if (image.offsetX || image.offsetY) result.report.push_back({"sprite_offset_dropped", "true"});
    return result;
}
}

void arken_fmt_gifw_register(registry::Registry& target) {
    registry::Encoder encoder;
    encoder.format = "gif"; encoder.model = std::string(registry::kind::image);
    encoder.options = {
        {"colors", "integer:2..256", "256", "Largest palette size, including the transparent entry when one is needed."},
        {"alpha_threshold", "integer:0..255", "128", "Pixels with alpha below this become transparent; all others become opaque."},
        {"dither", "boolean", "false", "Floyd-Steinberg dithering when the colours have to be reduced."}};
    encoder.notes = "One still GIF89a frame, up to 65535x65535, not interlaced. Exact when the colours fit the palette; "
        "otherwise reduced by median cut. Partial alpha becomes opaque or transparent. Animation is not written.";
    // Encoder::lossy stays false: lossy_output says per conversion whether anything was lost.
    encoder.run = Run;
    target.addEncoder(std::move(encoder));

    // 2x2: red, green / blue, white.
    registry::Sample still;
    still.format = "gif"; still.name = "still-four-colors";
    for (const int b : {0x47,0x49,0x46,0x38,0x39,0x61, 2,0,2,0, 0xf1,0,0, 0,0,0xff, 0,0xff,0, 0xff,0,0, 0xff,0xff,0xff,
             0x2c, 0,0,0,0, 2,0,2,0, 0, 2, 3, 0x54,0x30,0x05, 0, 0x3b})
        still.bytes.push_back(static_cast<std::byte>(b));
    target.addSample(std::move(still));
    // 2x1: transparent, red.
    registry::Sample clear;
    clear.format = "gif"; clear.name = "still-transparent";
    for (const int b : {0x47,0x49,0x46,0x38,0x39,0x61, 2,0,1,0, 0xf0,0,0, 0,0,0, 0xff,0,0, 0x21,0xf9,4,1,0,0,0,0,
             0x2c, 0,0,0,0, 2,0,1,0, 0, 2, 2, 0x44,0x0a, 0, 0x3b})
        clear.bytes.push_back(static_cast<std::byte>(b));
    target.addSample(std::move(clear));
}
