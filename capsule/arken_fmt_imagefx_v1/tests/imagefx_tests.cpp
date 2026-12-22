#include "arken_fmt_imagefx_v1/imagefx.hpp"
#include "pillow_golden.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace fx = arken::fmt::imagefx;
namespace registry = arken::file_conversion::v1::registry;
using arken::image::v1::Image;
using Pixels = std::vector<std::uint8_t>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
struct Random {
    std::uint32_t state;
    std::uint32_t operator()() { return state = state * 1664525u + 1013904223u; }
    std::uint32_t below(std::uint32_t bound) { return ((*this)() >> 8) % bound; }
};
Image Make(std::uint32_t width, std::uint32_t height, Pixels pixels) {
    Image image;
    image.width = width;
    image.height = height;
    image.rgba8 = std::move(pixels);
    return image;
}
Image Noise(std::uint32_t width, std::uint32_t height, bool opaque, std::uint32_t seed = 7) {
    Random random{seed};
    Pixels pixels(std::size_t(width) * height * 4);
    for (std::size_t i = 0; i < pixels.size(); ++i)
        pixels[i] = i % 4 == 3 && opaque ? std::uint8_t{255} : static_cast<std::uint8_t>(random.below(256));
    return Make(width, height, std::move(pixels));
}
Image Solid(std::uint32_t width, std::uint32_t height, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
    Pixels pixels;
    for (std::size_t i = 0; i < std::size_t(width) * height; ++i) pixels.insert(pixels.end(), {r, g, b, a});
    return Make(width, height, std::move(pixels));
}
Pixels Hex(std::string_view text) {
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    Pixels out;
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) out.push_back(static_cast<std::uint8_t>(digit(text[i]) * 16 + digit(text[i + 1])));
    return out;
}
fx::ResizeFilter Filter(std::string_view name) {
    return name == "bilinear" ? fx::ResizeFilter::bilinear : name == "nearest" ? fx::ResizeFilter::nearest
        : name == "box" ? fx::ResizeFilter::box : fx::ResizeFilter::lanczos3;
}
constexpr fx::ResizeFilter everyFilter[] = {fx::ResizeFilter::lanczos3, fx::ResizeFilter::bilinear, fx::ResizeFilter::nearest, fx::ResizeFilter::box};
fx::Settings To(std::uint32_t width, std::uint32_t height, fx::Fit fit = fx::Fit::stretch, fx::ResizeFilter filter = fx::ResizeFilter::lanczos3) {
    fx::Settings settings;
    settings.width = width;
    settings.height = height;
    settings.fit = fit;
    settings.filter = filter;
    return settings;
}
std::string Size(std::uint32_t w, std::uint32_t h) { return std::to_string(w) + "x" + std::to_string(h); }

// Pictures computed by Pillow (float channels, linear light, premultiplied).
void Oracle() {
    const Image sources[] = {Make(golden::width, golden::height, Hex(golden::opaque)), Make(golden::width, golden::height, Hex(golden::alpha))};
    std::size_t total = 0, offByOne = 0;
    for (const auto& test : golden::resized) {
        const auto label = std::string(test.filter) + " " + test.fit + " " + Size(test.width, test.height) + (test.alpha ? " alpha" : " opaque");
        const auto result = fx::Process(sources[test.alpha], To(test.width, test.height,
            std::string_view(test.fit) == "cover" ? fx::Fit::cover : fx::Fit::stretch, Filter(test.filter)));
        const auto expected = Hex(test.pixels);
        Check(bool(result) && result.image.rgba8.size() == expected.size(), label + ": wrong size");
        const bool boxByInteger = std::string_view(test.filter) == "box" && golden::width % test.width == 0 && golden::height % test.height == 0;
        if (std::string_view(test.filter) == "nearest" || boxByInteger) {
            Check(result.image.rgba8 == expected, label + ": differs from Pillow");
            continue;
        }
        for (std::size_t i = 0; i < expected.size(); ++i) {
            const int distance = std::abs(int(result.image.rgba8[i]) - int(expected[i]));
            ++total;
            offByOne += distance != 0;
            Check(distance <= 1, label + ": differs from Pillow at byte " + std::to_string(i));
        }
    }
    Check(offByOne * 1000 <= total, "more than 0.1% of the values are one step away from Pillow");
    for (const auto& test : golden::turned) {
        fx::Settings settings;
        settings.rotate = static_cast<std::uint32_t>(test.rotate);
        settings.flip = !*test.flip ? fx::Flip::none : *test.flip == 'h' ? fx::Flip::horizontal : fx::Flip::vertical;
        const auto result = fx::Process(sources[1], settings);
        const bool turned = test.rotate % 180 != 0;
        Check(bool(result) && result.image.rgba8 == Hex(test.pixels) && result.image.width == (turned ? golden::height : golden::width)
            && result.image.height == (turned ? golden::width : golden::height) && !result.lossy(),
            "rotate " + std::to_string(test.rotate) + " flip " + test.flip + " differs from Pillow");
    }
}

