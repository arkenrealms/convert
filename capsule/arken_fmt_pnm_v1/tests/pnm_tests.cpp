#include "arken_fmt_pnm_v1/pnm.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace pnm = arken::fmt::pnm;
namespace registry = arken::file_conversion::v1::registry;
using pnm::Error;
using pnm::Format;
using arken::image::v1::Image;
using Rgba = std::vector<std::uint8_t>;
using namespace std::string_literals;

unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
std::vector<std::byte> Raw(std::string_view text) {
    const auto* p = reinterpret_cast<const std::byte*>(text.data());
    return {p, p + text.size()};
}
std::string Text(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
pnm::DecodeResult Read(std::string_view text, Format format = Format::pnm, const pnm::Limits& limits = {},
                       pnm::Transfer transfer = pnm::Transfer::srgb) {
    return pnm::Decode(Raw(text), format, transfer, limits);
}
Rgba Gray(std::initializer_list<int> values) {
    Rgba out;
    for (const int v : values) {
        for (int i = 0; i < 3; ++i) out.push_back(static_cast<std::uint8_t>(v));
        out.push_back(255);
    }
    return out;
}
Rgba Pixels(std::initializer_list<int> values) {
    Rgba out;
    for (const int v : values) out.push_back(static_cast<std::uint8_t>(v));
    return out;
}
void Expect(std::string_view text, std::uint32_t width, std::uint32_t height, const Rgba& pixels, const std::string& what, Format format = Format::pnm) {
    const auto decoded = Read(text, format);
    Check(bool(decoded), what + ": rejected with " + std::string(pnm::ErrorCode(decoded.error)));
    Check(decoded.image.width == width && decoded.image.height == height, what + ": wrong size");
    Check(decoded.image.rgba8 == pixels, what + ": wrong pixels");
}
void Reject(std::string_view text, Error error, const std::string& what, Format format = Format::pnm, const pnm::Limits& limits = {}) {
    const auto decoded = Read(text, format, limits);
    Check(decoded.error == error, what + ": expected " + std::string(pnm::ErrorCode(error)) + ", got " + std::string(pnm::ErrorCode(decoded.error)));
    Check(decoded.image.rgba8.empty(), what + ": failure carries pixels");
}
std::string Floats(std::initializer_list<float> values, bool little) {
    std::string out;
    for (const float value : values) {
        const auto bits = std::bit_cast<std::uint32_t>(value);
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>(bits >> (little ? i * 8 : 24 - i * 8) & 0xff));
    }
    return out;
}

