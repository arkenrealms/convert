#include "arken_fmt_imagefx_v1/imagefx.hpp"
#include "resample.hpp"
#include "srgb_tables.hpp"
#include <algorithm>
#include <cstring>
#include <new>

namespace arken::fmt::imagefx {
namespace {
struct Geometry {
    Plan plan;
    Axis columns, rows;
};
// round(a*b/c), halves up, at least 1. Operands are at most 2^18, so nothing overflows.
std::uint64_t Scale(std::uint64_t a, std::uint64_t b, std::uint64_t c) {
    return std::max<std::uint64_t>(1, (2 * a * b + c) / (2 * c));
}
Geometry Lay(std::uint32_t w, std::uint32_t h, const Settings& settings, const Limits& limits) {
    Geometry g;
    const auto fail = [&](Error error) {
        g.plan = {};
        g.plan.error = error;
        return g;
    };
    if (!w || !h) return fail(Error::invalid_image);
    std::uint64_t width = settings.width, height = settings.height;
    if (!width && !height) {
        if (std::uint64_t(w) * h > limits.maximumPixels) return fail(Error::pixel_limit);
        g.plan.width = w;
        g.plan.height = h;
        return g;
    }
    const std::uint64_t maximumDimension = std::min(limits.maximumDimension, maximumTargetDimension);
    if (width > maximumDimension || height > maximumDimension) return fail(Error::dimension_limit);
    if (w > std::min(limits.maximumSourceDimension, Limits{}.maximumSourceDimension)
        || h > std::min(limits.maximumSourceDimension, Limits{}.maximumSourceDimension)) return fail(Error::source_dimension_limit);
    const bool both = width && height;
    const bool wider = both && std::uint64_t(w) * height > std::uint64_t(h) * width; // than the requested shape
    const bool taller = both && std::uint64_t(w) * height < std::uint64_t(h) * width;
    if (!height || (settings.fit == Fit::contain && wider)) height = Scale(width, h, w);
    else if (!width || (settings.fit == Fit::contain && taller)) width = Scale(height, w, h);
    if (width > maximumDimension || height > maximumDimension) return fail(Error::dimension_limit);
    if (width * height > limits.maximumPixels) return fail(Error::pixel_limit);
    g.plan.width = static_cast<std::uint32_t>(width);
    g.plan.height = static_cast<std::uint32_t>(height);
    g.columns = {w, g.plan.width, w, std::int64_t(width), 0};
    g.rows = {h, g.plan.height, h, std::int64_t(height), 0};
    if (settings.fit == Fit::cover && wider) {
        // Keep h*width/height centred source columns; both axes then scale by h/height.
        const auto excess = std::int64_t(std::uint64_t(w) * height - std::uint64_t(h) * width);
        g.columns.p = h;
        g.columns.q = std::int64_t(height);
        g.columns.origin = excess;
        g.plan.croppedColumns = static_cast<std::uint32_t>((excess + std::int64_t(height) - 1) / std::int64_t(height));
    } else if (settings.fit == Fit::cover && taller) {
        const auto excess = std::int64_t(std::uint64_t(h) * width - std::uint64_t(w) * height);
        g.rows.p = w;
        g.rows.q = std::int64_t(width);
        g.rows.origin = excess;
        g.plan.croppedRows = static_cast<std::uint32_t>((excess + std::int64_t(width) - 1) / std::int64_t(width));
    }
    // A crop without scaling starts on a whole sample instead of blurring by half of one.
    for (auto* axis : {&g.columns, &g.rows})
        if (axis->p == axis->q) axis->origin -= axis->origin % (2 * axis->q);
    return g;
}

// Rotation and mirroring: a permutation of whole pixels, walked with one origin and two strides.
std::vector<std::uint8_t> Orient(std::span<const std::uint8_t> source, std::uint32_t w, std::uint32_t h,
                                 std::uint32_t rotate, Flip flip) {
    const auto W = std::int64_t(w), H = std::int64_t(h);
    const bool turned = rotate == 90 || rotate == 270;
    const std::int64_t columns = turned ? H : W, rows = turned ? W : H;
    std::int64_t origin = 0, right = 1, down = W;
    if (rotate == 90) { origin = (H - 1) * W; right = -W; down = 1; }
    else if (rotate == 180) { origin = H * W - 1; right = -1; down = -W; }
    else if (rotate == 270) { origin = W - 1; right = W; down = -1; }
    if (flip == Flip::horizontal) { origin += (columns - 1) * right; right = -right; }
    else if (flip == Flip::vertical) { origin += (rows - 1) * down; down = -down; }
    std::vector<std::uint8_t> target(source.size());
    std::uint8_t* out = target.data();
    for (std::int64_t y = 0; y < rows; ++y)
        for (std::int64_t x = 0; x < columns; ++x, out += 4)
            std::memcpy(out, source.data() + (origin + y * down + x * right) * 4, 4);
    return target;
}

bool Flatten(std::vector<std::uint8_t>& pixels, std::uint32_t background) {
    const std::uint32_t matte[3] = {(background >> 16) & 0xff, (background >> 8) & 0xff, background & 0xff};
    bool changed = false;
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        const std::uint32_t alpha = pixels[i + 3];
        if (alpha == 255) continue;
        changed = true;
        for (std::size_t c = 0; c < 3; ++c)
            pixels[i + c] = static_cast<std::uint8_t>((pixels[i + c] * alpha + matte[c] * (255 - alpha) + 127) / 255);
        pixels[i + 3] = 255;
    }
    return changed;
}
bool Desaturate(std::vector<std::uint8_t>& pixels) {
    bool changed = false;
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        const auto r = pixels[i], g = pixels[i + 1], b = pixels[i + 2];
        if (r == g && g == b) continue;
        changed = true;
        const auto y = EncodeSrgb(0.2126 * srgbLinear[r] + 0.7152 * srgbLinear[g] + 0.0722 * srgbLinear[b]);
        pixels[i] = pixels[i + 1] = pixels[i + 2] = y;
    }
    return changed;
}
bool Valid(const Settings& s) {
    return (s.rotate == 0 || s.rotate == 90 || s.rotate == 180 || s.rotate == 270) && s.fit <= Fit::stretch
        && s.filter <= ResizeFilter::box && s.flip <= Flip::vertical && (!s.background || *s.background <= 0xffffff);
}
}