void Orientation() {
    // a b c      after 90 clockwise   d a
    // d e f                           e b
    //                                 f c
    Pixels pixels;
    for (const std::uint8_t v : {1, 2, 3, 4, 5, 6}) pixels.insert(pixels.end(), {v, 0, 0, v});
    const auto source = Make(3, 2, pixels);
    const auto order = [&](std::uint32_t rotate, fx::Flip flip) {
        fx::Settings settings;
        settings.rotate = rotate;
        settings.flip = flip;
        std::string text;
        const auto result = fx::Process(source, settings);
        for (std::size_t i = 0; i < result.image.rgba8.size(); i += 4) text += static_cast<char>('0' + result.image.rgba8[i]);
        return text;
    };
    using F = fx::Flip;
    Check(order(0, F::none) == "123456" && order(90, F::none) == "415263" && order(180, F::none) == "654321" && order(270, F::none) == "362514", "rotation");
    Check(order(0, F::horizontal) == "321654" && order(0, F::vertical) == "456123", "mirroring");
    Check(order(90, F::horizontal) == "142536" && order(90, F::vertical) == "635241", "the flip is not applied after the rotation");
    for (const auto& [w, h] : {std::pair{1u, 1u}, {1u, 9u}, {9u, 1u}, {13u, 7u}}) {
        const auto noise = Noise(w, h, false);
        for (const std::uint32_t angle : {90u, 180u, 270u}) {
            fx::Settings there, back;
            there.rotate = angle;
            back.rotate = 360 - angle;
            Check(fx::Process(fx::Process(noise, there).image, back).image.rgba8 == noise.rgba8, "rotation is not reversible");
        }
        for (const auto flip : {F::horizontal, F::vertical}) {
            fx::Settings settings;
            settings.flip = flip;
            Check(fx::Process(fx::Process(noise, settings).image, settings).image.rgba8 == noise.rgba8, "mirroring is not reversible");
        }
    }
}

void Sizes() {
    struct Case { std::uint32_t w, h, width, height; fx::Fit fit; std::uint32_t outWidth, outHeight, columns, rows; };
    using enum fx::Fit;
    for (const auto& t : std::initializer_list<Case>{
             {400, 300, 200, 0, contain, 200, 150, 0, 0}, {400, 300, 0, 150, contain, 200, 150, 0, 0},
             {3, 2, 0, 1, contain, 2, 1, 0, 0}, {5, 2, 1, 0, contain, 1, 1, 0, 0}, {16384, 1, 16, 0, contain, 16, 1, 0, 0},
             {400, 300, 100, 100, contain, 100, 75, 0, 0}, {300, 400, 100, 100, contain, 75, 100, 0, 0}, {10, 10, 640, 480, contain, 480, 480, 0, 0},
             {400, 300, 100, 100, stretch, 100, 100, 0, 0}, {400, 300, 100, 100, cover, 100, 100, 100, 0}, {300, 400, 100, 100, cover, 100, 100, 0, 100},
             {400, 300, 200, 150, cover, 200, 150, 0, 0}, {7, 3, 5, 3, cover, 5, 3, 2, 0}, {7, 3, 3, 2, cover, 3, 2, 3, 0}}) {
        const auto plan = fx::PlanResize(t.w, t.h, To(t.width, t.height, t.fit));
        Check(plan.error == fx::Error::none && plan.width == t.outWidth && plan.height == t.outHeight && plan.croppedColumns == t.columns && plan.croppedRows == t.rows,
            "wrong size for " + Size(t.w, t.h) + " to " + Size(t.width, t.height) + ": " + Size(plan.width, plan.height));
    }
    // Rotation happens first, so width names the finished width.
    auto settings = To(20, 0);
    settings.rotate = 90;
    const auto result = fx::Process(Noise(40, 10, true), settings);
    Check(result && result.fromWidth == 10 && result.fromHeight == 40 && result.image.width == 20 && result.image.height == 80, "size after rotation");
}