void ExactValues() {
    Expect("P1\n3 2\n0 1 0\n111", 3, 2, Gray({255, 0, 255, 0, 0, 0}), "P1");
    Expect("P1 4 1 0101", 4, 1, Gray({255, 0, 255, 0}), "P1 packed on one line");
    Expect("P4\n10 2\n\xa5\x7f\x00\x80"s, 10, 2, Gray({0, 255, 0, 255, 255, 0, 255, 0, 255, 0, 255, 255, 255, 255, 255, 255, 255, 255, 0, 255}),
        "P4 with nonzero padding bits");
    Expect("P2\n3 1\n15\n0 7 15\n", 3, 1, Gray({0, 119, 255}), "P2 maxval 15");
    Expect("P5\n3 1\n1\n\x00\x01\x00"s, 3, 1, Gray({0, 255, 0}), "P5 maxval 1");
    Expect("P5\n2 1\n65535\n\x80\x00\xff\xff"s, 2, 1, Gray({128, 255}), "P5 16-bit");
    Expect("P5\n2 1\n256\n\x00\x80\x01\x00"s, 2, 1, Gray({128, 255}), "P5 maxval 256 rounds halves up");
    Expect("P2\n2 1\n65535\n128 129\n", 2, 1, Gray({0, 1}), "P2 16-bit rounds to nearest");
    Expect("P3\n2 1\n255\n1 2 3 4 5 6", 2, 1, Pixels({1, 2, 3, 255, 4, 5, 6, 255}), "P3");
    Expect("P6\n1 2\n255\nabcdef", 1, 2, Pixels({97, 98, 99, 255, 100, 101, 102, 255}), "P6");
    Expect("P6\n1 1\n1023\n\x03\xff\x00\x00\x02\x00"s, 1, 1, Pixels({255, 0, 128, 255}), "P6 10-bit");
    for (std::uint32_t maxval = 1; maxval <= 65535; maxval += maxval < 300 ? 1 : 977) {
        const auto value = maxval - maxval / 3;
        const auto decoded = Read("P2\n1 1\n" + std::to_string(maxval) + "\n" + std::to_string(value) + "\n");
        const auto want = static_cast<std::uint8_t>(std::floor(static_cast<double>(value) * 255 / maxval + 0.5));
        Check(decoded && decoded.image.rgba8[0] == want, "scaling is not round-to-nearest");
        Check(decoded.image.sourceBitsPerChannel == (maxval > 255 ? 16 : 8) && decoded.details.maxval == maxval, "source depth not reported");
    }
    for (const auto format : {Format::pbm, Format::pgm, Format::ppm})
        for (const auto* text : {"P1 1 1 1", "P2 1 1 255 0", "P3 1 1 255 0 0 0"})
            Expect(text, 1, 1, Gray({0}), "the magic number decides", format);
}
void Headers() {
    const auto two = Gray({65, 66});
    Expect("P5#a\n#b\r 2#c\n #d\n1 # e\n 255\nAB", 2, 1, two, "comments between header fields");
    Expect("P5\n1#split\n2 1\n255\nABCDEFGHIJKL", 12, 1, Gray({65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 75, 76}), "comment inside a number");
    Expect("P5\n2 1\n255#c\n\nAB", 2, 1, two, "comment before the raster, delimited");
    Expect("P5\n2 1\n255#c\nAB", 2, 1, two, "comment before the raster, Netpbm reading");
    Expect("P5\n2 1\n255#c\n12", 2, 1, Gray({49, 50}), "digits after a delimiting comment");
    Expect("P5\n2 1\n255#c\n\n1", 2, 1, Gray({10, 49}), "exact size selects the Netpbm reading");
    Expect("P5\n2 1\n255\n#c\nAB", 2, 1, two, "comment line after the last field");
    Expect("P5\n2 1\n255\n#c\r\nAB", 2, 1, two, "CRLF comment line after the last field");
    Expect("P5\n4 1\n255\n#c\nA", 4, 1, Gray({35, 99, 10, 65}), "raster that looks like a comment");
    Expect("P5\r\n2 1\r\n255\r\nAB", 2, 1, two, "CRLF header");
    Expect("P5\r2 1\r255\r\nA", 2, 1, Gray({10, 65}), "CR header, raster starting with a line feed");
    Expect("P5\t\v\f2 1 255\tAB", 2, 1, two, "every white space");
    Expect("P5\n0002 01\n00255\nAB", 2, 1, two, "leading zeros");
    Expect("P4\r\n8 1\r\n\x0f"s, 8, 1, Gray({255, 255, 255, 255, 0, 0, 0, 0}), "CRLF bitmap header");
    Expect("P1\n#x\n2 1\n0#y\n1", 2, 1, Gray({255, 0}), "comment in a plain bitmap");
    Expect("P2\n2 1\n255\n65#y\n#z\n66#end", 2, 1, two, "comments in a plain graymap");
    auto decoded = Read("P2\n#1\n2 1 #2\n255\n65 #3\n66\n");
    Check(decoded.details.comments == 3 && decoded.details.trailingBytes == 0 && decoded.details.magic == "P2", "comments not counted");
    Check(Read("P5\r\n2 1\r\n255\r\nAB").details.delimiterInferred && !Read("P5 2 1 255 AB").details.delimiterInferred, "inferred header end not reported");
    Check(Read("P2\n1 1\n255\n7\njunk").details.trailingBytes == 4, "plain trailing bytes not counted");

    Reject("P5\n2 1\n0\nAB", Error::invalid_maxval, "maxval 0");
    Reject("P5\n2 1\n65536\nABCD", Error::invalid_maxval, "maxval 65536");
    Reject("P5\n0 1\n255\nAB", Error::invalid_dimensions, "zero width");
    Reject("P5\n2 0\n255\nAB", Error::invalid_dimensions, "zero height");
    Reject("P5\n-2 1\n255\nAB", Error::invalid_header, "negative width");
    Reject("P5\n2x1\n255\nAB", Error::invalid_header, "letter in a number");
    Reject("P5\n2 1\n255ABC", Error::invalid_header, "missing raster delimiter");
    Reject("P5\n99999999999999999999999 1\n255\nA", Error::dimension_limit, "overflowing width");
    Reject("P5\n65535 65535\n255\nA", Error::pixel_limit, "huge declared raster");
    Reject("P5\n8192 8192\n255\nA", Error::truncated, "declared raster larger than the file");
    Reject("P1\n8192 8192\n0101", Error::truncated, "plain raster larger than the file");
    Reject("P3\n1 1\n255\n1 2", Error::truncated, "short plain raster");
    Reject("P2\n1 1\n100\n101", Error::invalid_sample, "plain sample above maxval");
    Reject("P5\n1 1\n100\n\x65", Error::invalid_sample, "binary sample above maxval");
    Reject("P2\n2 1\n255\n1 -2", Error::invalid_sample, "negative sample");
    Reject("P2\n2 1\n255\n1 2x", Error::invalid_sample, "letter after a sample");
    Reject("P2\n1 1\n255\n99999999999999999999", Error::invalid_sample, "overflowing sample");
    Reject("P1\n2 1\n0 2", Error::invalid_sample, "bitmap digit 2");
    for (const auto* text : {"P0\n1 1\n", "P8\n1 1\n", "Q5\n1 1\n255\nA", "P5640 480 255 A", "GIF89a", "P"}) {
        const auto decoded8 = Read(text);
        Check(decoded8.error == (std::strlen(text) == 1 ? Error::truncated : Error::wrong_magic), "wrong magic accepted: "s + text);
    }
    Reject("P7\nWIDTH 1\n", Error::magic_is_pam, "PAM read as pnm");
    Reject("PF\n1 1\n-1\n", Error::magic_is_pfm, "PFM read as pnm");
    Reject("P5\n1 1\n255\nA", Error::magic_is_pnm, "PGM read as pam", Format::pam);
    Reject("P5\n1 1\n255\nA", Error::magic_is_pnm, "PGM read as pfm", Format::pfm);
}
void Streams() {
    const auto one = "P5\n2 1\n255\nAB"s;
    auto decoded = Read(one + "P6 1 1 255 abc" + "P4\n#c\n9 1\nxy");
    Check(decoded && decoded.image.frameCount == 3 && decoded.details.frames == 3 && decoded.image.rgba8 == Gray({65, 66})
        && decoded.details.trailingBytes == 0, "picture stream");
    decoded = Read(one + "P6 1 1 255 abc\njunk");
    Check(decoded && decoded.image.frameCount == 2 && decoded.details.trailingBytes == 5, "bytes after a stream");
    for (const auto* tail : {"\n", "junk", "P9\n1 1\n", "P2\n1 1\n255\n0", "P5\nx"}) {
        decoded = Read(one + tail);
        Check(decoded && decoded.image.frameCount == 1 && decoded.details.trailingBytes == std::strlen(tail), "trailing bytes: "s + tail);
    }
    for (const auto* tail : {"P", "P5", "P5\n", "P5\n1 1\n25", "P5\n1 1\n255\n", "P6\n1 1\n255\nab"}) Reject(one + tail, Error::truncated, "truncated second picture");
    pnm::Limits limits;
    limits.maximumFrames = 3;
    Check(bool(Read(one + one + one, Format::pnm, limits)), "frame limit boundary");
    Reject(one + one + one + one, Error::frame_limit, "frame limit", Format::pnm, limits);
}
std::string Pam(std::string_view tuple, int depth, int maxval, std::string_view raster, int width = 1) {
    return "P7\nWIDTH " + std::to_string(width) + "\nHEIGHT 1\nDEPTH " + std::to_string(depth) + "\nMAXVAL " + std::to_string(maxval) + "\n"
        + (tuple.empty() ? "" : "TUPLTYPE " + std::string(tuple) + "\n") + "ENDHDR\n" + std::string(raster);
}
void PamFiles() {
    const auto expect = [](const std::string& text, const Rgba& pixels, const std::string& what) {
        Expect(text, static_cast<std::uint32_t>(pixels.size() / 4), 1, pixels, what, Format::pam);
    };
    expect(Pam("BLACKANDWHITE", 1, 1, "\x00\x01"s, 2), Gray({0, 255}), "BLACKANDWHITE: 1 is white");
    expect(Pam("BLACKANDWHITE_ALPHA", 2, 1, "\x01\x00\x00\x01"s, 2), Pixels({255, 255, 255, 0, 0, 0, 0, 255}), "BLACKANDWHITE_ALPHA");
    expect(Pam("GRAYSCALE", 1, 255, "A"), Gray({65}), "GRAYSCALE");
    expect(Pam("GRAYSCALE_ALPHA", 2, 65535, "\x80\x00\x40\x00"s), Pixels({128, 128, 128, 64}), "GRAYSCALE_ALPHA 16-bit");
    expect(Pam("RGB", 3, 255, "abc"), Pixels({97, 98, 99, 255}), "RGB");
    expect(Pam("RGB_ALPHA", 4, 15, "\x01\x02\x03\x04"), Pixels({17, 34, 51, 68}), "RGB_ALPHA maxval 15");
    expect(Pam("", 1, 255, "A"), Gray({65}), "assumed gray");
    expect(Pam("", 2, 255, "AB"), Pixels({65, 65, 65, 66}), "assumed gray and alpha");
    expect(Pam("", 3, 255, "ABC"), Pixels({65, 66, 67, 255}), "assumed RGB");
    expect(Pam("", 4, 255, "ABCD"), Pixels({65, 66, 67, 68}), "assumed RGB and alpha");
    expect("P7\r\n\n# note\r\n  MAXVAL\t255 \r\nTUPLTYPE  RGB \r\nDEPTH 3\r\nHEIGHT 1\r\nWIDTH 1\r\nENDHDR\r\nabc", Pixels({97, 98, 99, 255}), "any order, spacing and CRLF");
    auto decoded = Read(Pam("", 4, 255, "ABCD"), Format::pam);
    Check(decoded.details.tupleTypeAssumed && decoded.details.tupleType == "RGB_ALPHA", "assumed tuple type not reported");
    decoded = Read(Pam("RGB", 3, 255, "abc") + Pam("GRAYSCALE", 1, 255, "x") + "P5 1 1 255 y", Format::pam);
    Check(decoded && decoded.image.frameCount == 3, "PAM stream");

    const auto reject = [](const std::string& text, Error error, const std::string& what) { Reject(text, error, what, Format::pam); };
    reject(Pam("CMYK", 4, 255, "ABCD"), Error::unsupported_tuple_type, "CMYK");
    reject("P7\nWIDTH 1\nHEIGHT 1\nDEPTH 3\nMAXVAL 255\nTUPLTYPE RGB\nTUPLTYPE X\nENDHDR\nabc", Error::unsupported_tuple_type, "joined tuple type");
    reject(Pam("RGB", 4, 255, "ABCD"), Error::unsupported_depth, "RGB with depth 4");
    reject(Pam("", 5, 255, "ABCDE"), Error::unsupported_depth, "depth 5");
    reject(Pam("", 0, 255, "A"), Error::unsupported_depth, "depth 0");
    reject(Pam("", 1, 0, "A"), Error::invalid_maxval, "PAM maxval 0");
    reject(Pam("", 1, 65536, "AA"), Error::invalid_maxval, "PAM maxval 65536");
    reject(Pam("", 1, 64, "A"), Error::invalid_sample, "PAM sample above maxval");
    reject("P7\nWIDTH 1\nHEIGHT 1\nDEPTH 1\nENDHDR\nA", Error::invalid_header, "missing MAXVAL");
    reject("P7\nWIDTH 1\nWIDTH 1\nHEIGHT 1\nDEPTH 1\nMAXVAL 255\nENDHDR\nA", Error::invalid_header, "repeated WIDTH");
    reject("P7\nCOLOR 1\nWIDTH 1\nHEIGHT 1\nDEPTH 1\nMAXVAL 255\nENDHDR\nA", Error::invalid_header, "unknown header line");
    reject("P7\nWIDTH 1 2\nHEIGHT 1\nDEPTH 1\nMAXVAL 255\nENDHDR\nA", Error::invalid_header, "two widths");
    reject("P7\nWIDTH 65535\nHEIGHT 65535\nDEPTH 4\nMAXVAL 65535\nENDHDR\nA", Error::pixel_limit, "huge PAM");
    reject("P7 332\n#END_OF_COMMENTS\n1 1 255\nA", Error::xv_thumbnail, "XV thumbnail");
}
void PfmFiles() {
    const auto read = [](const std::string& text, pnm::Transfer transfer = pnm::Transfer::srgb) { return Read(text, Format::pfm, {}, transfer); };
    for (const bool little : {true, false}) {
        const auto scale = little ? "-1.0\n"s : "1.0\n"s;
        auto decoded = read("Pf\n1 3\n" + scale + Floats({0.0f, 0.5f, 1.0f}, little));
        Check(decoded && decoded.image.height == 3 && decoded.image.rgba8 == Gray({255, 188, 0}), "Pf rows are not bottom-up sRGB");
        Check(decoded.image.sourceBitsPerChannel == 32 && decoded.details.clampedSamples == 0, "PFM details");
        decoded = read("PF 2 1 " + scale + Floats({0.25f, 0.5f, 1.0f, -0.5f, 7.0f, 0.002f}, little), pnm::Transfer::linear);
        Check(decoded && decoded.image.rgba8 == Pixels({64, 128, 255, 255, 0, 255, 1, 255}) && decoded.details.clampedSamples == 2, "PF linear and clamping");
        const auto inf = HUGE_VALF;
        decoded = read("Pf\n4 1\n" + scale + Floats({inf, -inf, NAN, -0.0f}, little));
        Check(decoded && decoded.image.rgba8 == Gray({255, 0, 0, 0}) && decoded.details.clampedSamples == 2 && decoded.details.notANumberSamples == 1,
            "infinities and NaN");
    }
    const auto half = Floats({0.5f}, true);
    auto decoded = read("Pf\n1 1\n-2.5\n" + half);
    Check(decoded && decoded.details.scale == -2.5 && decoded.image.rgba8[0] == 188, "scale magnitude is reported, not applied");
    Check(bool(read("Pf\r\n1 1\r\n-1.000000\r\n" + half)) && read("Pf\r\n1 1\r\n-1e0\r\n" + half).image.rgba8[0] == 188, "CRLF PFM header");
    Check(bool(read("Pf\n# c\n1 1\n+1\n" + Floats({0.5f}, false))), "comment and explicit plus sign");
    decoded = read("Pf\n1 1\n-1\n" + half + "xyz");
    Check(decoded && decoded.details.trailingBytes == 3, "PFM trailing bytes");
    for (const auto* scale : {"0", "-0.0", "nan", "inf", "1e999", "x", "1.0x", "--1", "+-1", "+"})
        Reject("Pf\n1 1\n"s + scale + "\n" + half, Error::invalid_scale, "PFM scale "s + scale, Format::pfm);
    Reject("Pf\n1 1\n" + std::string(65, '1') + "\n" + half, Error::invalid_scale, "long PFM scale", Format::pfm);
    Reject("Pf\n1 1\n-1\nabc", Error::truncated, "short PFM", Format::pfm);
    Reject("PF4\n1 1\n-1\n" + half, Error::pfm_variant, "PF4", Format::pfm);
    Reject("Ph\n1 1\n-1\n" + half, Error::pfm_variant, "PHM", Format::pfm);
}

