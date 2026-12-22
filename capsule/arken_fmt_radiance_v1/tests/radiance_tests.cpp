#include "arken_fmt_radiance_v1/radiance.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {
namespace hdr = arken::fmt::radiance;
namespace registry = arken::file_conversion::v1::registry;
using Data = std::vector<std::byte>;
using arken::image::v1::Image;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
Data File(std::string_view header, const std::vector<unsigned>& pixels = {}) {
    Data out;
    for (const char c : header) out.push_back(static_cast<std::byte>(c));
    for (const auto b : pixels) out.push_back(static_cast<std::byte>(b));
    return out;
}
const std::string rgbe = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n";
void Fails(const Data& bytes, hdr::Error error, const std::string& what, const hdr::Limits& limits = {}) {
    const auto decoded = hdr::Decode(bytes, {}, limits);
    Check(decoded.error == error && decoded.image.rgba8.empty(), what + ": " + std::string(hdr::ErrorCode(decoded.error)));
}
std::vector<int> Rgb(const Image& image) {
    std::vector<int> out;
    for (std::size_t i = 0; i < image.rgba8.size(); ++i)
        if (i % 4 != 3) out.push_back(image.rgba8[i]);
        else Check(image.rgba8[i] == 255, "decoded pixel is not opaque");
    return out;
}
struct Random {
    std::uint32_t state;
    std::uint32_t operator()() {
        state = state * 1664525u + 1013904223u;
        return state >> 8;
    }
};
Image Noise(std::uint32_t width, std::uint32_t height, std::uint32_t seed) {
    Image image;
    image.width = width; image.height = height;
    Random random{seed};
    std::array<std::uint8_t, 3> c{};
    for (std::uint64_t i = 0; i < std::uint64_t{width} * height; ++i) {
        if (random() % 5 < 2)
            for (auto& v : c) v = static_cast<std::uint8_t>(random());
        image.rgba8.insert(image.rgba8.end(), {c[0], c[1], c[2], 255});
    }
    return image;
}

void Values() {
    // 128*2^(e-136): e=129 is 1.0, e=128 is 0.5 (sRGB 188), e=127 is 0.25 (137), e=121 is 1/256 (13, computed 12.9).
    auto decoded = hdr::Decode(File(rgbe + "-Y 1 +X 6\n",
        {128, 128, 128, 129, 128, 128, 128, 128, 128, 128, 128, 127, 128, 0, 64, 129, 255, 255, 255, 0, 128, 128, 128, 131}));
    Check(bool(decoded) && Rgb(decoded.image) == std::vector<int>{255, 255, 255, 188, 188, 188, 137, 137, 137, 255, 0, 188, 0, 0, 0, 255, 255, 255},
        "clamp values");
    Check(decoded.details.clippedPixels == 1 && std::abs(decoded.details.maximumLuminance - 4) < 1e-9 && decoded.details.flatScanlines == 1, "clamp report");
    hdr::DecodeOptions options;
    options.exposureMilliStops = -2000;
    decoded = hdr::Decode(File(rgbe + "-Y 1 +X 2\n", {128, 128, 128, 131, 128, 128, 128, 129}), options);
    Check(bool(decoded) && Rgb(decoded.image) == std::vector<int>{255, 255, 255, 137, 137, 137} && !decoded.details.clippedPixels, "exposure");
    options = {};
    options.tonemap = hdr::Tonemap::reinhard; // L=1 -> 0.5, L=3 -> 0.75 (225)
    decoded = hdr::Decode(File(rgbe + "-Y 1 +X 3\n", {128, 128, 128, 129, 192, 192, 192, 130, 255, 0, 0, 255}), options);
    // A saturated red still exceeds display white: 1/0.2126.
    Check(bool(decoded) && Rgb(decoded.image) == std::vector<int>{188, 188, 188, 225, 225, 225, 255, 0, 0} && decoded.details.clippedPixels == 1, "reinhard");
    for (const auto stops : {-32000, 32000}) {
        options.exposureMilliStops = stops;
        Check(bool(hdr::Decode(File(rgbe + "-Y 1 +X 2\n", {255, 255, 255, 255, 1, 0, 0, 1}), options)), "extreme exposure");
    }
    for (const auto stops : {32001, -32001, INT32_MIN, INT32_MAX}) {
        options.exposureMilliStops = stops;
        Check(hdr::Decode(File(rgbe + "-Y 1 +X 1\n", {0, 0, 0, 0}), options).error == hdr::Error::invalid_options, "exposure bound");
    }
    // XYZE: D65 white at half luminance is neutral; a pure X stimulus is out of gamut.
    decoded = hdr::Decode(File("#?RADIANCE\nFORMAT=32-bit_rle_xyze\n\n-Y 1 +X 2\n", {122, 128, 139, 128, 128, 0, 0, 128}));
    const auto xyz = Rgb(decoded.image);
    Check(bool(decoded) && decoded.details.xyze && std::abs(xyz[0] - 188) < 2 && std::abs(xyz[1] - 188) < 2 && std::abs(xyz[2] - 188) < 2
        && xyz[3] == 255 && xyz[4] == 0 && decoded.details.outOfGamutPixels == 1 && std::abs(decoded.details.maximumLuminance - 0.5) < 1e-9, "XYZE");
}