void Limits() {
    using E = fx::Error;
    Check(fx::PlanResize(1, 1, To(16384, 0)).error == E::pixel_limit, "16384 x 16384 exceeds the default pixel limit");
    Check(fx::PlanResize(2, 1, To(16384, 0)).error == E::none, "16384 x 8192 is admitted");
    Check(fx::PlanResize(1, 2, To(8193, 0)).error == E::dimension_limit, "derived height above the limit accepted");
    Check(fx::PlanResize(2, 1, To(0, 8193)).error == E::dimension_limit, "derived width above the limit accepted");
    Check(fx::PlanResize(1, 1, To(16385, 1)).error == E::dimension_limit, "width above the limit accepted");
    Check(fx::PlanResize(262144, 1, To(1, 1)).error == E::none && fx::PlanResize(262145, 1, To(1, 1)).error == E::source_dimension_limit
        && fx::PlanResize(1, 262145, To(1, 1)).error == E::source_dimension_limit, "source dimension limit");
    Check(fx::PlanResize(0xffffffffu, 0xffffffffu, {}).error == E::pixel_limit, "huge declared size accepted");
    fx::Limits limits;
    limits.maximumPixels = 600;
    Check(bool(fx::Process(Noise(4, 4, true), To(30, 20), limits)), "output at the pixel limit rejected");
    limits.maximumPixels = 599;
    Check(fx::Process(Noise(4, 4, true), To(30, 20), limits).error == E::pixel_limit, "output above the pixel limit accepted");
    limits.maximumPixels = 15;
    fx::Settings grey;
    grey.grayscale = true;
    Check(fx::Process(Noise(4, 4, true), grey, limits).error == E::pixel_limit, "an unresized output escapes the pixel limit");
    limits = {};
    limits.maximumDimension = 9;
    Check(bool(fx::Process(Noise(4, 4, true), To(9, 9), limits)) && fx::Process(Noise(4, 4, true), To(10, 9), limits).error == E::dimension_limit, "dimension limit");

    auto broken = Noise(4, 4, true);
    broken.rgba8.pop_back();
    Check(fx::Process(broken, grey).error == E::invalid_image && fx::Process(broken, grey).image.rgba8.empty(), "short pixels accepted");
    broken.rgba8.resize(68);
    Check(fx::Process(broken, grey).error == E::invalid_image, "long pixels accepted");
    Check(fx::Process(Image{}, grey).error == E::invalid_image, "empty image accepted");
    broken = Noise(4, 4, true);
    broken.embeddedJpeg.resize(1);
    Check(fx::Process(broken, grey).error == E::invalid_image, "undecoded JPEG payload accepted");
    fx::Settings bad;
    bad.rotate = 45;
    Check(fx::Process(Noise(4, 4, true), bad).error == E::invalid_settings, "45 degrees accepted");
    bad = {};
    bad.background = 0x1000000;
    Check(fx::Process(Noise(4, 4, true), bad).error == E::invalid_settings, "25-bit colour accepted");
    for (std::uint32_t e = 0; e <= static_cast<std::uint32_t>(E::allocation_failed); ++e)
        Check(fx::ErrorCode(static_cast<E>(e)) != "unknown" && fx::ErrorMessage(static_cast<E>(e)).ends_with('.'), "error text");
}