Image Make(std::uint32_t width, std::uint32_t height, int content, bool alpha, std::uint32_t seed) {
    Image image;
    image.width = width;
    image.height = height;
    const auto next = [&] {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<std::uint8_t>(seed >> 24);
    };
    for (std::uint32_t i = 0; i < width * height; ++i) {
        const auto v = next();
        if (content == 0) image.rgba8.insert(image.rgba8.end(), 3, v & 1 ? 255 : 0);
        if (content == 1) image.rgba8.insert(image.rgba8.end(), 3, i ? v : std::uint8_t{7});
        if (content == 2) image.rgba8.insert(image.rgba8.end(), {i ? v : std::uint8_t{8}, next(), next()});
        image.rgba8.push_back(!alpha ? 255 : content == 0 ? (i && next() & 1 ? 255 : 0) : i ? next() : std::uint8_t{9});
    }
    return image;
}
void Writing() {
    struct Case { Format format; bool ascii; int content; bool alpha; const char* magic; const char* tuple; };
    const Case cases[] = {
        {Format::pbm, false, 0, false, "P4", ""}, {Format::pbm, true, 0, false, "P1", ""},
        {Format::pgm, false, 0, false, "P5", ""}, {Format::pgm, false, 1, false, "P5", ""}, {Format::pgm, true, 1, false, "P2", ""},
        {Format::ppm, false, 0, false, "P6", ""}, {Format::ppm, false, 2, false, "P6", ""}, {Format::ppm, true, 2, false, "P3", ""},
        {Format::pnm, false, 0, false, "P4", ""}, {Format::pnm, false, 1, false, "P5", ""}, {Format::pnm, false, 2, false, "P6", ""},
        {Format::pnm, true, 0, false, "P1", ""}, {Format::pnm, true, 1, false, "P2", ""}, {Format::pnm, true, 2, false, "P3", ""},
        {Format::pam, false, 0, false, "P7", "BLACKANDWHITE"}, {Format::pam, false, 0, true, "P7", "BLACKANDWHITE_ALPHA"},
        {Format::pam, false, 1, false, "P7", "GRAYSCALE"}, {Format::pam, false, 1, true, "P7", "GRAYSCALE_ALPHA"},
        {Format::pam, false, 2, false, "P7", "RGB"}, {Format::pam, false, 2, true, "P7", "RGB_ALPHA"},
        {Format::pfm, false, 0, false, "Pf", ""}, {Format::pfm, false, 1, false, "Pf", ""}, {Format::pfm, false, 2, false, "PF", ""}};
    for (const auto& c : cases)
        for (const auto& [width, height] : {std::pair{1u, 1u}, std::pair{7u, 3u}, std::pair{8u, 2u}, std::pair{9u, 5u}, std::pair{71u, 4u}, std::pair{300u, 2u}})
            for (const auto transfer : {pnm::Transfer::srgb, pnm::Transfer::linear}) {
                const auto image = Make(width, height, c.content, c.alpha, width * 31 + height);
                const pnm::EncodeOptions options{c.ascii, transfer};
                const auto encoded = pnm::Encode(image, c.format, options);
                Check(bool(encoded), "encode failed: "s + c.magic);
                Check(encoded.magic == c.magic && Text(encoded.bytes).starts_with(c.magic) && encoded.tupleType == c.tuple, "wrong variant for "s + c.magic);
                const auto decoded = pnm::Decode(encoded.bytes, c.format, transfer);
                Check(decoded && decoded.image.rgba8 == image.rgba8 && decoded.image.width == width && decoded.image.height == height
                    && decoded.details.trailingBytes == 0 && !decoded.details.delimiterInferred, "round trip changed the image: "s + c.magic);
                Check(pnm::Encode(decoded.image, c.format, options).bytes == encoded.bytes, "not deterministic");
                if (c.ascii) {
                    const auto text = Text(encoded.bytes);
                    for (std::size_t at = 0; at < text.size();) {
                        const auto end = text.find('\n', at);
                        Check(end != std::string::npos && end - at <= 70, "plain line longer than 70 characters");
                        at = end + 1;
                    }
                }
                pnm::Limits limits;
                limits.maximumOutputBytes = encoded.bytes.size();
                Check(pnm::Encode(image, c.format, options, limits).bytes == encoded.bytes, "exact output limit rejected");
                --limits.maximumOutputBytes;
                Check(pnm::Encode(image, c.format, options, limits).error == Error::output_limit, "output limit ignored");
            }
    // Every 8-bit level survives PFM, and the exact files.
    Image ramp;
    ramp.width = 256;
    ramp.height = 1;
    for (int i = 0; i < 256; ++i) ramp.rgba8.insert(ramp.rgba8.end(), {std::uint8_t(i), std::uint8_t(i), std::uint8_t(i), 255});
    for (const auto transfer : {pnm::Transfer::srgb, pnm::Transfer::linear})
        Check(pnm::Decode(pnm::Encode(ramp, Format::pfm, {false, transfer}).bytes, Format::pfm, transfer).image.rgba8 == ramp.rgba8, "PFM ramp");
    Image small;
    small.width = 2;
    small.height = 1;
    small.rgba8 = Pixels({0, 0, 0, 255, 255, 255, 255, 255});
    Check(Text(pnm::Encode(small, Format::pbm).bytes) == "P4\n2 1\n\x80", "P4 bytes");
    Check(Text(pnm::Encode(small, Format::pnm, {true, {}}).bytes) == "P1\n2 1\n10\n", "P1 bytes");
    Check(Text(pnm::Encode(small, Format::pgm, {true, {}}).bytes) == "P2\n2 1\n255\n0 255\n", "P2 bytes");
    Check(Text(pnm::Encode(small, Format::pam).bytes) == "P7\nWIDTH 2\nHEIGHT 1\nDEPTH 1\nMAXVAL 1\nTUPLTYPE BLACKANDWHITE\nENDHDR\n\x00\x01"s, "P7 bytes");
    Check(Text(pnm::Encode(small, Format::pfm).bytes) == "Pf\n2 1\n-1.0\n" + Floats({0, 1}, true), "Pf bytes");

    small.rgba8[7] = 254;
    for (const auto format : {Format::pbm, Format::pgm, Format::ppm, Format::pnm, Format::pfm}) {
        Check(pnm::Encode(small, format).error == Error::alpha_unsupported, "alpha accepted");
        Check(pnm::ErrorMessage(Error::alpha_unsupported).find("pam") != std::string_view::npos, "alpha failure does not name pam");
    }
    Check(pnm::Encode(small, Format::pam).tupleType == "GRAYSCALE_ALPHA", "partial alpha needs GRAYSCALE_ALPHA");
    small.rgba8 = Pixels({0, 0, 0, 255, 254, 254, 254, 255});
    Check(pnm::Encode(small, Format::pbm).error == Error::not_bilevel, "gray accepted as bitmap");
    small.rgba8 = Pixels({0, 0, 0, 255, 0, 255, 255, 255});
    Check(pnm::Encode(small, Format::pbm).error == Error::not_bilevel, "cyan accepted as bitmap");
    Check(pnm::Encode(small, Format::pgm).error == Error::not_grayscale, "colour accepted as graymap");
    Check(pnm::Encode(small, Format::pam, {true, {}}).error == Error::ascii_unavailable, "plain PAM accepted");
    small.rgba8.pop_back();
    Check(pnm::Encode(small, Format::ppm).error == Error::invalid_image, "short pixels accepted");
    Check(pnm::Encode(Image{}, Format::ppm).error == Error::invalid_image, "empty image accepted");
}
void LimitBoundaries() {
    // A later picture beyond a limit fails the file instead of being reported as trailing bytes.
    pnm::Limits later;
    later.maximumDimension = 4;
    later.maximumPixels = 8;
    later.maximumHeaderBytes = 32;
    const auto second = [&](const std::string& next) { return Read("P5 1 1 255 A" + next, Format::pnm, later); };
    Check(second("P5 4 2 255 ABCDEFGH").details.frames == 2, "later picture at the limits");
    Check(second("P5 5 1 255 ABCDE").error == Error::dimension_limit, "later picture too wide");
    Check(second("P5 3 3 255 ABCDEFGHI").error == Error::pixel_limit, "later picture with too many pixels");
    Check(second("P5 #" + std::string(40, 'x') + "\n1 1 255 A").error == Error::header_limit, "later picture with a long header");
    const auto stray = second("P5 x y");
    Check(stray && stray.details.frames == 1 && stray.details.trailingBytes == 6, "stray bytes after the picture");

    const auto text = "P6\n3 2\n255\nabcdefghijklmnopqr"s;
    pnm::Limits limits;
    limits.maximumSourceBytes = text.size();
    limits.maximumPixels = 6;
    limits.maximumDimension = 3;
    limits.maximumHeaderBytes = 11;
    Check(bool(Read(text, Format::ppm, limits)), "exact limits rejected");
    auto low = limits;
    --low.maximumSourceBytes;
    Reject(text, Error::source_limit, "source limit", Format::ppm, low);
    low = limits;
    --low.maximumPixels;
    Reject(text, Error::pixel_limit, "pixel limit", Format::ppm, low);
    low = limits;
    --low.maximumDimension;
    Reject(text, Error::dimension_limit, "dimension limit", Format::ppm, low);
    low = limits;
    --low.maximumHeaderBytes;
    Reject(text, Error::header_limit, "header limit", Format::ppm, low);
    Reject("P5\n#" + std::string(1 << 20, 'c') + "\n1 1\n255\nA", Error::header_limit, "long comment");
    Reject("P7\n#" + std::string(1 << 20, 'c') + "\nWIDTH 1\n", Error::header_limit, "long PAM comment", Format::pam);
    Image image = Make(3, 2, 2, false, 1);
    limits = {};
    limits.maximumPixels = 5;
    Check(pnm::Encode(image, Format::ppm, {}, limits).error == Error::pixel_limit, "encoder pixel limit");
    limits = {};
    limits.maximumDimension = 2;
    Check(pnm::Encode(image, Format::ppm, {}, limits).error == Error::dimension_limit, "encoder dimension limit");
}

