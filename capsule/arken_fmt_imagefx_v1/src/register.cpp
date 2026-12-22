#include "arken_fmt_imagefx_v1/imagefx.hpp"
#include <algorithm>
#include <limits>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace fx = arken::fmt::imagefx;

std::string Size(std::uint32_t width, std::uint32_t height) { return std::to_string(width) + "x" + std::to_string(height); }
std::optional<std::uint32_t> Colour(std::string_view text) {
    if (text.size() != 7 || text.front() != '#') return std::nullopt;
    std::uint32_t value = 0;
    const auto parsed = std::from_chars(text.data() + 1, text.data() + text.size(), value, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) return std::nullopt;
    return value;
}
// The message of the first malformed or contradictory option, or nothing.
std::optional<std::string> Read(const registry::Options& options, fx::Settings& settings) {
    std::int64_t width = 0, height = 0;
    if (!options.integer("width", 1, fx::maximumTargetDimension, width)) return "width must be a whole number from 1 to 16384.";
    if (!options.integer("height", 1, fx::maximumTargetDimension, height)) return "height must be a whole number from 1 to 16384.";
    settings.width = static_cast<std::uint32_t>(width);
    settings.height = static_cast<std::uint32_t>(height);
    std::string fit = "contain", filter = "lanczos3", rotate = "0", flip;
    if (!options.choice("fit", {"contain", "cover", "stretch"}, fit)) return "fit must be contain, cover or stretch.";
    if (!options.choice("resize_filter", {"lanczos3", "bilinear", "nearest", "box"}, filter))
        return "resize_filter must be lanczos3, bilinear, nearest or box.";
    if (options.has("fit") && !(width && height)) return "fit requires both width and height.";
    if (options.has("resize_filter") && !width && !height) return "resize_filter requires width or height.";
    settings.fit = fit == "cover" ? fx::Fit::cover : fit == "stretch" ? fx::Fit::stretch : fx::Fit::contain;
    settings.filter = filter == "bilinear" ? fx::ResizeFilter::bilinear : filter == "nearest" ? fx::ResizeFilter::nearest
        : filter == "box" ? fx::ResizeFilter::box : fx::ResizeFilter::lanczos3;
    if (!options.choice("rotate", {"0", "90", "180", "270"}, rotate)) return "rotate must be 0, 90, 180 or 270.";
    settings.rotate = rotate == "90" ? 90 : rotate == "180" ? 180 : rotate == "270" ? 270 : 0;
    if (!options.choice("flip", {"horizontal", "vertical"}, flip)) return "flip must be horizontal or vertical.";
    settings.flip = flip == "horizontal" ? fx::Flip::horizontal : flip == "vertical" ? fx::Flip::vertical : fx::Flip::none;
    if (const auto text = options.text("background")) {
        settings.background = Colour(*text);
        if (!settings.background) return "background must be a colour written as #rrggbb.";
    }
    if (!options.boolean("grayscale", settings.grayscale)) return "grayscale must be true or false.";
    return std::nullopt;
}

registry::Decoded Run(const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
    if (model.kind != registry::kind::image || !model.value)
        return registry::DecodeFailure("invalid_model", "Image processing needs an image.");
    fx::Settings settings;
    if (auto message = Read(options, settings)) return registry::DecodeFailure("invalid_options", std::move(*message));
    fx::Limits bounded;
    bounded.maximumPixels = std::min(bounded.maximumPixels, limits.maximumModelBytes / 4);
    auto processed = fx::Process(registry::ModelAs<arken::image::v1::Image>(model), settings, bounded);
    if (!processed)
        return registry::DecodeFailure(std::string(fx::ErrorCode(processed.error)), std::string(fx::ErrorMessage(processed.error)));
    registry::Decoded result;
    auto& report = result.report;
    const auto& image = processed.image;
    if (settings.rotate) report.push_back({"rotated_clockwise", std::to_string(settings.rotate)});
    if (settings.flip != fx::Flip::none) report.push_back({"flipped", std::string(*options.text("flip"))});
    if (settings.width || settings.height) {
        report.push_back({"resized_from", Size(processed.fromWidth, processed.fromHeight)});
        report.push_back({"resized_to", Size(image.width, image.height)});
        if (processed.resampled) report.push_back({"resize_filter", std::string(options.text("resize_filter").value_or("lanczos3"))});
        if (processed.croppedColumns) report.push_back({"cropped_source_columns", std::to_string(processed.croppedColumns)});
        if (processed.croppedRows) report.push_back({"cropped_source_rows", std::to_string(processed.croppedRows)});
    }
    if (settings.background) report.push_back({"background_flattened", processed.alphaFlattened ? "true" : "false"});
    if (settings.grayscale) report.push_back({"colour_removed", processed.colourRemoved ? "true" : "false"});
    if (processed.offsetDropped) report.push_back({"sprite_offset_dropped", "true"});
    if (processed.lossy()) report.push_back({"lossy_output", "true"});
    result.model = registry::MakeModel(registry::kind::image, std::move(processed.image));
    return result;
}
}

void arken_fmt_imagefx_register(registry::Registry& target) {
    registry::Filter filter;
    filter.model = std::string(registry::kind::image);
    filter.options = {
        {"width", "integer:1..16384", "", "Output width in pixels, after any rotation. Alone, the height follows from the aspect ratio."},
        {"height", "integer:1..16384", "", "Output height in pixels, after any rotation. Alone, the width follows from the aspect ratio."},
        {"fit", "choice:contain|cover|stretch", "contain",
         "With both width and height: contain is the largest undistorted size inside them (no padding), cover fills them exactly and crops the centre, stretch distorts."},
        {"resize_filter", "choice:lanczos3|bilinear|nearest|box", "lanczos3", "Resampling kernel; requires width or height."},
        {"rotate", "choice:0|90|180|270", "0", "Degrees clockwise, exact, before resizing."},
        {"flip", "choice:horizontal|vertical", "", "Mirror left-right (horizontal) or top-bottom (vertical), exact, after rotation."},
        {"background", "text", "", "Colour #rrggbb; transparency is flattened onto it."},
        {"grayscale", "boolean", "false", "Rec. 709 luminance computed in linear light."},
    };
    filter.run = Run;
    filter.notes = "Order: rotate, flip, resize, flatten, grayscale. Resampling is separable, in linear light with premultiplied alpha; "
                   "enlarging is allowed. Rotation, mirroring and a resize to the current size are exact; lossy_output reports any other change.";
    filter.lossy = false; // depends on the options; reported as lossy_output
    target.addFilter(std::move(filter));
}
