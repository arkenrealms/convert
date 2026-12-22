#include "arken_fmt_qoi_v1/qoi.hpp"
#include "arken_fmt_qoi_v1/tests/pictures.hpp"
#include "arken_fmt_qoi_v1/tests/reference_golden.hpp"
#include <cstdio>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace qoi = arken::fmt::qoi;
namespace registry = arken::file_conversion::v1::registry;
using arken::image::v1::Image;
using qoi::Error;
using Data = std::vector<std::byte>;
using Raw = std::vector<std::uint8_t>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
Raw End() { return {0, 0, 0, 0, 0, 0, 0, 1}; }
Data File(std::uint32_t width, std::uint32_t height, std::uint8_t channels, std::uint8_t colorspace, const Raw& chunks, const Raw& end = End()) {
    Data out;
    for (const char c : {'q', 'o', 'i', 'f'}) out.push_back(static_cast<std::byte>(c));
    for (const auto side : {width, height})
        for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<std::byte>((side >> shift) & 0xff));
    out.push_back(std::byte{channels});
    out.push_back(std::byte{colorspace});
    for (const auto* part : {&chunks, &end})
        for (const auto b : *part) out.push_back(std::byte{b});
    return out;
}
void Rejects(const Data& file, Error error, const std::string& what, const qoi::Limits& limits = {}) {
    const auto decoded = qoi::Decode(file, limits);
    Check(decoded.error == error, what + ": got " + std::string(qoi::ErrorCode(decoded.error)));
    Check(decoded.image.rgba8.empty() && decoded.image.width == 0, what + ": failure carries an image");
}
void Reads(const Data& file, const Raw& rgba, const std::string& what) {
    const auto decoded = qoi::Decode(file);
    Check(bool(decoded) && decoded.image.rgba8 == rgba, what + ": " + std::string(qoi::ErrorCode(decoded.error)));
}
Image Make(std::uint32_t width, std::uint32_t height, const Raw& rgba) {
    Image image;
    image.width = width;
    image.height = height;
    image.rgba8 = rgba;
    return image;
}
void Writes(const Image& image, const Data& file, const std::string& what) {
    const auto encoded = qoi::Encode(image);
    Check(bool(encoded) && encoded.bytes == file, what + ": unexpected bytes");
    Reads(file, image.rgba8, what);
}