registry::Registry Formats() {
    registry::Registry formats;
    arken_fmt_pnm_register(formats);
    return formats;
}
std::string Reported(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return {};
}
void Truncation() {
    const auto formats = Formats();
    for (const auto& sample : formats.samples()) {
        const auto format = sample.format == "pam" ? Format::pam : sample.format == "pfm" ? Format::pfm : Format::pnm;
        const auto all = Text(sample.bytes);
        const bool plain = all[1] >= '1' && all[1] <= '3';
        const auto whole = pnm::Decode(sample.bytes, format);
        for (std::size_t cut = 0; cut < all.size(); ++cut) {
            const auto partial = Read(std::string_view(all).substr(0, cut), format);
            // A plain file may lose trailing white space or digits of its last number, and a stream
            // may end between two pictures. Everything else must be recognised.
            const bool admissible = plain ? cut + 4 >= all.size() : whole.details.frames == 2 && cut == all.size() / 2;
            Check(admissible || partial.error == Error::truncated, "truncation accepted: " + sample.name + " at " + std::to_string(cut));
            Check(bool(partial) != partial.image.rgba8.empty(), "partial result");
        }
    }
}
void Mutations() {
    const auto formats = Formats();
    std::uint32_t seed = 20240501;
    const auto next = [&](std::uint32_t bound) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % bound;
    };
    pnm::Limits limits;
    limits.maximumPixels = 1 << 16;
    limits.maximumHeaderBytes = 256;
    constexpr std::string_view interesting = "0123456789 \n\r\t#PFf-.";
    unsigned accepted = 0;
    for (const auto& sample : formats.samples()) {
        const auto format = sample.format == "pam" ? Format::pam : sample.format == "pfm" ? Format::pfm : Format::pnm;
        for (int round = 0; round < 6000; ++round) {
            auto bytes = sample.bytes;
            for (auto edits = 1 + next(4); edits-- > 0;) {
                const auto at = next(static_cast<std::uint32_t>(bytes.size()));
                const auto value = next(2) ? static_cast<std::byte>(next(256)) : static_cast<std::byte>(interesting[next(static_cast<std::uint32_t>(interesting.size()))]);
                switch (next(4)) {
                    case 0: bytes.insert(bytes.begin() + at, value); break;
                    case 1: if (bytes.size() > 1) bytes.erase(bytes.begin() + at); break;
                    case 2: bytes.insert(bytes.end(), sample.bytes.begin(), sample.bytes.begin() + at % static_cast<std::uint32_t>(sample.bytes.size())); break;
                    default: bytes[at] = value;
                }
            }
            const auto decoded = pnm::Decode(bytes, format, pnm::Transfer::srgb, limits);
            Check(decoded ? decoded.image.rgba8.size() == std::size_t(decoded.image.width) * decoded.image.height * 4 && !decoded.image.rgba8.empty()
                          : decoded.image.rgba8.empty(), "mutation produced an inconsistent result");
            if (!decoded) continue;
            ++accepted;
            Check(bool(pnm::Encode(decoded.image, Format::pam)), "a decoded mutation cannot be written");
        }
    }
    Check(accepted > 1000, "mutations never decode");
}
void Routes() {
    const auto formats = Formats();
    const struct { const char* id; const char* media; } expected[] = {
        {"pbm", "image/x-portable-bitmap"}, {"pgm", "image/x-portable-graymap"}, {"ppm", "image/x-portable-pixmap"},
        {"pnm", "image/x-portable-anymap"}, {"pam", "image/x-portable-arbitrarymap"}, {"pfm", "image/x-portable-floatmap"}};
    Check(formats.formats().size() == 6, "six formats");
    for (const auto& [id, media] : expected) {
        const auto* info = formats.format(id);
        Check(info && info->mediaType == media && info->family == "image" && formats.formatForFileName("A."s + id) == info, "format lookup");
        Check(std::any_of(formats.samples().begin(), formats.samples().end(), [&](const auto& s) { return s.format == id; }), "format without a sample");
    }
    for (const auto& sample : formats.samples()) {
        const auto source = pnm::Decode(sample.bytes, sample.format == "pam" ? Format::pam : sample.format == "pfm" ? Format::pfm : Format::pnm);
        unsigned reached = 0;
        for (const auto& [id, media] : expected) {
            const auto converted = formats.convert(sample.format, id, sample.bytes);
            if (!converted) {
                const auto& code = converted.failure->code;
                Check(code == "alpha_unsupported" || code == "not_bilevel" || code == "not_grayscale", "unexpected failure " + code);
                continue;
            }
            ++reached;
            Check(converted.mediaType == media && converted.route == "decode:image:encode" && !Reported(converted.report, "written_variant").empty(), "route details");
            const auto again = formats.convert(sample.format, id, sample.bytes);
            Check(again.bytes == converted.bytes && again.report == converted.report, "route is not deterministic");
            const auto back = formats.convert(id, "pam", converted.bytes);
            Check(back && back.bytes == formats.convert(sample.format, "pam", sample.bytes).bytes, "route changed the pixels");
        }
        Check(reached >= 1 && source, "sample converts nowhere");
        for (const auto& info : formats.formats()) {
            const auto magic = std::to_integer<char>(sample.bytes[1]);
            const auto want = magic == '1' || magic == '4' ? "pbm" : magic == '2' || magic == '5' ? "pgm" : magic == '3' || magic == '6' ? "ppm" : magic == '7' ? "pam" : "pfm";
            Check((info.sniff && info.sniff(sample.bytes)) == (info.id == want), "sniff is not specific: " + sample.name + " as " + info.id);
        }
    }
    for (const auto* text : {"P5 is a processor", "P1", "P6\n", "PFA", "P7 332\n1 1", "Pf # note", "Perl"}) {
        bool any = false;
        for (const auto& info : formats.formats()) any = any || (info.sniff && info.sniff(Raw(text)));
        Check(any == !std::strcmp(text, "Pf # note"), "sniff: "s + text);
    }
    const auto code = [&](std::string_view from, std::string_view to, std::string_view source, const char* name, const char* value) {
        registry::Options options;
        options.set(name, value);
        const auto converted = formats.convert(from, to, Raw(source), options);
        return converted ? Text(converted.bytes) : converted.failure->code;
    };
    Check(code("pgm", "pgm", "P5 1 1 255 A", "ascii", "true") == "P2\n1 1\n255\n65\n", "ascii option");
    Check(code("pgm", "pgm", "P5 1 1 255 A", "ascii", "yes") == "invalid_options", "bad ascii value accepted");
    Check(code("pgm", "pam", "P5 1 1 255 A", "ascii", "true") == "invalid_options", "ascii accepted for pam");
    Check(code("pgm", "pfm", "P5 1 1 255 A", "transfer", "gamma") == "invalid_options", "bad transfer value accepted");
    Check(code("pgm", "pfm", "P5 1 1 255 \x33", "transfer", "linear") == "Pf\n1 1\n-1.0\n" + Floats({0.2f}, true), "transfer on writing");
    Check(code("pfm", "pgm", "Pf 1 1 -1 " + Floats({0.2f}, true), "transfer", "linear") == "P5\n1 1\n255\n\x33", "transfer on reading");

    auto converted = formats.convert("ppm", "ppm", Raw("P6\n1 1\n255\nabcP6\n1 1\n255\ndef"));
    Check(Reported(converted.report, "frames") == "2" && Reported(converted.report, "frames_dropped") == "1" && Reported(converted.report, "lossy_output") == "true", "dropped pictures not reported");
    converted = formats.convert("pfm", "ppm", Raw("Pf 2 1 -3 " + Floats({2, NAN}, true)));
    Check(Reported(converted.report, "clamped_samples") == "1" && Reported(converted.report, "not_a_number_samples") == "1"
        && Reported(converted.report, "pfm_scale") == "-3" && Reported(converted.report, "pfm_scale_not_applied") == "true", "PFM report");
    registry::Limits limits;
    limits.maximumModelBytes = 7;
    Check(formats.convert("pgm", "pgm", Raw("P5 2 1 255 AB"), {}, limits).failure->code == "pixel_limit", "model limit ignored");
    limits.maximumModelBytes = 8;
    Check(bool(formats.convert("pgm", "pgm", Raw("P5 2 1 255 AB"), {}, limits)), "model limit boundary");
    limits = {};
    limits.maximumItems = 1;
    Check(formats.convert("ppm", "ppm", Raw("P6 1 1 255 abcP6 1 1 255 abc"), {}, limits).failure->code == "frame_limit", "item limit ignored");
    for (auto e = 0u; e <= static_cast<unsigned>(Error::output_limit); ++e)
        Check(pnm::ErrorCode(static_cast<Error>(e)) != "unknown" && pnm::ErrorMessage(static_cast<Error>(e)).ends_with('.'), "undocumented failure");
}

