#include "arken_fmt_gifw_v1/gifw.hpp"
#include "strict_gif.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>

namespace {
namespace gifw = arken::fmt::gifw;
namespace image = arken::image::v1;
namespace registry = arken::file_conversion::v1::registry;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
struct Random {
    std::uint32_t state = 2463534242u;
    std::uint32_t operator()() { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; }
    std::uint32_t Below(std::uint32_t n) { return (*this)() % n; }
};
image::Image Blank(std::uint32_t width, std::uint32_t height) {
    image::Image result;
    result.width = width; result.height = height;
    result.rgba8.assign(std::size_t(width) * height * 4, 255);
    return result;
}
void Set(image::Image& target, std::size_t pixel, std::uint32_t rgb, std::uint32_t alpha = 255) {
    for (std::size_t c = 0; c < 3; ++c) target.rgba8[pixel * 4 + c] = static_cast<std::uint8_t>(rgb >> (16 - 8 * c));
    target.rgba8[pixel * 4 + 3] = static_cast<std::uint8_t>(alpha);
}
image::Image Smooth(std::uint32_t width, std::uint32_t height) {
    auto result = Blank(width, height);
    for (std::uint32_t y = 0; y < height; ++y)
        for (std::uint32_t x = 0; x < width; ++x)
            Set(result, std::size_t(y) * width + x, ((x * 255 / width) << 16) | ((y * 255 / height) << 8) | ((x + y) * 255 / (width + height)));
    return result;
}
// What the output must decode to: the threshold rule applied, hidden colours black.
std::vector<std::uint8_t> Expected(const image::Image& source, std::uint32_t threshold = 128) {
    auto rgba = source.rgba8;
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        if (rgba[i + 3] >= threshold) rgba[i + 3] = 255;
        else rgba[i] = rgba[i + 1] = rgba[i + 2] = rgba[i + 3] = 0;
    }
    return rgba;
}
double Psnr(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
    double sum = 0, count = 0;
    for (std::size_t i = 0; i < a.size(); i += 4) {
        if (!a[i + 3]) continue;
        for (std::size_t c = 0; c < 3; ++c) { const double d = double(a[i + c]) - b[i + c]; sum += d * d; ++count; }
    }
    return sum == 0 ? 99 : 10 * std::log10(255.0 * 255.0 * count / sum);
}
std::string Value(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report) if (key == name) return value;
    return "(absent)";
}
// Both decoders must agree; returns the strict reading.
strict_gif::Picture Read(const gifw::EncodeResult& encoded, bool codec = true) {
    Check(bool(encoded), "encode failed: " + std::string(gifw::ErrorCode(encoded.error)));
    auto picture = strict_gif::Read(encoded.bytes);
    Check((picture.transparentIndex >= 0) == encoded.transparent, "graphic control extension does not match transparency");
    if (codec) {
        const auto decoded = image::DecodeImage(image::Format::gif, encoded.bytes);
        Check(bool(decoded), "image capsule rejected the output");
        Check(decoded.image.width == picture.width && decoded.image.height == picture.height && decoded.image.frameCount == 1
            && decoded.image.rgba8 == picture.rgba, "image capsule decoded different pixels");
    }
    return picture;
}
void Exact(const image::Image& source, const gifw::Options& options = {}) {
    const auto encoded = gifw::Encode(source, options);
    const auto picture = Read(encoded, source.width <= 8192 && source.height <= 8192);
    Check(!encoded.quantized && encoded.colorsBefore == encoded.colorsAfter, "exact image was quantised");
    Check(picture.rgba == Expected(source, options.alphaThreshold), "exact pixels changed");
    Check(gifw::Encode(source, options).bytes == encoded.bytes, "encoding is not deterministic");
}
void ExactPalettes() {
    Random random;
    for (const std::uint32_t colours : {1u, 2u, 3u, 4u, 5u, 8u, 9u, 16u, 17u, 32u, 33u, 64u, 65u, 128u, 129u, 255u, 256u}) {
        std::set<std::uint32_t> chosen{0x000000u};
        while (chosen.size() < colours) chosen.insert(random() & 0xffffffu);
        const std::vector<std::uint32_t> palette(chosen.begin(), chosen.end());
        for (const bool noisy : {false, true}) {
            auto source = Blank(97, 61);
            for (std::uint32_t i = 0; i < 97u * 61u; ++i)
                Set(source, i, palette[i < colours ? i : noisy ? random.Below(colours) : (i / 40) % colours]);
            Exact(source);
            const auto encoded = gifw::Encode(source);
            Check(encoded.colorsBefore == colours && !encoded.transparent && !encoded.lossy(), "opaque counts are wrong");
            Check(strict_gif::Read(encoded.bytes).tableSize == std::max(2u, colours <= 1 ? 2u : 1u << (32 - __builtin_clz(colours - 1))), "table size is not minimal");
            // The same colours with holes: 255 opaque colours are the most that stay exact.
            for (std::size_t hole = colours; hole < 97u * 61u; hole += 7) source.rgba8[hole * 4 + 3] = 0;
            const auto holes = gifw::Encode(source);
            if (colours < 256) { Exact(source); Check(holes.transparent && !holes.lossy(), "transparent image reported lossy"); }
            else {
                Check(holes.quantized && holes.colorsAfter == 255 && holes.colorsBefore == 256, "256 colours and transparency not reduced to 255");
                Read(holes);
            }
        }
    }
}
void ShapesAndTableResets() {
    Random random;
    for (std::uint32_t width = 1; width <= 18; ++width)
        for (std::uint32_t height = 1; height <= 18; ++height) {
            auto source = Blank(width, height);
            for (std::size_t i = 0; i < std::size_t(width) * height; ++i) Set(source, i, random.Below(3) * 0x7f0f01u, random.Below(8) ? 255 : 0);
            Exact(source);
        }
    // Every length across several table fills, for each code size, so that the end code meets
    // each width change and each clear.
    for (const std::uint32_t colours : {2u, 4u, 8u, 16u, 32u, 64u, 128u, 256u}) {
        auto big = Blank(9000, 1);
        for (std::size_t i = 0; i < 9000; ++i) Set(big, i, (i < colours ? static_cast<std::uint32_t>(i) : random.Below(colours)) * 0x010101u);
        for (std::uint32_t length = colours; length <= 9000; length += length < 300 ? 1 : 53) {
            auto part = Blank(length, 1);
            std::copy_n(big.rgba8.begin(), part.rgba8.size(), part.rgba8.begin());
            const auto encoded = gifw::Encode(part);
            Check(bool(encoded) && strict_gif::Read(encoded.bytes).rgba == part.rgba8, "a run length changed pixels");
        }
    }
    auto noise = Blank(640, 480);
    for (std::size_t i = 0; i < 640u * 480u; ++i) Set(noise, i, random.Below(256) * 0x010101u);
    Exact(noise);
    const auto picture = strict_gif::Read(gifw::Encode(noise).bytes);
    Check(picture.clears > 10 && picture.maximumWidth == 12, "noise did not exercise table resets");
    auto flat = Blank(3000, 2000); // long runs: code == next in the decoder
    Exact(flat);
    Check(gifw::Encode(flat).bytes.size() < 20000, "flat image is not compressed");
}
void Alpha() {
    auto source = Blank(256, 1);
    for (std::uint32_t i = 0; i < 256; ++i) Set(source, i, 0x204060, i);
    for (const std::uint32_t threshold : {0u, 1u, 2u, 127u, 128u, 254u, 255u}) {
        gifw::Options options; options.alphaThreshold = threshold;
        Exact(source, options);
        const auto encoded = gifw::Encode(source, options);
        const std::uint32_t changed = threshold ? 254 : 255; // at 0 even invisible pixels become opaque
        Check(encoded.transparentPixels == threshold && encoded.alphaThresholded == changed && encoded.lossy()
            && encoded.transparentRgbDropped == threshold && encoded.transparent == (threshold != 0), "alpha counts are wrong");
    }
    auto hidden = Blank(5, 5);
    for (std::size_t i = 0; i < 25; ++i) Set(hidden, i, 0xff00ffu + static_cast<std::uint32_t>(i) * 256, 0);
    Exact(hidden);
    const auto encoded = gifw::Encode(hidden);
    Check(encoded.colorsBefore == 0 && encoded.colorsAfter == 0 && encoded.transparentPixels == 25 && !encoded.lossy()
        && encoded.transparentRgbDropped == 25, "invisible image counts are wrong");
    // An opaque black pixel stays distinct from the black transparent entry.
    auto black = Blank(2, 1);
    Set(black, 0, 0); Set(black, 1, 0, 0);
    Exact(black);
}
void Quantisation() {
    const auto smooth = Smooth(400, 300);
    struct Bound { std::uint32_t colours; double plain, dithered; };
    for (const auto& bound : {Bound{256, 33.5, 31}, Bound{128, 30.5, 28}, Bound{64, 27.5, 25}, Bound{16, 21.5, 19}, Bound{2, 11, 9}})
        for (const bool dither : {false, true}) {
            gifw::Options options; options.colors = bound.colours; options.dither = dither;
            const auto encoded = gifw::Encode(smooth, options);
            const auto picture = Read(encoded);
            Check(encoded.quantized && encoded.lossy() && encoded.dithered == dither && encoded.colorsAfter <= bound.colours
                && encoded.colorsAfter >= bound.colours * 3 / 4 && picture.tableSize <= bound.colours && encoded.colorsBefore > 256, "quantised report is wrong");
            const double psnr = Psnr(smooth.rgba8, picture.rgba);
            Check(psnr >= (dither ? bound.dithered : bound.plain), "PSNR bound missed at " + std::to_string(bound.colours) + ": " + std::to_string(psnr));
            Check(gifw::Encode(smooth, options).bytes == encoded.bytes, "quantisation is not deterministic");
        }
    // Dithering keeps the mean of a flat area that the palette cannot represent.
    auto ramp = Blank(256, 64);
    for (std::size_t i = 0; i < 256u * 64u; ++i) Set(ramp, i, static_cast<std::uint32_t>(i % 256) * 0x010101u);
    gifw::Options two; two.colors = 2; two.dither = true;
    const auto dithered = Read(gifw::Encode(ramp, two));
    for (std::uint32_t band = 96; band < 160; band += 16) {
        double sum = 0;
        for (std::size_t y = 0; y < 64; ++y) for (std::size_t x = band; x < band + 16; ++x) sum += dithered.rgba[(y * 256 + x) * 4];
        Check(std::abs(sum / 1024 - (band + 7.5)) < 4, "dithering changed the local mean");
    }
    // The palette budget includes the transparent index.
    auto holes = smooth;
    for (std::size_t i = 0; i < 400u * 300u; i += 3) holes.rgba8[i * 4 + 3] = static_cast<std::uint8_t>(i % 128);
    for (const std::uint32_t colours : {2u, 3u, 16u, 256u})
        for (const bool dither : {false, true}) {
            gifw::Options options; options.colors = colours; options.dither = dither;
            const auto encoded = gifw::Encode(holes, options);
            const auto picture = Read(encoded);
            const auto expected = Expected(holes);
            bool same = true;
            for (std::size_t i = 3; i < expected.size(); i += 4) same = same && expected[i] == picture.rgba[i];
            Check(same && encoded.colorsAfter < colours, "transparency moved during quantisation");
        }
    // 257 colours is the first count that needs reducing; `colors` moves that boundary.
    auto edge = Blank(257, 1);
    for (std::uint32_t i = 0; i < 257; ++i) Set(edge, i, i * 97);
    const auto reduced = gifw::Encode(edge);
    Check(reduced.quantized && reduced.colorsBefore == 257 && reduced.colorsAfter == 256, "257 colours not reduced to 256");
    auto ten = Blank(10, 1);
    for (std::uint32_t i = 0; i < 10; ++i) Set(ten, i, i * 0x191919u);
    gifw::Options options; options.colors = 10;
    Exact(ten, options);
    options.colors = 9;
    Check(gifw::Encode(ten, options).quantized, "colors option ignored");
    // Rare but extreme colours beside a dominant one must not collapse the palette.
    auto spots = Blank(400, 400);
    for (std::uint32_t i = 0; i < 400; ++i) Set(spots, i * 401u, (i * 0x9e3779b1u) >> 8);
    const auto spotted = gifw::Encode(spots);
    Check(spotted.colorsAfter > 250 && Psnr(spots.rgba8, Read(spotted).rgba) > 40, "rare colours collapsed");
    // More distinct colours than individually weighed points.
    auto every = Blank(1024, 600);
    for (std::uint32_t i = 0; i < 1024u * 600u; ++i) Set(every, i, (i * 2654435761u) >> 8);
    const auto many = gifw::Encode(every);
    Check(many.colorsBefore > 262144 && many.colorsAfter > 240 && Psnr(every.rgba8, Read(many).rgba) > 23, "large colour sets quantise badly");
}
void Rejections() {
    const auto code = [](const image::Image& source, const gifw::Options& options = {}, const gifw::Limits& limits = {}) {
        const auto encoded = gifw::Encode(source, options, limits);
        Check(bool(encoded) || encoded.bytes.empty(), "failure carried bytes");
        return encoded.error;
    };
    image::Image empty;
    Check(code(empty) == gifw::Error::invalid_image, "empty image accepted");
    empty.embeddedJpeg.resize(4);
    Check(code(empty) == gifw::Error::unsupported_content, "embedded JPEG accepted");
    auto source = Blank(4, 4);
    source.rgba8.pop_back();
    Check(code(source) == gifw::Error::invalid_image, "short pixels accepted");
    source.rgba8.resize(65);
    Check(code(source) == gifw::Error::invalid_image, "long pixels accepted");
    source = Blank(4, 4); source.width = 0;
    Check(code(source) == gifw::Error::invalid_image, "zero width accepted");
    for (const bool wide : {false, true}) {
        const auto make = [&](std::uint32_t side) { return wide ? Blank(side, 1) : Blank(1, side); };
        auto edge = make(65535);
        for (std::size_t i = 0; i < 65535; ++i) Set(edge, i, static_cast<std::uint32_t>(i % 200) * 0x010101u);
        Exact(edge);
        Check(code(make(65536)) == gifw::Error::dimension_limit, "65536 accepted");
    }
    source = Blank(0xffffffffu, 0); source.height = 0xffffffffu;
    Check(code(source) == gifw::Error::dimension_limit, "overflowing dimensions accepted");
    source = Blank(8, 8);
    for (std::size_t i = 0; i < 64; ++i) Set(source, i, static_cast<std::uint32_t>(i) * 0x030201u);
    gifw::Limits limits; limits.maximumPixels = 64;
    Check(code(source, {}, limits) == gifw::Error::none, "pixel limit too tight");
    limits.maximumPixels = 63;
    Check(code(source, {}, limits) == gifw::Error::pixel_limit, "pixel limit ignored");
    const auto full = gifw::Encode(source).bytes;
    for (std::size_t size = 0; size < full.size(); ++size) {
        limits = {}; limits.maximumOutputBytes = size;
        Check(code(source, {}, limits) == gifw::Error::output_limit, "output limit ignored");
    }
    limits.maximumOutputBytes = full.size();
    Check(gifw::Encode(source, {}, limits).bytes == full, "output limit off by one");
    for (const std::uint32_t colours : {0u, 1u, 257u, 0xffffffffu}) {
        gifw::Options options; options.colors = colours;
        Check(code(source, options) == gifw::Error::invalid_options, "colors out of range accepted");
    }
    gifw::Options options; options.alphaThreshold = 256;
    Check(code(source, options) == gifw::Error::invalid_options, "alpha threshold out of range accepted");
    for (std::uint32_t i = 0; i <= static_cast<std::uint32_t>(gifw::Error::allocation_failed); ++i)
        Check(gifw::ErrorCode(gifw::Error(i)) != "unknown" && !gifw::ErrorMessage(gifw::Error(i)).empty(), "error text missing");
}
void SeededImages() {
    Random random;
    for (unsigned round = 0; round < 800; ++round) {
        auto source = Blank(1 + random.Below(70), 1 + random.Below(70));
        const std::uint32_t mask = std::uint32_t(0xff) >> random.Below(8), hold = 1 + random.Below(30), alpha = random.Below(3);
        std::uint32_t colour = 0, a = 255;
        for (std::size_t i = 0; i < source.rgba8.size() / 4; ++i) {
            if (!random.Below(hold)) {
                colour = random() & (mask * 0x010101u);
                a = alpha == 0 ? 255 : alpha == 1 ? random.Below(2) * 255 : random.Below(256);
            }
            Set(source, i, colour, a);
        }
        gifw::Options options;
        options.colors = 2 + random.Below(255); options.alphaThreshold = random.Below(256); options.dither = random.Below(2);
        const auto encoded = gifw::Encode(source, options);
        const auto picture = Read(encoded);
        const auto expected = Expected(source, options.alphaThreshold);
        if (!encoded.quantized) Check(picture.rgba == expected, "seeded exact image changed");
        bool same = true;
        for (std::size_t i = 3; i < expected.size(); i += 4) same = same && expected[i] == picture.rgba[i];
        Check(same && encoded.colorsAfter + (encoded.transparent ? 1 : 0) <= options.colors, "seeded image broke the palette budget or alpha");
        // Writing the result again must reproduce it: the output is a fixed point.
        image::Image again; again.width = source.width; again.height = source.height; again.rgba8 = picture.rgba;
        const auto second = gifw::Encode(again, options.alphaThreshold ? options : gifw::Options{});
        Check(bool(second) && second.bytes == encoded.bytes && !second.lossy(), "output is not a fixed point");
    }
}
void AddStub(registry::Registry& formats) {
    registry::FormatInfo info;
    info.id = "gif"; info.name = "GIF"; info.family = "image"; info.extensions = {"gif"}; info.mediaType = "image/gif";
    formats.addFormat(std::move(info));
    info = {}; info.id = "raw"; info.name = "Test pixels"; info.family = "image"; info.extensions = {"raw"};
    formats.addFormat(std::move(info));
    registry::Decoder decoder;
    decoder.format = "gif"; decoder.model = std::string(registry::kind::image);
    decoder.run = [](registry::Bytes source, const registry::Options&, const registry::Limits&) {
        auto decoded = image::DecodeImage(image::Format::gif, source);
        if (!decoded) return registry::DecodeFailure("invalid", std::string(image::ErrorMessage(decoded.issue.code)));
        registry::Decoded result;
        result.model = registry::MakeModel(registry::kind::image, std::move(decoded.image));
        return result;
    };
    formats.addDecoder(decoder);
    decoder.format = "raw";
    decoder.run = [](registry::Bytes, const registry::Options&, const registry::Limits&) {
        auto source = Smooth(64, 64);
        source.frameCount = 3; source.directionCount = 8; source.offsetX = -4;
        for (std::size_t i = 0; i < 10; ++i) source.rgba8[i * 4 + 3] = static_cast<std::uint8_t>(i < 4 ? 0 : 200);
        registry::Decoded result;
        result.model = registry::MakeModel(registry::kind::image, std::move(source));
        return result;
    };
    formats.addDecoder(std::move(decoder));
}
void Registry() {
    registry::Registry formats;
    arken_fmt_gifw_register(formats);
    Check(formats.formats().empty() && formats.encoders().size() == 1 && formats.samples().size() == 2, "capsule must not register the gif format");
    AddStub(formats);
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert(sample.format, "gif", sample.bytes);
        Check(bool(converted) && converted.bytes == sample.bytes && converted.mediaType == "image/gif" && converted.route == "decode:image:encode",
            "sample did not round trip: " + sample.name);
        Check(Value(converted.report, "lossy_output") == "false", "sample reported lossy");
    }
    // Truncations and mutations of the samples through the whole route: failure or a valid GIF.
    Random random;
    for (const auto& sample : formats.samples()) {
        for (std::size_t cut = 0; cut < sample.bytes.size(); ++cut)
            Check(!formats.convert("gif", "gif", std::span(sample.bytes).first(cut)), "truncated sample accepted");
        for (unsigned round = 0; round < 1000; ++round) {
            auto bytes = sample.bytes;
            for (auto n = 1 + random.Below(3); n; --n) bytes[random.Below(static_cast<std::uint32_t>(bytes.size()))] = std::byte(random.Below(256));
            const auto converted = formats.convert("gif", "gif", bytes);
            if (converted) strict_gif::Read(converted.bytes);
        }
    }
    const std::vector<std::byte> any(1);
    auto converted = formats.convert("raw", "gif", any);
    Check(bool(converted) && Value(converted.report, "quantized") == "true" && Value(converted.report, "colors_after") == "255"
        && Value(converted.report, "alpha_thresholded") == "6" && Value(converted.report, "transparent_pixels") == "4"
        && Value(converted.report, "transparent_rgb_dropped") == "3"
        && Value(converted.report, "frames_not_written") == "23" && Value(converted.report, "sprite_offset_dropped") == "true"
        && Value(converted.report, "lossy_output") == "true" && std::stoul(Value(converted.report, "colors_before")) > 3000, "report is wrong");
    registry::Options options;
    options.set("colors", "16"); options.set("dither", "true"); options.set("alpha_threshold", "0");
    converted = formats.convert("raw", "gif", any, options);
    Check(bool(converted) && Value(converted.report, "colors_after") == "16" && Value(converted.report, "dithered") == "true"
        && Value(converted.report, "transparent_pixels") == "0", "options ignored");
    for (const auto& [name, value] : {std::pair{"colors", "1"}, {"colors", "257"}, {"colors", "x"}, {"alpha_threshold", "256"},
             {"alpha_threshold", "-1"}, {"dither", "yes"}, {"loop", "1"}}) {
        registry::Options bad; bad.set(name, value);
        const auto rejected = formats.convert("raw", "gif", any, bad);
        Check(!rejected && rejected.failure->code == "invalid_options", std::string("bad option accepted: ") + name);
    }
    registry::Limits limits; limits.maximumModelBytes = 64 * 64 * 4 - 1;
    Check(formats.convert("raw", "gif", any, {}, limits).failure->code == "pixel_limit", "registry model limit ignored");
    limits = {}; limits.maximumOutputBytes = 1000;
    Check(formats.convert("raw", "gif", any, {}, limits).failure->code == "output_limit", "registry output limit ignored");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(gifw::revision).c_str()); return 0; }
    try {
        ExactPalettes(); ShapesAndTableResets(); Alpha(); Quantisation(); Rejections(); SeededImages(); Registry();
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("GIF writer checks passed: %u\n", checks);
    return 0;
}