void Orientations() {
    // Six distinct pixels stored in file order 0..5; expected top-left row order for each string.
    struct Case { const char* text; std::uint32_t width, height; std::vector<int> order; };
    const std::vector<Case> cases{
        {"-Y 2 +X 3", 3, 2, {0, 1, 2, 3, 4, 5}}, {"-Y 2 -X 3", 3, 2, {2, 1, 0, 5, 4, 3}},
        {"+Y 2 +X 3", 3, 2, {3, 4, 5, 0, 1, 2}}, {"+Y 2 -X 3", 3, 2, {5, 4, 3, 2, 1, 0}},
        {"+X 2 -Y 3", 2, 3, {0, 3, 1, 4, 2, 5}}, {"+X 2 +Y 3", 2, 3, {2, 5, 1, 4, 0, 3}},
        {"-X 2 -Y 3", 2, 3, {3, 0, 4, 1, 5, 2}}, {"-X 2 +Y 3", 2, 3, {5, 2, 4, 1, 3, 0}}};
    std::vector<unsigned> pixels;
    for (unsigned i = 0; i < 6; ++i) pixels.insert(pixels.end(), {128, 0, 0, 124 + i});
    const auto reference = Rgb(hdr::Decode(File(rgbe + "-Y 1 +X 6\n", pixels)).image);
    for (const auto& c : cases) {
        const auto decoded = hdr::Decode(File(rgbe + c.text + "\n", pixels));
        Check(bool(decoded) && decoded.image.width == c.width && decoded.image.height == c.height, c.text);
        Check(decoded.details.orientation == std::string{c.text[0], c.text[1], ' ', c.text[5], c.text[6]}, "orientation name");
        const auto got = Rgb(decoded.image);
        for (std::size_t i = 0; i < 6; ++i) Check(got[i * 3] == reference[static_cast<std::size_t>(c.order[i]) * 3], std::string("orientation ") + c.text);
    }
}

void Scanlines() {
    // Old runs: a second marker supplies the next higher byte of the count (4 + 1*256).
    auto decoded = hdr::Decode(File(rgbe + "-Y 1 +X 262\n", {128, 128, 128, 129, 1, 1, 1, 4, 1, 1, 1, 1, 128, 128, 128, 128}));
    auto rgb = Rgb(decoded.image);
    Check(bool(decoded) && decoded.details.oldRleScanlines == 1 && std::count(rgb.begin(), rgb.end(), 255) == 783 && rgb.back() == 188, "old-style runs");
    Fails(File(rgbe + "-Y 1 +X 4\n", {1, 1, 1, 4}), hdr::Error::corrupt_scanline, "run without a pixel");
    Fails(File(rgbe + "-Y 1 +X 4\n", {9, 9, 9, 9, 1, 1, 1, 4}), hdr::Error::corrupt_scanline, "old run past the scanline");
    Fails(File(rgbe + "-Y 1 +X 4\n", {9, 9, 9, 9, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0}), hdr::Error::corrupt_scanline, "old run count overflow");
    // New-style scanlines may mix with flat ones.
    decoded = hdr::Decode(File(rgbe + "-Y 2 +X 8\n", {2, 2, 0, 8, 136, 128, 136, 128, 136, 128, 136, 129,
        128, 128, 128, 128, 1, 1, 1, 7, 99}));
    rgb = Rgb(decoded.image);
    Check(bool(decoded) && decoded.details.rleScanlines == 1 && decoded.details.oldRleScanlines == 1 && rgb[23] == 255 && rgb[24] == 188 && decoded.details.trailingBytes == 1, "mixed scanlines");
    Fails(File(rgbe + "-Y 1 +X 8\n", {2, 2, 0, 9, 136, 1, 136, 1, 136, 1, 136, 1}), hdr::Error::corrupt_scanline, "scanline width mismatch");
    Fails(File(rgbe + "-Y 1 +X 8\n", {2, 2, 0, 8, 137, 1, 136, 1, 136, 1, 136, 1}), hdr::Error::corrupt_scanline, "run past the scanline");
    Fails(File(rgbe + "-Y 1 +X 8\n", {2, 2, 0, 8, 0, 1, 136, 1, 136, 1, 136, 1}), hdr::Error::corrupt_scanline, "empty literal");
    // Below eight pixels 2,2,x,x is an ordinary pixel.
    Check(bool(hdr::Decode(File(rgbe + "-Y 1 +X 1\n", {2, 2, 0, 8}))), "narrow picture");
}