// Manual tool for tests/oracle.py: --convert FROM TO IN OUT [option=value]... prints the outcome.
int Convert(int argc, char** argv) {
    std::ifstream in(argv[4], std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    registry::Options options;
    for (int i = 6; i < argc; ++i) {
        const std::string option = argv[i];
        const auto split = option.find('=');
        options.set(option.substr(0, split), split == std::string::npos ? "" : option.substr(split + 1));
    }
    registry::Limits limits;
    limits.maximumSourceBytes = limits.maximumOutputBytes = 256ull << 20;
    const auto converted = Formats().convert(argv[2], argv[3], Raw(text), options, limits);
    if (!converted) {
        std::printf("%s\n", converted.failure->code.c_str());
        return 0;
    }
    std::ofstream(argv[5], std::ios::binary) << Text(converted.bytes);
    std::printf("ok");
    for (const auto& [name, value] : converted.report) std::printf(" %s=%s", name.c_str(), value.c_str());
    std::printf("\n");
    return 0;
}
} // namespace
int main(int argc, char** argv) {
    if (argc >= 6 && !std::strcmp(argv[1], "--convert")) return Convert(argc, argv);
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(pnm::revision).c_str());
            return 0;
        }
    try {
        ExactValues();
        Headers();
        Streams();
        PamFiles();
        PfmFiles();
        Writing();
        LimitBoundaries();
        Truncation();
        Mutations();
        Routes();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Netpbm format checks passed: %u\n", checks);
    return 0;
}