void Resampling() {
    // Every code value survives any constant resize, opaque or not.
    for (unsigned v = 0; v < 256; ++v)
        for (const auto filter : everyFilter)
            for (const auto alpha : {255, 128, 1}) {
                const auto code = static_cast<std::uint8_t>(v);
                const auto source = Solid(5, 4, code, static_cast<std::uint8_t>(255 - v), 7, static_cast<std::uint8_t>(alpha));
                for (const auto& [w, h] : {std::pair{3u, 7u}, {11u, 2u}}) {
                    const auto result = fx::Process(source, To(w, h, fx::Fit::stretch, filter));
                    Check(result.image.rgba8 == Solid(w, h, code, static_cast<std::uint8_t>(255 - v), 7, static_cast<std::uint8_t>(alpha)).rgba8, "a constant picture changed");
                }
            }
    // Linear light: black and white average to 188, not 128.
    auto two = Make(2, 1, {0, 0, 0, 255, 255, 255, 255, 255});
    Check(fx::Process(two, To(1, 1, fx::Fit::stretch, fx::ResizeFilter::box)).image.rgba8 == Pixels{188, 188, 188, 255}, "the average is not in linear light");
    // Premultiplied: the colour of invisible pixels never bleeds.
    two = Make(2, 1, {255, 0, 0, 255, 0, 255, 0, 0});
    Check(fx::Process(two, To(1, 1, fx::Fit::stretch, fx::ResizeFilter::box)).image.rgba8 == Pixels{255, 0, 0, 128}, "hidden colour bleeds");
    // One colour under any alpha stays that colour, also where Lanczos overshoots an alpha edge.
    auto shape = Solid(24, 24, 120, 90, 60, 0);
    for (std::uint32_t y = 6; y < 18; ++y)
        for (std::uint32_t x = 6; x < 18; ++x) shape.rgba8[(y * 24 + x) * 4 + 3] = 255;
    for (const auto filter : everyFilter)
        for (const auto& [w, h] : {std::pair{61u, 53u}, {17u, 11u}}) {
            const auto result = fx::Process(shape, To(w, h, fx::Fit::stretch, filter));
            for (std::size_t i = 0; i < result.image.rgba8.size(); i += 4) {
                const auto* pixel = &result.image.rgba8[i];
                Check(!pixel[3] || (pixel[0] == 120 && pixel[1] == 90 && pixel[2] == 60), "an alpha edge changes the colour next to it");
            }
        }
    // Nearest keeps source pixels whole, including hidden colour; an integer enlargement repeats them.
    const auto noise = Noise(5, 3, false);
    const auto larger = fx::Process(noise, To(15, 6, fx::Fit::stretch, fx::ResizeFilter::nearest));
    for (std::uint32_t y = 0; y < 6; ++y)
        for (std::uint32_t x = 0; x < 15; ++x)
            Check(!std::memcmp(&larger.image.rgba8[(y * 15 + x) * 4], &noise.rgba8[(y / 2 * 5 + x / 3) * 4], 4), "nearest enlargement");
    // The current size is an exact copy with every filter, hidden colour included.
    for (const auto filter : everyFilter) {
        const auto same = fx::Process(noise, To(5, 0, fx::Fit::contain, filter));
        Check(same && same.image.rgba8 == noise.rgba8 && !same.resampled && !same.lossy(), "a resize to the same size is not exact");
    }
    // A cover crop at full scale cuts whole pixels, also when the excess is odd.
    const auto wide = Noise(8, 3, true);
    for (const auto filter : everyFilter) {
        const auto cut = fx::Process(wide, To(5, 3, fx::Fit::cover, filter));
        for (std::uint32_t y = 0; y < 3; ++y)
            Check(!std::memcmp(&cut.image.rgba8[y * 5 * 4], &wide.rgba8[(y * 8 + 1) * 4], 20), "an unscaled crop is not exact");
        Check(cut.croppedColumns == 3 && cut.lossy(), "crop report");
    }
    // One unscaled axis stays sharp while the other is resampled.
    const auto columns = fx::Process(two, To(2, 5));
    Check(columns.image.rgba8[0] == 255 && columns.image.rgba8[3] == 255 && columns.image.rgba8[7] == 0, "an unscaled axis is blurred");
    // Extreme shapes in both pass orders.
    for (const auto filter : everyFilter) {
        const auto thin = fx::Process(Solid(1, 200000, 9, 8, 7, 200), To(16384, 1, fx::Fit::stretch, filter));
        const auto flat = fx::Process(Solid(200000, 1, 9, 8, 7, 200), To(1, 16384, fx::Fit::stretch, filter));
        Check(thin && flat && thin.image.rgba8 == Solid(16384, 1, 9, 8, 7, 200).rgba8 && flat.image.rgba8 == Solid(1, 16384, 9, 8, 7, 200).rgba8, "extreme shapes");
    }
}