void ExactChunks() {
    // Each expected value is worked out by hand from the specification.
    Reads(File(1, 1, 4, 0, {0x35}), {0, 0, 0, 0}, "INDEX first: the table starts as transparent black");
    Reads(File(2, 1, 4, 0, {0xc0, 0x35}), {0, 0, 0, 255, 0, 0, 0, 255}, "a leading run enters opaque black in the table");
    Reads(File(1, 1, 4, 0, {0x40}), {254, 254, 254, 255}, "DIFF wraps below zero");
    Reads(File(2, 1, 4, 0, {0xfe, 255, 254, 255, 0x7f}), {255, 254, 255, 255, 0, 255, 0, 255}, "DIFF wraps above 255");
    Reads(File(1, 1, 4, 0, {0x80, 0x00}), {216, 224, 216, 255}, "LUMA minimum");
    Reads(File(1, 1, 4, 0, {0xbf, 0xff}), {38, 31, 38, 255}, "LUMA maximum");
    Reads(File(2, 1, 4, 0, {0xff, 1, 2, 3, 4, 0xfe, 5, 6, 7}), {1, 2, 3, 4, 5, 6, 7, 4}, "RGB keeps alpha");
    Reads(File(1, 1, 4, 0, {0x6a}), {0, 0, 0, 255}, "DIFF of zero");
    Reads(File(62, 1, 3, 0, {0xfd}), [] {
        Raw black;
        for (int i = 0; i < 62; ++i) black.insert(black.end(), {0, 0, 0, 255});
        return black;
    }(), "longest run");
    // 3-channel files are opaque; the alpha in their chunks still takes part in the table.
    const auto rgb = File(3, 1, 3, 0, {0xff, 1, 2, 3, 0, 0xc0, 0xff, 9, 9, 9, 255});
    Reads(rgb, {1, 2, 3, 255, 1, 2, 3, 255, 9, 9, 9, 255}, "alpha in a 3-channel file");
    Check(qoi::Decode(rgb).ignoredAlphaPixels == 2, "ignored alpha is not counted");
    const auto linear = qoi::Decode(File(1, 1, 3, 1, {0xfe, 188, 1, 2}));
    Check(bool(linear) && linear.colorspace == qoi::Colorspace::linear && linear.channels == 3 && linear.image.rgba8 == Raw{188, 1, 2, 255},
        "linear samples changed");

    Writes(Make(1, 1, {0, 0, 0, 255}), File(1, 1, 3, 0, {0xc0}), "opaque black");
    Writes(Make(1, 1, {0, 0, 0, 0}), File(1, 1, 4, 0, {0x00}), "transparent black");
    Writes(Make(2, 1, {1, 1, 1, 255, 0, 0, 0, 255}), File(2, 1, 3, 0, {0x7f, 0x55}), "black is not in the encoder's table at the start");
    Writes(Make(1, 1, {2, 0, 0, 255}), File(1, 1, 3, 0, {0xa0, 0xa8}), "a step of two needs LUMA");
    Writes(Make(1, 1, {254, 254, 254, 255}), File(1, 1, 3, 0, {0x40}), "smallest DIFF");
    Writes(Make(1, 1, {38, 31, 38, 255}), File(1, 1, 3, 0, {0xbf, 0xff}), "largest LUMA");
    Writes(Make(1, 1, {39, 31, 38, 255}), File(1, 1, 3, 0, {0xfe, 39, 31, 38}), "beyond LUMA red");
    Writes(Make(1, 1, {32, 32, 32, 255}), File(1, 1, 3, 0, {0xfe, 32, 32, 32}), "beyond LUMA green");
    Writes(Make(1, 1, {0, 0, 0, 254}), File(1, 1, 4, 0, {0xff, 0, 0, 0, 254}), "alpha change");
    for (const std::uint32_t length : {61u, 62u, 63u, 124u, 125u}) {
        Raw black, chunks;
        for (std::uint32_t i = 0; i < length; ++i) black.insert(black.end(), {0, 0, 0, 255});
        for (std::uint32_t left = length; left; left -= std::min(left, 62u)) chunks.push_back(static_cast<std::uint8_t>(0xc0 | (std::min(left, 62u) - 1)));
        Writes(Make(length, 1, black), File(length, 1, 3, 0, chunks), "run at the end");
        black.insert(black.end(), {1, 0, 0, 255});
        chunks.push_back(0x7a);
        Writes(Make(length + 1, 1, black), File(length + 1, 1, 3, 0, chunks), "run before a pixel");
    }
}
void ReferenceEncoder() {
    static_assert(std::size(qoi::tests::referenceOutputs) == qoi::tests::pictureCount);
    unsigned opaque = 0;
    for (std::uint32_t i = 0; i < qoi::tests::pictureCount; ++i) {
        const auto image = qoi::tests::Picture(i);
        const auto encoded = qoi::Encode(image);
        const auto& expected = qoi::tests::referenceOutputs[i];
        Check(bool(encoded) && encoded.bytes.size() == expected.size && qoi::tests::Digest(encoded.bytes) == expected.digest,
            "picture " + std::to_string(i) + " differs from the reference encoder");
        Check(qoi::Encode(image).bytes == encoded.bytes, "encoding is not deterministic");
        opaque += encoded.channels == 3;
        const auto decoded = qoi::Decode(encoded.bytes);
        Check(bool(decoded) && decoded.image.rgba8 == image.rgba8 && decoded.image.width == image.width && decoded.image.height == image.height
            && decoded.channels == encoded.channels && !decoded.ignoredAlphaPixels, "round trip changed the picture");
    }
    Check(opaque > 10 && opaque < qoi::tests::pictureCount - 10, "both channel counts must be exercised");
}
void Rejections() {
    const Raw red = {0xfe, 255, 0, 0};
    const auto good = File(1, 1, 3, 0, red);
    Check(bool(qoi::Decode(good)), "plain file rejected");
    Rejects({}, Error::truncated, "empty");
    auto bad = good;
    bad[3] = std::byte{'g'};
    Rejects(bad, Error::wrong_magic, "wrong magic");
    Rejects(Data(3, std::byte{'x'}), Error::wrong_magic, "short file of another kind");
    Rejects(File(0, 1, 3, 0, red), Error::invalid_dimensions, "zero width");
    Rejects(File(1, 0, 3, 0, red), Error::invalid_dimensions, "zero height");
    for (const std::uint8_t channels : {0, 1, 2, 5, 255}) Rejects(File(1, 1, channels, 0, red), Error::invalid_channels, "channels");
    for (const std::uint8_t space : {2, 128, 255}) Rejects(File(1, 1, 3, space, red), Error::invalid_colorspace, "colorspace");
    Rejects(File(0xffffffff, 0xffffffff, 4, 0, red), Error::dimension_limit, "absurd size");
    Rejects(File(262144, 262144, 4, 0, red), Error::pixel_limit, "absurd area");
    Rejects(File(8192, 8192, 4, 0, red), Error::truncated, "size that the file cannot fill");
    Rejects(File(1, 1, 3, 0, {0xc1}), Error::run_overflow, "run past the end");
    Rejects(File(3, 1, 3, 0, {0xc0, 0xc2}), Error::run_overflow, "second run past the end");
    Rejects(File(1, 1, 3, 0, red, {}), Error::truncated, "no end marker");
    Rejects(File(1, 1, 3, 0, {0xc0}, {0, 0, 0, 0, 0, 0, 0, 0}), Error::invalid_end_marker, "end marker of zeros");
    Rejects(File(1, 1, 3, 0, {0xc0}, {1, 0, 0, 0, 0, 0, 0, 1}), Error::invalid_end_marker, "damaged end marker");
    Rejects(File(1, 1, 3, 0, {0xc0, 0xc0}), Error::invalid_end_marker, "more pixels than the header declares");
    Rejects(File(1, 1, 3, 0, {0xc0}, {0, 0, 0, 0, 0, 0, 0, 1, 0}), Error::trailing_data, "one byte after the end marker");
    Rejects(File(2, 1, 3, 0, red), Error::truncated, "a pixel missing");
    // Operands may not reach into the end marker.
    Rejects(File(1, 1, 3, 0, {0xfe, 1, 2}), Error::truncated, "RGB cut short");
    Rejects(File(1, 1, 4, 0, {0xff, 1, 2, 3}), Error::truncated, "RGBA cut short");
    Rejects(File(1, 1, 4, 0, {0x80}), Error::truncated, "LUMA cut short");

    const Raw black = {0, 0, 0, 255};
    Check(qoi::Encode(Make(0, 1, {})).error == Error::invalid_image, "empty image written");
    Check(qoi::Encode(Make(1, 2, black)).error == Error::invalid_image, "inconsistent image written");
    auto jpeg = Make(1, 1, black);
    jpeg.embeddedJpeg.push_back(std::byte{0});
    Check(qoi::Encode(jpeg).error == Error::invalid_image, "undecoded JPEG written");
    for (std::uint32_t code = 0; code <= static_cast<std::uint32_t>(Error::allocation_failed); ++code)
        Check(qoi::ErrorCode(static_cast<Error>(code)) != "unknown" && !qoi::ErrorMessage(static_cast<Error>(code)).empty(), "error without a name");
}
void LimitBoundaries() {
    const auto image = qoi::tests::Picture(5);
    const auto file = qoi::Encode(image).bytes;
    const std::uint64_t pixels = std::uint64_t{image.width} * image.height;
    const auto side = std::max(image.width, image.height);
    qoi::Limits exact{file.size(), file.size(), pixels, side};
    Check(bool(qoi::Decode(file, exact)) && qoi::Encode(image, exact).bytes == file, "exact limits rejected");
    auto tight = exact;
    tight.maximumSourceBytes--;
    Rejects(file, Error::source_limit, "source limit", tight);
    tight = exact;
    tight.maximumPixels--;
    Rejects(file, Error::pixel_limit, "pixel limit", tight);
    Check(qoi::Encode(image, tight).error == Error::pixel_limit, "pixel limit ignored when writing");
    tight = exact;
    tight.maximumDimension--;
    Rejects(file, Error::dimension_limit, "dimension limit", tight);
    Check(qoi::Encode(image, tight).error == Error::dimension_limit, "dimension limit ignored when writing");
    const auto small = qoi::tests::Picture(4);
    const auto smallSize = qoi::Encode(small).bytes.size();
    for (std::uint64_t bytes = 0; bytes < smallSize; ++bytes) {
        tight = {};
        tight.maximumOutputBytes = bytes;
        const auto encoded = qoi::Encode(small, tight);
        Check(encoded.error == Error::output_limit && encoded.bytes.empty(), "output limit ignored");
    }
    // A wide image, and the largest expansion a run gives (62 pixels a byte).
    const std::uint32_t width = 262144;
    Raw black(std::size_t{width} * 4, 0);
    for (std::size_t i = 3; i < black.size(); i += 4) black[i] = 255;
    const auto wide = qoi::Encode(Make(width, 1, black));
    Check(bool(wide) && wide.bytes.size() == 14 + 8 + (width + 61) / 62, "unexpected size of a black line");
    Reads(wide.bytes, black, "widest line");
}
void Damage() {
    for (const std::uint32_t number : {0u, 3u, 5u, 11u, 23u}) {
        const auto file = qoi::Encode(qoi::tests::Picture(number)).bytes;
        for (std::size_t cut = 0; cut < file.size(); ++cut) {
            const auto decoded = qoi::Decode(std::span(file).first(cut));
            Check(decoded.error == Error::truncated && decoded.image.rgba8.empty(), "truncated file accepted");
        }
    }
    qoi::tests::Random random{20261222};
    unsigned accepted = 0;
    for (std::uint32_t round = 0; round < 60000; ++round) {
        static const auto files = [] {
            std::vector<Data> all;
            for (std::uint32_t i = 0; i < qoi::tests::pictureCount; ++i) all.push_back(qoi::Encode(qoi::tests::Picture(i)).bytes);
            return all;
        }();
        auto bytes = files[round % files.size()];
        const auto edits = 1 + random(4);
        for (std::uint32_t e = 0; e < edits; ++e) {
            const auto at = random(round % 5 ? static_cast<std::uint32_t>(bytes.size()) : 14);
            const auto kind = random(6);
            if (kind == 0) bytes.erase(bytes.begin() + at);
            else if (kind == 1) bytes.insert(bytes.begin() + at, static_cast<std::byte>(random(256)));
            else if (kind == 2) bytes[at] ^= static_cast<std::byte>(1u << random(8));
            else bytes[at] = static_cast<std::byte>(random(256));
        }
        qoi::Limits limits;
        limits.maximumPixels = 1 << 20;
        const auto decoded = qoi::Decode(bytes, limits);
        if (!decoded) {
            Check(decoded.image.rgba8.empty(), "failure carries pixels");
            continue;
        }
        ++accepted;
        Check(decoded.image.rgba8.size() == std::size_t{decoded.image.width} * decoded.image.height * 4, "accepted image has the wrong size");
        const auto again = qoi::Encode(decoded.image, limits);
        Check(bool(again) && qoi::Decode(again.bytes, limits).image.rgba8 == decoded.image.rgba8, "accepted image does not round trip");
    }
    Check(accepted > 3000 && accepted < 57000, "mutation sweep is one-sided: " + std::to_string(accepted));
}
bool Has(const registry::Report& report, std::string_view name, std::string_view value) {
    for (const auto& [key, text] : report)
        if (key == name && text == value) return true;
    return false;
}
void Registry() {
    registry::Registry formats;
    arken_fmt_qoi_register(formats);
    const auto* info = formats.format("qoi");
    Check(info && formats.formatForFileName("Picture.QOI") == info && info->mediaType == "image/qoi" && info->family == "image", "format lookup failed");
    Check(formats.samples().size() == 3, "samples missing");
    for (const auto& sample : formats.samples()) {
        const bool linear = sample.name == "linear-grey";
        const auto converted = formats.convert(sample.format, "qoi", sample.bytes);
        auto expected = sample.bytes;
        expected[13] = std::byte{0}; // written files are marked sRGB
        Check(bool(converted) && converted.bytes == expected && converted.mediaType == "image/qoi" && !converted.lossy, "sample did not round trip: " + sample.name);
        Check(Has(converted.report, "source_colorspace", linear ? "linear" : "srgb") && Has(converted.report, "linear_values_not_converted", "true") == linear,
            "colorspace is not reported");
        Check(info->sniff(sample.bytes), "sniff rejected a sample");
        for (std::size_t cut = 0; cut < sample.bytes.size(); ++cut) {
            const auto partial = formats.convert("qoi", "qoi", std::span(sample.bytes).first(cut));
            Check(!partial && partial.failure->code == (cut ? "truncated" : "empty_source"), "truncated sample accepted");
        }
    }
    Check(!info->sniff(Data(20, std::byte{'q'})), "sniff accepted another file");
    const auto dropped = formats.convert("qoi", "qoi", File(1, 1, 3, 0, {0xff, 1, 2, 3, 4}));
    Check(bool(dropped) && Has(dropped.report, "alpha_ignored_pixels", "1") && Has(dropped.report, "output_channels", "3"), "ignored alpha is not reported");
    auto sprite = Make(1, 1, {1, 2, 3, 255});
    sprite.offsetX = 4;
    const auto written = formats.encoders().front().run(registry::MakeModel(registry::kind::image, sprite), {}, {});
    Check(bool(written) && Has(written.report, "sprite_offset_dropped", "true"), "dropped offset is not reported");

    const auto& first = formats.samples().front().bytes; // 12 pixels
    registry::Options options;
    options.set("quality", "5");
    Check(formats.convert("qoi", "qoi", first, options).failure->code == "invalid_options", "unknown option accepted");
    const auto code = [&](const registry::Limits& limits) {
        const auto converted = formats.convert("qoi", "qoi", first, {}, limits);
        return converted ? std::string("none") : converted.failure->code;
    };
    registry::Limits limits{first.size(), first.size(), 48, 1};
    Check(code(limits) == "none", "exact registry limits rejected");
    limits.maximumModelBytes = 47;
    Check(code(limits) == "pixel_limit", "registry model limit ignored");
    limits = {first.size() - 1, first.size(), 48, 1};
    Check(code(limits) == "source_limit", "registry source limit ignored");
    limits = {first.size(), first.size() - 1, 48, 1};
    Check(code(limits) == "output_limit", "registry output limit ignored");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(qoi::revision).c_str());
            return 0;
        }
    try {
        ExactChunks();
        ReferenceEncoder();
        Rejections();
        LimitBoundaries();
        Damage();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("QOI format checks passed: %u\n", checks);
    return 0;
}