void Headers() {
    const std::vector<unsigned> white{128, 128, 128, 129};
    auto decoded = hdr::Decode(File("#?RGBE\r\nrpict -vf x\r\n\tEXPOSURE=9\nEXPOSURE= 2\nEXPOSURE=1.5\nEXPOSURE=bad\nGAMMA=2.2\nPIXASPECT=0.5\nVIEW=-vtv\n"
        "PRIMARIES=.64 .33 .29 .6 .15 .06 .333 .333\nFORMAT = no\nFORMAT= 32-bit_rle_rgbe \r\n\r\n-Y     1   +X  1\r\n", white));
    const auto& d = decoded.details;
    Check(bool(decoded) && *d.exposure == 3 && *d.gamma == 2.2 && *d.pixelAspect == 0.5 && (*d.primaries)[2] == .29 && d.malformedLines == 1
        && d.otherVariables == 1 && d.comments == 3 && !d.signatureMissing && !d.formatAssumed && Rgb(decoded.image)[0] == 255, "header notes");
    decoded = hdr::Decode(File("#?RADIANCE\n \t\n \r\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 1\n", white));
    Check(bool(decoded) && decoded.details.comments == 2 && !decoded.details.formatAssumed, "a line of spaces does not end the header");
    decoded = hdr::Decode(File("#?RADIANCE\n\n-Y 1 +X 1\n", white));
    Check(bool(decoded) && decoded.details.formatAssumed, "absent FORMAT");
    decoded = hdr::Decode(File("ximage tool\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 1\n", white));
    Check(bool(decoded) && decoded.details.signatureMissing, "absent signature");
    decoded = hdr::Decode(File("ximage tool\nEXPOSURE=2\n\n-Y 1 +X 1\n", white));
    Check(bool(decoded) && decoded.details.signatureMissing && decoded.details.formatAssumed, "recognised by the resolution string");
    Fails(File("Some text\n\nand more\n", white), hdr::Error::wrong_magic, "plain text");
    Fails(File("Some text\n\n-Y 1 +X", {}), hdr::Error::wrong_magic, "plain text, cut");
    Fails(File("ENVI\ndescription = {}\n"), hdr::Error::wrong_magic, "ENVI header");
    Fails({}, hdr::Error::truncated, "empty");
    Fails(File("#?RADIANCE\nFORMAT=32-bit_rle_float\n\n-Y 1 +X 1\n", white), hdr::Error::unsupported_variant, "other FORMAT");
    Fails(File("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\nFORMAT=32-bit_rle_xyze\n\n-Y 1 +X 1\n", white), hdr::Error::invalid_header, "contradictory FORMAT");
    Fails(File("#?RADIANCE\nA", {0, 10, 10}), hdr::Error::invalid_header, "NUL in the header");
    for (const char* text : {"", "-Y 1", "-Y 1 +Y 1", "-Z 1 +X 1", "-Y 0 +X 1", "-Y -1 +X 1", "-Y 1 +X 1 1", "Y 1 +X 1", "-Y 1x +X 1", "-Y 1 +X"})
        Fails(File(rgbe + text + "\n", white), hdr::Error::invalid_resolution, std::string("resolution ") + text);
    Fails(File(rgbe + "-Y 99999999999999999999 +X 1\n", white), hdr::Error::dimension_limit, "huge extent");
    Fails(File(rgbe + "-Y 4294967295 +X 4294967295\n", white), hdr::Error::dimension_limit, "large extents");
    Fails(File(rgbe + "-Y 8000 +X 8000\n", white), hdr::Error::truncated, "bomb");
}