void Colour() {
    fx::Settings settings;
    settings.background = 0x0a64c8;
    for (unsigned a = 0; a < 256; ++a) {
        const auto result = fx::Process(Solid(1, 1, 200, 100, 0, static_cast<std::uint8_t>(a)), settings);
        const auto mix = [&](unsigned c, unsigned b) { return static_cast<std::uint8_t>((c * a + b * (255 - a) + 127) / 255); };
        Check(result.image.rgba8 == Pixels{mix(200, 10), mix(100, 100), mix(0, 200), 255} && result.alphaFlattened == (a != 255), "flattening");
    }
    settings = {};
    settings.grayscale = true;
    Pixels ramp;
    for (unsigned v = 0; v < 256; ++v) {
        const auto code = static_cast<std::uint8_t>(v);
        ramp.insert(ramp.end(), {code, code, code, static_cast<std::uint8_t>(255 - v)});
    }
    const auto grey = fx::Process(Make(256, 1, ramp), settings);
    Check(grey.image.rgba8 == ramp && !grey.colourRemoved && !grey.lossy(), "grey values changed");
    // Rec. 709 luminance of the primaries, encoded: 0.2126 -> 127, 0.7152 -> 220, 0.0722 -> 76.
    const auto primaries = fx::Process(Make(3, 1, {255, 0, 0, 255, 0, 255, 0, 9, 0, 0, 255, 0}), settings);
    Check(primaries.image.rgba8 == Pixels{127, 127, 127, 255, 220, 220, 220, 9, 76, 76, 76, 0} && primaries.colourRemoved, "luminance");
    // Grayscale comes last, so a coloured background turns grey too.
    settings.background = 0xff0000;
    Check(fx::Process(Solid(1, 1, 0, 0, 0, 0), settings).image.rgba8 == Pixels{127, 127, 127, 255}, "order of flattening and grayscale");
    // Model metadata: counts stay, a sprite offset survives only an unchanged geometry.
    auto sprite = Noise(4, 4, false);
    sprite.offsetX = -3;
    sprite.frameCount = 5;
    sprite.sourceBitsPerChannel = 16;
    const auto kept = fx::Process(sprite, settings);
    settings.rotate = 90;
    const auto dropped = fx::Process(sprite, settings);
    Check(kept.image.offsetX == -3 && !kept.offsetDropped && kept.image.frameCount == 5 && kept.image.sourceBitsPerChannel == 16
        && dropped.image.offsetX == 0 && dropped.offsetDropped, "metadata");
}

// Seeded random sizes and settings: the promised size, no crash, same bytes twice.
void Sweep() {
    Random random{2024};
    for (int round = 0; round < 4000; ++round) {
        const auto source = Noise(1 + random.below(40), 1 + random.below(40), random.below(2) == 0, random());
        auto settings = To(random.below(70), random.below(70), static_cast<fx::Fit>(random.below(3)), static_cast<fx::ResizeFilter>(random.below(4)));
        settings.rotate = random.below(4) * 90;
        settings.flip = static_cast<fx::Flip>(random.below(3));
        if (random.below(3) == 0) settings.background = random() & 0xffffff;
        settings.grayscale = random.below(3) == 0;
        const auto result = fx::Process(source, settings);
        const auto label = "round " + std::to_string(round);
        Check(bool(result) && result.image.rgba8.size() == std::size_t(result.image.width) * result.image.height * 4, label);
        if (settings.width && settings.height)
            Check(settings.fit == fx::Fit::contain ? result.image.width <= settings.width && result.image.height <= settings.height
                && (result.image.width == settings.width || result.image.height == settings.height)
                : result.image.width == settings.width && result.image.height == settings.height, label + " size");
        Check(fx::Process(source, settings).image.rgba8 == result.image.rgba8, label + " is not deterministic");
        if (settings.background)
            for (std::size_t i = 3; i < result.image.rgba8.size(); i += 4) Check(result.image.rgba8[i] == 255, label + " is not opaque");
    }
}