Plan PlanResize(std::uint32_t sourceWidth, std::uint32_t sourceHeight, const Settings& settings, const Limits& limits) noexcept {
    return Lay(sourceWidth, sourceHeight, settings, limits).plan;
}

Result Process(const arken::image::v1::Image& source, const Settings& settings, const Limits& limits) noexcept {
    const auto fail = [](Error error) {
        Result failed;
        failed.error = error;
        return failed;
    };
    if (!Valid(settings)) return fail(Error::invalid_settings);
    const std::uint64_t pixels = std::uint64_t(source.width) * source.height;
    if (!pixels || !source.embeddedJpeg.empty() || source.rgba8.size() % 4 || source.rgba8.size() / 4 != pixels)
        return fail(Error::invalid_image);
    const bool turned = settings.rotate == 90 || settings.rotate == 270;
    const std::uint32_t w = turned ? source.height : source.width, h = turned ? source.width : source.height;
    const auto geometry = Lay(w, h, settings, limits);
    if (geometry.plan.error != Error::none) return fail(geometry.plan.error);
    try {
        Result result;
        result.fromWidth = w;
        result.fromHeight = h;
        result.croppedColumns = geometry.plan.croppedColumns;
        result.croppedRows = geometry.plan.croppedRows;
        // The same size with nothing cropped is the same picture: keep it bit for bit.
        result.resampled = geometry.plan.width != w || geometry.plan.height != h || result.croppedColumns || result.croppedRows;
        const bool oriented = settings.rotate || settings.flip != Flip::none;
        auto& image = result.image;
        std::vector<std::uint8_t> upright;
        std::span<const std::uint8_t> current = source.rgba8;
        if (oriented) {
            upright = Orient(current, source.width, source.height, settings.rotate, settings.flip);
            current = upright;
        }
        if (result.resampled) {
            image.rgba8.resize(std::size_t(geometry.plan.width) * geometry.plan.height * 4);
            Resample(current, image.rgba8, geometry.columns, geometry.rows, settings.filter);
        } else if (oriented) image.rgba8 = std::move(upright);
        else image.rgba8 = source.rgba8;
        if (settings.background) result.alphaFlattened = Flatten(image.rgba8, *settings.background);
        if (settings.grayscale) result.colourRemoved = Desaturate(image.rgba8);
        image.width = geometry.plan.width;
        image.height = geometry.plan.height;
        image.frameCount = source.frameCount;
        image.directionCount = source.directionCount;
        image.mipCount = source.mipCount;
        image.sourceBitsPerChannel = source.sourceBitsPerChannel;
        if (!oriented && !result.resampled) {
            image.offsetX = source.offsetX;
            image.offsetY = source.offsetY;
        } else result.offsetDropped = source.offsetX || source.offsetY;
        return result;
    } catch (...) { return fail(Error::allocation_failed); } // only vectors throw here
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::invalid_image: return "invalid_image";
    case Error::invalid_settings: return "invalid_options";
    case Error::dimension_limit: return "dimension_limit";
    case Error::source_dimension_limit: return "source_dimension_limit";
    case Error::pixel_limit: return "pixel_limit";
    case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "The image was processed.";
    case Error::invalid_image: return "The image pixels are inconsistent with the declared size.";
    case Error::invalid_settings: return "The image processing settings are invalid.";
    case Error::dimension_limit: return "The resized image would be wider or taller than this conversion admits.";
    case Error::source_dimension_limit: return "The image is too wide or too tall to be resized.";
    case Error::pixel_limit: return "The processed image would have more pixels than this conversion admits.";
    case Error::allocation_failed: return "Image processing ran out of memory.";
    }
    return "Image processing failed.";
}
} // namespace arken::fmt::imagefx