void LimitsAtBoundary() {
    const auto header = rgbe + "-Y 2 +X 3\n";
    const auto bytes = File(header, std::vector<unsigned>(24, 128));
    hdr::Limits limits;
    limits.maximumSourceBytes = bytes.size(); limits.maximumPixels = 6; limits.maximumDimension = 3;
    limits.maximumHeaderBytes = static_cast<std::uint32_t>(rgbe.size());
    Check(bool(hdr::Decode(bytes, {}, limits)), "limits at the boundary");
    auto tight = limits; --tight.maximumSourceBytes;
    Fails(bytes, hdr::Error::source_limit, "source limit", tight);
    tight = limits; --tight.maximumPixels;
    Fails(bytes, hdr::Error::pixel_limit, "pixel limit", tight);
    tight = limits; --tight.maximumDimension;
    Fails(bytes, hdr::Error::dimension_limit, "dimension limit", tight);
    tight = limits; --tight.maximumHeaderBytes;
    Fails(bytes, hdr::Error::header_limit, "header limit", tight);
    const auto image = Noise(9, 3, 1);
    limits = {}; limits.maximumPixels = 27; limits.maximumDimension = 9;
    limits.maximumOutputBytes = hdr::Encode(image).bytes.size();
    Check(bool(hdr::Encode(image, {}, limits)), "encode limits at the boundary");
    tight = limits; --tight.maximumOutputBytes;
    Check(hdr::Encode(image, {}, tight).error == hdr::Error::output_limit, "output limit");
    tight = limits; --tight.maximumPixels;
    Check(hdr::Encode(image, {}, tight).error == hdr::Error::pixel_limit, "encode pixel limit");
    tight = limits; --tight.maximumDimension;
    Check(hdr::Encode(image, {}, tight).error == hdr::Error::dimension_limit, "encode dimension limit");
}

double Linear(int v) { return v <= 10 ? v / 255.0 / 12.92 : std::pow((v / 255.0 + 0.055) / 1.055, 2.4); }
void Writes() {
    // Every grey level survives RGBE and comes back exactly.
    Image grey;
    grey.width = 256; grey.height = 1;
    for (unsigned i = 0; i < 256; ++i) grey.rgba8.insert(grey.rgba8.end(), {static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i), 255});
    auto encoded = hdr::Encode(grey);
    auto decoded = hdr::Decode(encoded.bytes);
    Check(bool(encoded) && bool(decoded) && decoded.image.rgba8 == grey.rgba8 && !decoded.details.clippedPixels, "grey round trip");
    for (const std::uint32_t width : {1u, 7u, 8u, 127u, 128u, 129u, 300u, 32767u, 32768u}) {
        const auto image = Noise(width, 3, width);
        encoded = hdr::Encode(image);
        decoded = hdr::Decode(encoded.bytes);
        Check(bool(encoded) && bool(decoded) && decoded.image.width == width && decoded.image.height == 3 && !decoded.details.trailingBytes, "round trip");
        Check((width >= 8 && width <= 32767 ? decoded.details.rleScanlines : decoded.details.flatScanlines) == 3, "scanline style");
        Check(hdr::Encode(image).bytes == encoded.bytes, "encoding is not deterministic");
        for (std::size_t i = 0; i < image.rgba8.size(); i += 4) {
            const double largest = Linear(std::max({image.rgba8[i], image.rgba8[i + 1], image.rgba8[i + 2]}));
            for (std::size_t k = i; k < i + 3; ++k) { // half a mantissa step, plus half an 8-bit level
                const int before = image.rgba8[k], after = decoded.image.rgba8[k];
                const double bound = largest / 255 + std::abs(Linear(std::min(after + 1, 255)) - Linear(after)) + 1e-12;
                if (std::abs(Linear(before) - Linear(after)) > bound) Check(false, "RGBE error bound");
            }
        }
    }
    Image flat = Noise(1000, 1, 5);
    for (std::size_t i = 0; i < flat.rgba8.size(); ++i) flat.rgba8[i] = 255;
    Check(hdr::Encode(flat).bytes.size() < 200, "runs are not compressed");
    Image alpha;
    alpha.width = 3; alpha.height = 1; alpha.rgba8 = {255, 0, 0, 255, 255, 0, 0, 0, 0, 0, 0, 128};
    Check(hdr::Encode(alpha).error == hdr::Error::alpha_requires_background, "alpha accepted");
    hdr::EncodeOptions options;
    options.background = {0, 0, 255};
    encoded = hdr::Encode(alpha, options);
    Check(bool(encoded) && encoded.flattenedPixels == 2 && Rgb(hdr::Decode(encoded.bytes).image) == std::vector<int>{255, 0, 0, 0, 0, 255, 0, 0, 127}, "flattened alpha");
    alpha.rgba8.pop_back();
    Check(hdr::Encode(alpha, options).error == hdr::Error::invalid_image && hdr::Encode(Image{}).error == hdr::Error::invalid_image, "inconsistent image accepted");
}