// Test-only container (PAM, P7 RGB_ALPHA) so that the filter runs on real registry routes.
std::string PamHeader(std::uint32_t w, std::uint32_t h) {
    return "P7\nWIDTH " + std::to_string(w) + "\nHEIGHT " + std::to_string(h) + "\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n";
}
std::vector<std::byte> Pam(const Image& image) {
    const auto header = PamHeader(image.width, image.height);
    std::vector<std::byte> out(header.size() + image.rgba8.size());
    std::memcpy(out.data(), header.data(), header.size());
    std::memcpy(out.data() + header.size(), image.rgba8.data(), image.rgba8.size());
    return out;
}
void AddPam(registry::Registry& formats) {
    formats.addFormat({"pam", "PAM", "image", {"pam"}, "image/x-portable-arbitrarymap", {}});
    formats.addDecoder({"pam", "image", {}, [](registry::Bytes bytes, const registry::Options&, const registry::Limits&) {
        const std::string head(reinterpret_cast<const char*>(bytes.data()), std::min<std::size_t>(bytes.size(), 128));
        unsigned w = 0, h = 0;
        if (std::sscanf(head.c_str(), "P7 WIDTH %8u HEIGHT %8u", &w, &h) != 2 || !w || !h || !head.starts_with(PamHeader(w, h))
            || bytes.size() != PamHeader(w, h).size() + std::uint64_t(w) * h * 4) return registry::DecodeFailure("invalid_header", "Not this PAM.");
        Image image = Make(w, h, Pixels(std::size_t(w) * h * 4));
        std::memcpy(image.rgba8.data(), bytes.data() + PamHeader(w, h).size(), image.rgba8.size());
        registry::Decoded result;
        result.model = registry::MakeModel("image", std::move(image));
        return result;
    }, {}});
    formats.addEncoder({"pam", "image", {}, [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded result;
        result.bytes = Pam(registry::ModelAs<Image>(model));
        return result;
    }, {}, false});
}
registry::Options Set(std::initializer_list<std::pair<std::string, std::string>> values) {
    registry::Options options;
    for (const auto& [name, value] : values) options.set(name, value);
    return options;
}
void Registry() {
    registry::Registry formats;
    arken_fmt_imagefx_register(formats);
    Check(formats.formats().empty() && formats.samples().empty() && formats.filters().size() == 1 && formats.filters()[0].options.size() == 8, "registration");
    AddPam(formats);
    const auto source = Noise(12, 8, false);
    const auto bytes = Pam(source);
    const auto run = [&](std::initializer_list<std::pair<std::string, std::string>> values, const registry::Limits& limits = {}) {
        return formats.convert("pam", "pam", bytes, Set(values), limits);
    };
    const auto has = [](const registry::Registry::Conversion& result, const std::string& name, const std::string& value) {
        return std::find(result.report.begin(), result.report.end(), std::pair{name, value}) != result.report.end();
    };
    const auto plain = run({});
    Check(plain && plain.bytes == bytes && plain.route == "decode:image:encode", "the filter runs without being asked");

    auto result = run({{"width", "6"}});
    Check(result && result.route == "decode:image:filter:encode" && result.bytes == Pam(fx::Process(source, To(6, 0)).image) && has(result, "resized_from", "12x8")
        && has(result, "resized_to", "6x4") && has(result, "resize_filter", "lanczos3") && has(result, "lossy_output", "true"), "width route");
    result = run({{"width", "6"}, {"height", "6"}, {"fit", "cover"}, {"resize_filter", "box"}, {"background", "#FFffff"}});
    auto settings = To(6, 6, fx::Fit::cover, fx::ResizeFilter::box);
    settings.background = 0xffffff;
    Check(result && result.bytes == Pam(fx::Process(source, settings).image) && has(result, "cropped_source_columns", "4") && has(result, "background_flattened", "true"), "cover route");
    result = run({{"rotate", "90"}, {"flip", "vertical"}});
    settings = {};
    settings.rotate = 90;
    settings.flip = fx::Flip::vertical;
    Check(result && result.bytes == Pam(fx::Process(source, settings).image) && has(result, "rotated_clockwise", "90") && has(result, "flipped", "vertical")
        && !has(result, "lossy_output", "true") && !result.lossy, "rotation route");
    result = run({{"rotate", "0"}, {"grayscale", "false"}, {"width", "12"}});
    Check(result && result.bytes == bytes && !has(result, "lossy_output", "true") && has(result, "resized_to", "12x8"), "a request for the present state changes the picture");
    result = run({{"grayscale", "true"}});
    Check(result && has(result, "colour_removed", "true") && has(result, "lossy_output", "true"), "grayscale route");

    // Each documented value alone is accepted or refused as invalid_options, never anything else.
    for (const auto& [name, value] : std::initializer_list<std::pair<std::string, std::string>>{
             {"width", "0"}, {"width", "16385"}, {"width", "-1"}, {"width", "1.5"}, {"width", ""}, {"height", "0"}, {"height", "16385"}, {"height", "tall"},
             {"fit", "contain"}, {"fit", "fill"}, {"resize_filter", "box"}, {"resize_filter", "cubic"}, {"rotate", "45"}, {"rotate", "-90"}, {"rotate", "360"},
             {"flip", "both"}, {"flip", ""}, {"background", "white"}, {"background", "#fff"}, {"background", "#12345g"}, {"background", "#-12345"},
             {"background", "#0x1234"}, {"background", "1234567"}, {"background", "#ffffff00"}, {"background", ""}, {"grayscale", "1"}, {"sharpen", "1"}}) {
        const auto refused = run({{name, value}});
        Check(!refused && refused.failure->code == "invalid_options" && !refused.failure->message.empty(), "accepted " + name + "=" + value);
    }
    Check(run({{"width", "5"}, {"fit", "cover"}}).failure->code == "invalid_options", "fit without both sizes accepted");
    registry::Limits limits;
    limits.maximumModelBytes = 24 * 16 * 4;
    Check(bool(run({{"width", "24"}}, limits)) && run({{"width", "25"}}, limits).failure->code == "pixel_limit", "the model limit does not bound the output");
    Check(run({{"width", "16384"}, {"height", "1"}, {"fit", "stretch"}}).failure.has_value() == false, "largest width rejected");
    Check(run({{"width", "1"}, {"height", "16384"}, {"fit", "stretch"}}).failure.has_value() == false, "largest height rejected");

    // Truncated and altered sources fail before or pass through the filter, never anything else.
    const auto options = Set({{"width", "7"}, {"rotate", "270"}, {"background", "#102030"}});
    for (std::size_t cut = 0; cut < bytes.size(); ++cut)
        Check(!formats.convert("pam", "pam", registry::Bytes(bytes).first(cut), options), "a truncated source converts");
    Random random{99};
    for (int round = 0; round < 1500; ++round) {
        auto altered = bytes;
        for (int edits = 0; edits < 3; ++edits) altered[random.below(static_cast<std::uint32_t>(altered.size()))] = std::byte(random.below(256));
        const auto converted = formats.convert("pam", "pam", altered, options);
        Check(converted ? !converted.bytes.empty() : converted.failure->code == "invalid_header", "altered source");
    }
    const auto& filter = formats.filters().front();
    Check(filter.run({"audio", nullptr}, {}, {}).failure->code == "invalid_model" && filter.run({"image", nullptr}, {}, {}).failure->code == "invalid_model", "foreign model accepted");
}

// --convert <in.pam> <out.pam> name=value...: used by tests/oracle/corpus.py, not by CTest.
int Convert(int argc, char** argv) {
    registry::Registry formats;
    arken_fmt_imagefx_register(formats);
    AddPam(formats);
    std::ifstream in(argv[2], std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(in), {}};
    registry::Options options;
    for (int i = 4; i < argc; ++i) {
        const std::string text = argv[i];
        const auto at = text.find('=');
        if (at == std::string::npos) return 2;
        options.set(text.substr(0, at), text.substr(at + 1));
    }
    const auto result = formats.convert("pam", "pam", std::as_bytes(std::span(bytes)), options, {1u << 30, 1u << 30, 1u << 30, 1});
    if (!result) {
        std::fprintf(stderr, "%s: %s\n", result.failure->code.c_str(), result.failure->message.c_str());
        return 1;
    }
    std::ofstream(argv[3], std::ios::binary).write(reinterpret_cast<const char*>(result.bytes.data()), static_cast<std::streamsize>(result.bytes.size()));
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(fx::revision).c_str());
            return 0;
        }
    if (argc >= 4 && !std::strcmp(argv[1], "--convert")) return Convert(argc, argv);
    try {
        Oracle();
        Orientation();
        Sizes();
        Limits();
        Resampling();
        Colour();
        Sweep();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Image processing checks passed: %u\n", checks);
    return 0;
}