std::vector<Data> Sources() {
    registry::Registry formats;
    arken_fmt_radiance_register(formats);
    std::vector<Data> sources;
    for (const auto& sample : formats.samples()) sources.push_back(sample.bytes);
    sources.push_back(hdr::Encode(Noise(40, 12, 3)).bytes);
    sources.push_back(hdr::Encode(Noise(5, 9, 4)).bytes);
    for (const auto& source : sources) Check(bool(hdr::Decode(source)), "seed source does not decode");
    return sources;
}
void Hostile() {
    std::size_t accepted = 0, rejected = 0;
    for (const auto& bytes : Sources()) {
        for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
            // An exact-size copy, so that AddressSanitizer sees any overread.
            const Data partial(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut));
            Fails(partial, hdr::Error::truncated, "prefix " + std::to_string(cut));
        }
        Random random{0x5eed};
        for (unsigned round = 0; round < 6000; ++round) {
            auto mutated = bytes;
            for (unsigned edits = 1 + random() % 4; edits; --edits) {
                const auto at = random() % mutated.size();
                switch (random() % 3) {
                    case 0: mutated[at] = static_cast<std::byte>(random()); break;
                    case 1: mutated[at] ^= static_cast<std::byte>(1u << (random() % 8)); break;
                    default: mutated.erase(mutated.begin() + static_cast<std::ptrdiff_t>(at)); break;
                }
            }
            const auto decoded = hdr::Decode(mutated);
            if (decoded) {
                ++accepted;
                Check(decoded.image.rgba8.size() == std::size_t{decoded.image.width} * decoded.image.height * 4 && hdr::Decode(mutated).image.rgba8 == decoded.image.rgba8, "mutation result");
            } else {
                ++rejected;
                Check(decoded.image.rgba8.empty() && hdr::ErrorCode(decoded.error) != "unknown", "mutation failure");
            }
        }
    }
    Check(accepted > 1000 && rejected > 1000, "mutations are one-sided");
}

std::string Entry(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return {};
}
void Registry() {
    registry::Registry formats;
    arken_fmt_radiance_register(formats);
    Check(formats.format("hdr") && formats.formatForFileName("Sky.HDR") == formats.format("hdr") && formats.samples().size() == 3, "format lookup");
    const auto run = [&](const Data& bytes, std::initializer_list<std::pair<const char*, const char*>> values) {
        registry::Options options;
        for (const auto& [name, value] : values) options.set(name, value);
        return formats.convert("hdr", "hdr", bytes, options);
    };
    for (const auto& sample : formats.samples()) {
        const auto converted = run(sample.bytes, {});
        Check(bool(converted) && converted.mediaType == "image/vnd.radiance" && converted.lossy && converted.bytes == run(sample.bytes, {}).bytes, sample.name);
        Check(formats.format("hdr")->sniff(sample.bytes) && formats.format("hdr")->sniff(converted.bytes), "sniff");
        Check(Entry(converted.report, "tonemap") == "clamp" && !Entry(converted.report, "clipped_pixels").empty() && !Entry(converted.report, "max_luminance").empty()
            && Entry(converted.report, "lossy_output") == "true", "report");
    }
    for (const char* text : {"", "#?RADIANC", "#?RADIANCE", "#?RGBEX\n", "ENVI\n"}) Check(!formats.format("hdr")->sniff(File(text)), "sniff accepted noise");
    const auto& bytes = formats.samples().front().bytes;
    const auto reinhard = run(bytes, {{"tonemap", "reinhard"}, {"exposure_stops", "-1.5"}});
    Check(bool(reinhard) && Entry(reinhard.report, "tonemap") == "reinhard" && Entry(reinhard.report, "exposure_stops") == "-1.5", "options");
    for (const char* good : {"0", "-0", "32", "-32", "32.0", "0.125", "1.5000"}) Check(bool(run(bytes, {{"exposure_stops", good}})), std::string("exposure_stops ") + good);
    for (const char* bad : {"", "-", "33", "32.001", "1.", ".5", "1e1", "nan", "0.1234", "+1", " 1", "1.0x"})
        Check(run(bytes, {{"exposure_stops", bad}}).failure->code == "invalid_options", std::string("exposure_stops ") + bad);
    Check(run(bytes, {{"tonemap", "aces"}}).failure->code == "invalid_options", "unknown tonemap");
    Check(run(bytes, {{"quality", "5"}}).failure->code == "invalid_options", "unknown option");
    Check(bool(run(bytes, {{"background", "#00fF7a"}})), "background");
    for (const char* bad : {"", "white", "#fff", "#12345g", "#-12345", "0123456"})
        Check(run(bytes, {{"background", bad}}).failure->code == "invalid_options", std::string("background ") + bad);
    registry::Limits limits;
    limits.maximumModelBytes = 16 * 4;
    Check(bool(formats.convert("hdr", "hdr", bytes, {}, limits)), "model limit at the boundary");
    --limits.maximumModelBytes;
    Check(formats.convert("hdr", "hdr", bytes, {}, limits).failure->code == "pixel_limit", "model limit");
}

// Oracle helpers for tests/oracle.py: read a file, write raw RGBA8 after a "width height\n" line,
// or read that form back and encode it. Not used by the self-contained run.
int Tool(int argc, char** argv) {
    std::ifstream in(argv[2], std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    const auto save = [&](std::string_view head, const auto& bytes) {
        std::ofstream out(argv[3], std::ios::binary);
        out << head;
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    };
    if (!std::strcmp(argv[1], "--encode")) {
        Image image;
        int used = 0;
        if (std::sscanf(text.c_str(), "%u %u%n", &image.width, &image.height, &used) != 2) return 2;
        image.rgba8.assign(text.begin() + used + 1, text.end());
        const auto encoded = hdr::Encode(image);
        std::printf("%s\n", std::string(hdr::ErrorCode(encoded.error)).c_str());
        if (encoded) save("", encoded.bytes);
        return 0;
    }
    hdr::DecodeOptions options;
    if (argc > 4 && !std::strcmp(argv[4], "reinhard")) options.tonemap = hdr::Tonemap::reinhard;
    if (argc > 5) options.exposureMilliStops = std::atoi(argv[5]);
    const auto decoded = hdr::Decode(File(text), options);
    const auto& d = decoded.details;
    std::printf("%s orientation=%s xyze=%d rle=%llu old=%llu flat=%llu signature_missing=%d format_assumed=%d clipped=%llu max=%.9g trailing=%llu\n",
        std::string(hdr::ErrorCode(decoded.error)).c_str(), d.orientation.c_str(), d.xyze, static_cast<unsigned long long>(d.rleScanlines),
        static_cast<unsigned long long>(d.oldRleScanlines), static_cast<unsigned long long>(d.flatScanlines), d.signatureMissing, d.formatAssumed,
        static_cast<unsigned long long>(d.clippedPixels), d.maximumLuminance, static_cast<unsigned long long>(d.trailingBytes));
    if (decoded) save(std::to_string(decoded.image.width) + " " + std::to_string(decoded.image.height) + "\n", decoded.image.rgba8);
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(hdr::revision).c_str());
            return 0;
        }
    if (argc >= 4 && (!std::strcmp(argv[1], "--decode") || !std::strcmp(argv[1], "--encode"))) return Tool(argc, argv);
    try {
        Values();
        Orientations();
        Scanlines();
        Headers();
        LimitsAtBoundary();
        Writes();
        Hostile();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Radiance format checks passed: %u\n", checks);
    return 0;
}
