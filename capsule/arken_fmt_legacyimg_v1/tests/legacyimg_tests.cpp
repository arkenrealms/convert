#include "arken_fmt_legacyimg_v1/legacyimg.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace li = arken::fmt::legacyimg;
namespace registry = arken::file_conversion::v1::registry;
using arken::image::v1::Image;
using li::Error;
using li::Format;
using Bytes = std::vector<std::byte>;
constexpr Format allFormats[] = {Format::xbm, Format::xpm, Format::sgi, Format::ras, Format::wbmp, Format::farbfeld};
constexpr const char* ids[] = {"xbm", "xpm", "sgi", "ras", "wbmp", "farbfeld"};
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
struct Random {
    std::uint32_t state = 1;
    std::uint32_t next(std::uint32_t bound) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state % bound;
    }
};
Bytes Text(std::string_view s) {
    Bytes b;
    for (const char c : s) b.push_back(std::byte(static_cast<unsigned char>(c)));
    return b;
}
int Nibble(char c) { return c <= '9' ? c - '0' : c - 'a' + 10; }
Bytes Hex(std::string_view s) {
    Bytes b;
    for (std::size_t i = 0; i + 1 < s.size(); i += 2) b.push_back(std::byte(Nibble(s[i]) * 16 + Nibble(s[i + 1])));
    return b;
}
void Put32(Bytes& b, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) b.push_back(std::byte((v >> shift) & 255));
}
void Set32(Bytes& b, std::size_t at, std::uint32_t v) {
    for (std::size_t i = 0; i < 4; ++i) b[at + i] = std::byte((v >> (24 - 8 * i)) & 255);
}
Error Reads(Format format, const Bytes& b, const li::Limits& limits = {}) {
    const auto decoded = li::Decode(format, b, limits);
    Check(bool(decoded) || (decoded.image.rgba8.empty() && !decoded.message.empty() && li::ErrorCode(decoded.error) != "unknown"),
        "a failure carries pixels or no reason");
    return decoded.error;
}
void Rejects(Format format, const Bytes& b, Error error, const std::string& what) {
    const auto got = Reads(format, b);
    Check(got == error, what + ": got " + std::string(li::ErrorCode(got)));
}
void Rejects(Format format, std::string_view text, Error error, const std::string& what) { Rejects(format, Text(text), error, what); }
Image Pixels(Format format, const Bytes& b, const std::string& what, const li::DecodeOptions& options = {}) {
    auto decoded = li::Decode(format, b, {}, options);
    Check(bool(decoded), what + " rejected: " + std::string(li::ErrorCode(decoded.error)) + " " + std::string(decoded.message));
    Check(decoded.image.rgba8.size() == std::size_t(decoded.image.width) * decoded.image.height * 4, what + " extent");
    return std::move(decoded.image);
}
void Expect(Format format, const Bytes& b, std::uint32_t width, std::uint32_t height, std::string_view rgbaHex, const std::string& what,
            const li::DecodeOptions& options = {}) {
    const auto image = Pixels(format, b, what, options);
    std::string got;
    for (const auto v : image.rgba8) {
        char text[3];
        std::snprintf(text, sizeof text, "%02x", v);
        got += text;
    }
    Check(image.width == width && image.height == height && got == rgbaHex, what + " pixels differ: " + got);
}
std::string Reported(const li::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return "";
}
enum class Kind { bilevel, gray, color, mask, alpha };
Image Make(Kind kind, std::uint32_t width, std::uint32_t height, std::uint32_t seed, std::uint32_t runs = 1) {
    Random random{seed * 2654435761u + 1};
    Image image;
    image.width = width;
    image.height = height;
    std::uint8_t p[4] = {0, 0, 0, 255};
    for (std::size_t i = 0; i < std::size_t(width) * height; ++i) {
        if (i == 0 || random.next(runs) == 0) {
            const auto v = static_cast<std::uint8_t>(random.next(256));
            for (int c = 0; c < 3; ++c) p[c] = kind == Kind::bilevel ? (v & 1 ? 255 : 0) : kind == Kind::gray ? v : static_cast<std::uint8_t>(random.next(256));
            p[3] = kind == Kind::mask ? (v & 1 ? 255 : 0) : kind == Kind::alpha ? static_cast<std::uint8_t>(random.next(256)) : 255;
            if (kind == Kind::mask && p[3] == 0) p[0] = p[1] = p[2] = 0;
        }
        image.rgba8.insert(image.rgba8.end(), p, p + 4);
    }
    return image;
}
bool Stores(Format format, Kind kind) {
    if (format == Format::xbm || format == Format::wbmp) return kind == Kind::bilevel;
    return format != Format::xpm || kind != Kind::alpha;
}

void RoundTrips() {
    for (const auto format : allFormats)
        for (const auto kind : {Kind::bilevel, Kind::gray, Kind::color, Kind::mask, Kind::alpha})
            for (const std::uint32_t width : {1u, 2u, 3u, 7u, 8u, 9u, 15u, 16u, 17u, 126u, 127u, 128u, 129u, 260u})
                for (const std::uint32_t runs : {1u, 3u, 200u}) {
                    if (!Stores(format, kind)) continue;
                    auto image = Make(kind, width, 5, width + runs, runs);
                    if (kind == Kind::mask || kind == Kind::alpha) image.rgba8[3] = 255;
                    for (const bool rle : {true, false}) {
                        li::EncodeOptions options;
                        options.sgiRle = rle;
                        const auto encoded = li::Encode(format, image, {}, options);
                        const std::string what = std::string(ids[int(format)]) + " width " + std::to_string(width);
                        Check(bool(encoded), what + " encode: " + std::string(encoded.message));
                        Check(li::Sniff(format, encoded.bytes), what + " sniff");
                        const auto decoded = Pixels(format, encoded.bytes, what);
                        Check(decoded.width == width && decoded.height == 5 && decoded.rgba8 == image.rgba8, what + " round trip changed pixels");
                        Check(li::Encode(format, decoded, {}, options).bytes == encoded.bytes, what + " not deterministic");
                    }
                }
}
// Files written by FFmpeg 6.1 and Pillow of the same 5x3 image, and FFmpeg bilevel output.
constexpr std::string_view fixturePixels =
    "ff0000ffff0000ffff0000ffff0000ffff0000ffa54dcaff182530ffbb1d6dff132cdeffd6237bff808080ff808080ff808080ff808080ff808080ff";
Bytes SgiFixture(std::string_view header, std::string_view rest) {
    auto b = Hex(header);
    b.resize(512);
    const auto tail = Hex(rest);
    b.insert(b.end(), tail.begin(), tail.end());
    return b;
}
const Bytes& FfmpegSgi() {
    static const auto b = SgiFixture("01da01010003000500030003", "000002480000024a0000025000000252000002540000025a0000025c0000025e00000264"
        "000000020000000600000002000000020000000600000002000000020000000600000002"
        "058085a518bb13d605ff0580854d251d2c230500058085ca306dde7b0500");
    return b;
}
const Bytes& FfmpegRas() {
    static const auto b = Hex("59a66a95000000050000000300000018000000230000000200000000000000000000ff0000ff0000ff0000ff0000ffffca4da53025186d1dbbde2c137b23d6d6800f80");
    return b;
}
void Oracles() {
    Expect(Format::sgi, FfmpegSgi(), 5, 3, fixturePixels, "FFmpeg SGI RLE");
    Expect(Format::sgi, SgiFixture("01da00010003000500030003", "8080808080a518bb13d6ffffffffff80808080804d251d2c2300000000008080808080ca306dde7b0000000000"),
        5, 3, fixturePixels, "Pillow SGI verbatim");
    Expect(Format::ras, FfmpegRas(), 5, 3, fixturePixels, "FFmpeg Sun RLE");
    const std::string b = "000000ff", w = "ffffffff";
    const std::string bits = w + b + b + w + b + b + b + b + b + w + b + b + w + b + b + b + b + b + b + w;
    Expect(Format::ras, Hex("59a66a950000000a0000000200000001000000040000000200000000000000006f85df8a"), 10, 2, bits, "FFmpeg Sun 1-bit");
    Expect(Format::xbm, Text("#define image_width 10\n#define image_height 2\nstatic unsigned char image_bits[] = {\n 0xF6, 0xA1,\n 0xFB, 0x51\n };\n"),
        10, 2, bits.substr(0, 64) + b + w + b + b + w + b + b + b + b + b + b + w, "FFmpeg XBM");
}

Bytes Ras(std::uint32_t width, std::uint32_t height, std::uint32_t depth, std::uint32_t type, std::string_view map, std::string_view data, std::uint32_t mapType = 1) {
    Bytes b;
    const auto m = Hex(map), d = Hex(data);
    for (const auto v : {0x59a66a95u, width, height, depth, std::uint32_t(d.size()), type, map.empty() ? 0u : mapType, std::uint32_t(m.size())}) Put32(b, v);
    b.insert(b.end(), m.begin(), m.end());
    b.insert(b.end(), d.begin(), d.end());
    return b;
}
void SunRaster() {
    const auto f = Format::ras;
    Expect(f, Ras(1, 2, 24, 0, "", "0102030004050600"), 1, 2, "030201ff060504ff", "old type is BGR with padding");
    Expect(f, Ras(1, 2, 24, 3, "", "0102030004050600"), 1, 2, "010203ff040506ff", "RGB type");
    Expect(f, Ras(2, 1, 32, 1, "", "0001020300040506"), 2, 1, "030201ff060504ff", "zero pad bytes are opaque");
    Expect(f, Ras(2, 1, 32, 3, "", "7f01020300040506"), 2, 1, "0102037f04050600", "pad byte as alpha");
    Expect(f, Ras(2, 1, 32, 3, "", "7f01020300040506"), 2, 1, "010203ff040506ff", "pad byte ignored", {li::RasAlpha::ignore});
    Expect(f, Ras(1, 1, 32, 3, "", "00010203"), 1, 1, "01020300", "pad byte forced", {li::RasAlpha::use});
    Expect(f, Ras(3, 1, 8, 1, "", "00407f00"), 3, 1, "000000ff404040ff7f7f7fff", "gray");
    Expect(f, Ras(2, 1, 1, 1, "102030405060", "4000"), 2, 1, "103050ff204060ff", "one-bit colour map");
    Expect(f, Ras(3, 1, 4, 1, "102030405060", "0100"), 3, 1, "103050ff204060ff103050ff", "four-bit colour map");
    Expect(f, Ras(2, 2, 8, 2, "", "8000018001ff"), 2, 2, "808080ff010101ffffffffffffffffff", "escaped 0x80");
    const auto unknown = li::Decode(f, Ras(2, 1, 32, 3, "", "7f01020300040506"), {}, {li::RasAlpha::ignore});
    Check(Reported(unknown.report, "pad_bytes_ignored") == "1", "ignored pad bytes not counted");
    Check(Reported(li::Decode(f, Ras(1, 1, 24, 1, "0102", "01020300", 2)).report, "colormap_bytes_ignored") == "2", "true-colour map not counted");
    Expect(f, Ras(1, 1, 24, 1, "0102", "01020300", 2), 1, 1, "030201ff", "raw map on true colour");

    Rejects(f, Ras(1, 1, 24, 4, "", "01020300"), Error::unsupported_variant, "TIFF type");
    Rejects(f, Ras(1, 1, 24, 0xffff, "", "01020300"), Error::unsupported_variant, "experimental type");
    Rejects(f, Ras(1, 1, 16, 1, "", "01020300"), Error::unsupported_variant, "depth 16");
    Rejects(f, Ras(1, 1, 4, 1, "", "0100"), Error::unsupported_variant, "depth 4 without a map");
    Rejects(f, Ras(1, 1, 8, 1, "010203", "0000", 2), Error::unsupported_variant, "raw map");
    Rejects(f, Ras(1, 1, 8, 1, "010203", "0000", 3), Error::invalid_header, "map type 3");
    Rejects(f, Ras(1, 1, 8, 1, "01020304", "0000"), Error::invalid_header, "map length");
    Rejects(f, Ras(1, 1, 8, 1, "010203", "0100"), Error::invalid_data, "index outside the map");
    Rejects(f, Ras(2, 1, 8, 2, "", "800501"), Error::invalid_run, "run past the end");
    Rejects(f, Ras(0, 1, 8, 1, "", "00"), Error::invalid_dimensions, "zero width");
    Rejects(f, Ras(8192, 1024, 24, 2, "", "80ff00"), Error::truncated, "implausible RLE expansion");
    Rejects(f, Ras(0xffffffff, 0xffffffff, 32, 1, "", "00"), Error::limit_exceeded, "huge dimensions");
    Rejects(f, Text("GIF89a"), Error::wrong_magic, "wrong magic");
    auto b = Ras(1, 1, 24, 1, "", "01020300");
    Set32(b, 28, 0xfffffff0);
    Rejects(f, b, Error::invalid_header, "map length without a map");
    Set32(b, 24, 2);
    Rejects(f, b, Error::truncated, "huge raw map");

    auto clear = Make(Kind::color, 2, 2, 5);
    for (std::size_t i = 3; i < clear.rgba8.size(); i += 4) clear.rgba8[i] = 0;
    const auto encoded = li::Encode(f, clear);
    Check(bool(encoded) && Reported(encoded.report, "lossy_output") == "true", "all-transparent output not marked lossy");
    Check(Pixels(f, encoded.bytes, "forced alpha", {li::RasAlpha::use}).rgba8 == clear.rgba8, "all-transparent image lost");
}

void Sgi() {
    const auto f = Format::sgi;
    Expect(f, SgiFixture("01da0002000100020000", "00ff8080"), 2, 1, "010101ff808080ff", "one-dimensional 16-bit gray"); // 255/257 = 0.99
    Expect(f, SgiFixture("01da000100020001000200ff", "1020"), 1, 2, "202020ff101010ff", "rows are bottom-up, dimension 2 ignores the channel count");
    Expect(f, SgiFixture("01da00010003000100010002", "4080"), 1, 1, "40404080", "gray with alpha");
    Expect(f, SgiFixture("01da00020003000100010004", "0000ffff007f0081"), 1, 1, "00ff0001", "16-bit RGBA rounds to nearest");
    // 16-bit RLE: run of three, two literals, terminator; both rows share the data.
    const std::string words = "0003ffff008200000101" "0000";
    Expect(f, SgiFixture("01da01020003000500020001", "00000210000002100000000c0000000c" + words), 5, 2,
        "ffffffffffffffffffffffff000000ff010101ffffffffffffffffffffffffff000000ff010101ff", "16-bit RLE with shared rows");
    Check(Pixels(f, SgiFixture("01da0002000100020000", "00ff8080"), "16-bit").sourceBitsPerChannel == 16, "source depth");
    auto b = FfmpegSgi();
    const auto changed = [&](std::size_t at, unsigned value) { auto c = b; c[at] = std::byte(value); return c; };
    Rejects(f, changed(0, 0), Error::wrong_magic, "magic");
    Rejects(f, changed(2, 2), Error::invalid_header, "storage");
    Rejects(f, changed(3, 3), Error::invalid_header, "sample size");
    Rejects(f, changed(5, 4), Error::invalid_header, "dimension count");
    Rejects(f, changed(11, 0), Error::invalid_header, "no channels");
    Rejects(f, changed(11, 5), Error::unsupported_variant, "five channels");
    Rejects(f, changed(107, 1), Error::unsupported_variant, "dithered");
    Rejects(f, changed(107, 3), Error::unsupported_variant, "colour map file");
    Rejects(f, changed(514, 0), Error::invalid_header, "offset into the tables");
    Rejects(f, changed(512, 0xff), Error::truncated, "offset past the end");
    Rejects(f, changed(548, 0x7f), Error::truncated, "length past the end");
    Rejects(f, changed(551, 1), Error::invalid_run, "row too short");
    Rejects(f, changed(584, 6), Error::invalid_run, "run past the row");
    Rejects(f, changed(584, 0), Error::invalid_run, "early terminator");
    Rejects(f, changed(584, 4), Error::invalid_run, "row not filled");
    b.resize(500);
    Rejects(f, b, Error::truncated, "short header");
    auto gray = Make(Kind::alpha, 3, 3, 9);
    Check(li::Encode(f, gray).bytes[11] == std::byte{4} && li::Encode(f, Make(Kind::gray, 3, 3, 1)).bytes[11] == std::byte{1}
        && li::Encode(f, Make(Kind::color, 3, 3, 1)).bytes[11] == std::byte{3}, "channel selection");
}

void Xbm() {
    const auto f = Format::xbm;
    const std::string b = "000000ff", w = "ffffffff";
    Expect(f, Text("#define width 3\r\n#define height 2\r\nstatic const char x[2] PROGMEM = { 5, 0x02 }"), 3, 2, b + w + b + w + b + w, "bare names, decimal, no semicolon");
    Expect(f, Text("/* c { */ #define a_width 3 /* w */\n//x\n#define a_height 1\n#define a_x_hot -1\n#define a_y_hot 0\n#include <x>\nstatic char a_bits[] = { -127, };"),
        3, 1, b + w + w, "comments, hotspot, negative and trailing comma");
    Expect(f, Text("#define a_width 17\n#define a_height 1\nstatic unsigned short a_bits[] = {0x0001, 0x0001};"), 17, 1,
        b + std::string([&] { std::string s; for (int i = 0; i < 15; ++i) s += w; return s; }()) + b, "X10 words");
    Expect(f, Text("#define a_width 2\n#define a_height 1\nstatic char a_bits[] = {012U, 0x7};x"), 2, 1, w + b, "octal, suffix, extra data");
    Expect(f, Text("#define foo-ref_width 3\n#define foo-ref_height 1\nstatic char foo-ref_bits[] = {'\\x05'};"), 3, 1, b + w + b, "file-name identifiers and character literals");
    for (const std::string_view bad : {"'\\x'", "'a'", "'\\x123'", "'\\x1", "'\\xgg'", "'"})
        Rejects(f, "#define a_width 3\n#define a_height 1\nstatic char a_bits[] = {" + std::string(bad) + "};", Error::invalid_data, "character literal " + std::string(bad));
    const auto extra = li::Decode(f, Text("#define a_width 2\n#define a_height 1\n#define a_x_hot 1\n#define Q 1\nstatic char a_bits[] = {1, 0x7};x"));
    Check(Reported(extra.report, "extra_elements_ignored") == "1" && Reported(extra.report, "trailing_bytes_ignored") == "1"
        && Reported(extra.report, "hotspot_dropped") == "true" && Reported(extra.report, "other_defines_ignored") == "1", "XBM report");
    const std::string head = "#define a_width 9\n#define a_height 1\n";
    Rejects(f, "", Error::wrong_magic, "empty");
    Rejects(f, "hello", Error::wrong_magic, "text");
    Rejects(f, "int main() { return 0; }", Error::wrong_magic, "C program");
    Rejects(f, "#define a_width x\n", Error::invalid_header, "bad width");
    Rejects(f, "#define a_width 8\n#define a_height 1\n#define b_width 16\n#define b_height 1\nstatic char a[] = {1};\nstatic char b[] = {1,2};",
        Error::invalid_header, "conflicting widths");
    Expect(f, Text("#define a_width 1\n#define a_height 1\n#define m_width 1\n#define m_height 1\nstatic char a[] = {1};static char m[] = {1};"), 1, 1, b, "equal repeated defines");
    Rejects(f, "#define a_width 0\n#define a_height 1\nchar a[] = {1};", Error::invalid_dimensions, "zero width");
    Rejects(f, "#define a_width 99999\n#define a_height 1\nchar a[] = {1};", Error::limit_exceeded, "too wide");
    Rejects(f, head + "static int a[] = {1, 2};", Error::unsupported_variant, "int elements");
    Rejects(f, head + "struct a = {1, 2};", Error::invalid_header, "no array");
    Rejects(f, head + "static char a[] = {1};", Error::truncated, "too few elements");
    Rejects(f, head + "static char a[] = {0x01, 0x100};", Error::invalid_data, "element too large");
    Rejects(f, head + "static char a[] = {0x01, 0xzz};", Error::invalid_data, "not a number");
    Rejects(f, head + "static char a[] = {0x01 0x02};", Error::invalid_data, "missing comma");
    Rejects(f, head + "static char a[] = {0x01, 0x02", Error::truncated, "no closing brace");
    Rejects(f, head + "/* open", Error::truncated, "open comment");
}

std::string Xpm(std::string_view body) { return "/* XPM */\nstatic char *a[] = {\n" + std::string(body) + "};\n"; }
std::string XpmColor(std::string_view color) { return Xpm("\"1 1 1 1\",\"a " + std::string(color) + "\",\"a\""); }
void XpmReader() {
    const auto f = Format::xpm;
    const auto color = [&](std::string_view text, std::string_view rgba) { Expect(f, Text(XpmColor(text)), 1, 1, rgba, "XPM colour " + std::string(text)); };
    color("c None", "00000000");
    color("c none", "00000000");
    color("c #a1B2c3", "a1b2c3ff");
    color("c #1f8", "11ff88ff");
    color("c #123456789", "124578ff"); // 0x123, 0x456 and 0x789 of 0xfff
    color("c #ffff00008080", "ff0080ff");
    color("c #7fff7f7f0081", "7f7f01ff");
    color("c rgb:f/80/0000", "ff8000ff");
    color("c Light Goldenrod Yellow", "fafad2ff");
    color("c gray50", "7f7f7fff");
    color("c GREEN", "00ff00ff");
    color("m white g gray c red", "ff0000ff");
    color("m white g4 black g gray", "bebebeff");
    color("m white g4 black", "000000ff");
    color("s c c red", "ff0000ff");
    color("s None m black", "000000ff");
    color("c nosuchcolour m black", "000000ff");
    color("\tc\tblue\ts\tbackground", "0000ffff");
    Check(Pixels(f, Text(XpmColor("c #7fff7f7f0081")), "deep").sourceBitsPerChannel == 16
        && Pixels(f, Text(XpmColor("c #7f7f7f7f0101")), "shallow").sourceBitsPerChannel == 8, "XPM depth");
    for (const std::string_view bad : {"c #12", "c #12345", "c #gggggg", "c nosuchcolour", "s None", "c %hsv", "c rgb:1/2", "c rgb:12345/1/1", "c"})
        Rejects(f, XpmColor(bad), Error::unknown_color, "XPM colour " + std::string(bad));
    Rejects(f, XpmColor("red"), Error::invalid_data, "no colour key");

    Expect(f, Text(Xpm("/* v */\"2 2 2 3 1 0 XPMEXT\"\n\"ab  c red\" // no comma\n\"a c c blue\",\n#pragma x\n\"ab ab \",\n\"a cab zz\",\"XPMEXT n d\",\"more\",\"XPMENDEXT\"")),
        2, 2, "ff0000ffff0000ff0000ffffff0000ff", "XPM extensions, hotspot, missing commas");
    const auto report = li::Decode(f, Text(Xpm("\"1 1 2 1 0 0 XPMEXT\",\"a s x c red\",\"a c #123\",\"ab\",\"XPMEXT n d\",\"more\",\"XPMENDEXT\",\"tail\"") + "x")).report;
    Check(Reported(report, "extensions_dropped") == "1" && Reported(report, "extra_strings_ignored") == "1" && Reported(report, "extra_row_bytes_ignored") == "1"
        && Reported(report, "repeated_palette_keys") == "1" && Reported(report, "symbolic_names_dropped") == "1"
        && Reported(report, "hotspot_dropped") == "true" && Reported(report, "trailing_bytes_ignored") == "1", "XPM report");
    Expect(f, Text("! XPM2\n! a comment\n2 2 2 1\n! c red\nb c None\n!b\nb!\n"), 2, 2, "ff0000ff0000000000000000ff0000ff", "XPM2");
    Expect(f, Text("static const char *const a[] = {\"1 1 1 1\",\"a c red\",\"a\"}"), 1, 1, "ff0000ff", "no XPM comment");
    Expect(f, Text("/* XPM */static char *a = {\"1 1 1 1 -3 4\",\"a c red\",\"a\"}"), 1, 1, "ff0000ff", "pointer declaration and negative hotspot");
    Rejects(f, Xpm("\"1 1 1 1 - 4\",\"a c red\",\"a\""), Error::invalid_header, "hotspot without digits");

    Rejects(f, "", Error::wrong_magic, "empty");
    Rejects(f, "int x = 1;", Error::wrong_magic, "text");
    Rejects(f, "#define a_format 1\n#define a_width 1\nstatic char *a_colors[] = {\"a\",\"red\"};", Error::unsupported_variant, "XPM1");
    Rejects(f, Xpm(""), Error::truncated, "no strings");
    Rejects(f, Xpm("\"1 1 1\""), Error::invalid_header, "three values");
    Rejects(f, Xpm("\"1 1 1 1 1\""), Error::invalid_header, "five values");
    Rejects(f, Xpm("\"-1 1 1 1\""), Error::invalid_header, "negative width");
    Rejects(f, Xpm("\"1 1 99999999999 1\""), Error::invalid_header, "number too large");
    Rejects(f, Xpm("\"1 1 0 1\""), Error::invalid_header, "no colours");
    Rejects(f, Xpm("\"1 1 1 0\""), Error::invalid_header, "no characters");
    Rejects(f, Xpm("\"1 1 1 1025\""), Error::limit_exceeded, "characters per pixel");
    Rejects(f, Xpm("\"0 1 1 1\",\"a c red\",\"\""), Error::invalid_dimensions, "zero width");
    Rejects(f, Xpm("\"9000 1 1 1\",\"a c red\",\"a\""), Error::limit_exceeded, "too wide");
    Rejects(f, Xpm("\"4096 2048 1 1\",\"a c red\",\"a\""), Error::truncated, "declared size not backed by the file");
    Rejects(f, Xpm("\"1 1 1000000 1\",\"a c red\",\"a\""), Error::truncated, "declared colours not backed by the file");
    Rejects(f, Xpm("\"1 1 4294967295 1\",\"a c red\",\"a\""), Error::limit_exceeded, "more colours than the limit");
    Rejects(f, Xpm("\"1 2 1 1\",\"a c red\",\"a\"/*              */"), Error::truncated, "missing row");
    Rejects(f, Xpm("\"2 1 1 1\",\"a c red\",\"a\""), Error::invalid_data, "short row");
    Rejects(f, Xpm("\"1 1 1 1\",\"a c red\",\"b\""), Error::invalid_data, "pixel outside the palette");
    Rejects(f, Xpm("\"1 1 1 1\",\"a c red\",x"), Error::invalid_data, "not a string");
    Rejects(f, "/* XPM */ static char *a[] = {\"1 1 1 1\",\"a c red\",\"a\"", Error::truncated, "not terminated");

    // Long keys, and the same picture through every key length.
    for (const std::size_t length : {1u, 2u, 5u, 64u, 1024u}) {
        const std::string a(length, 'a'), b = std::string(length - 1, 'a') + "b";
        Expect(f, Text(Xpm("\"2 1 2 " + std::to_string(length) + "\",\"" + a + " c red\",\"" + b + " c blue\",\"" + b + a + "\"")),
            2, 1, "0000ffffff0000ff", "XPM key length");
    }
}
Image Distinct(std::uint32_t width, std::uint32_t height) {
    Image image;
    image.width = width;
    image.height = height;
    for (std::uint32_t i = 0; i < width * height; ++i)
        for (const auto v : {i >> 16, i >> 8, i, 255u}) image.rgba8.push_back(static_cast<std::uint8_t>(v));
    return image;
}
void XpmWriter() {
    const auto f = Format::xpm;
    for (const std::uint32_t colors : {91u, 92u, 93u, 8464u, 8465u, 65535u, 65536u}) {
        auto wide = Distinct(256, (colors + 255) / 256);
        for (std::size_t i = std::size_t(colors) * 4; i < wide.rgba8.size(); ++i) wide.rgba8[i] = i % 4 == 3 ? 255 : 0;
        const auto encoded = li::Encode(f, wide);
        Check(bool(encoded) && Reported(encoded.report, "colors") == std::to_string(colors), "XPM colour count " + std::to_string(colors));
        Check(Pixels(f, encoded.bytes, "XPM palette").rgba8 == wide.rgba8, "XPM palette changed pixels");
    }
    auto many = Distinct(256, 257);
    for (std::size_t i = 65537 * 4; i < many.rgba8.size(); ++i) many.rgba8[i] = 255;
    auto over = li::Encode(f, many);
    Check(over.error == Error::color_limit && over.bytes.empty() && over.message.find("65536") != std::string_view::npos, "colour limit");
    auto full = Distinct(256, 256);
    full.rgba8.resize(full.rgba8.size() + 256 * 4);
    ++full.height;
    Check(li::Encode(f, full).error == Error::color_limit, "None counts as a colour");
    Check(li::Encode(f, Make(Kind::alpha, 4, 4, 1)).error == Error::alpha_unrepresentable, "partial alpha");
    auto hidden = Make(Kind::color, 2, 1, 1);
    hidden.rgba8[3] = 0;
    const auto encoded = li::Encode(f, hidden);
    Check(Reported(encoded.report, "transparent_colors_dropped") == "1" && Reported(encoded.report, "lossy_output") == "true", "hidden colour not reported");
}

void Wbmp() {
    const auto f = Format::wbmp;
    const std::string b = "000000ff", w = "ffffffff";
    Expect(f, Hex("00000302a040"), 3, 2, w + b + w + b + w + b, "WBMP");
    Expect(f, Hex("00808001030180"), 3, 1, w + b + b, "WBMP extension header");
    Check(Pixels(f, Hex("00008100018000000000000000000000000000000000"), "long width").width == 128, "multi-byte width");
    Rejects(f, Hex("0100030180"), Error::unsupported_variant, "type 1");
    Rejects(f, Hex("00e0030180"), Error::unsupported_variant, "parameter extension header");
    Rejects(f, Hex("0001030180"), Error::invalid_header, "reserved bits");
    Rejects(f, Hex("0000ffffffffffffff"), Error::invalid_header, "endless number");
    Rejects(f, Hex("00008fffffff7f01"), Error::limit_exceeded, "32-bit width");
    Rejects(f, Hex("0000000180"), Error::invalid_dimensions, "zero width");
    Rejects(f, Hex("00000902ffff"), Error::truncated, "short data");
    Check(li::Sniff(f, Hex("00000302a040")) && !li::Sniff(f, Hex("00000302a04000")) && !li::Sniff(f, Hex("000001000100"))
        && !li::Sniff(f, Hex("0000001866747970")), "WBMP sniff");
}
void Bilevel() {
    for (const auto f : {Format::xbm, Format::wbmp}) {
        const auto image = Make(Kind::alpha, 31, 9, 3);
        Check(li::Encode(f, image).error == Error::not_bilevel, "colour accepted as bilevel");
        auto one = Make(Kind::bilevel, 4, 4, 3);
        one.rgba8[7] = 254;
        Check(li::Encode(f, one).error == Error::not_bilevel, "transparency accepted as bilevel");
        li::EncodeOptions options;
        options.bilevelThreshold = true;
        Image ramp;
        ramp.width = 5;
        ramp.height = 1;
        ramp.rgba8 = {127, 127, 127, 255, 128, 128, 128, 255, 0, 0, 0, 0, 0, 0, 0, 255, 255, 0, 0, 255};
        const auto encoded = li::Encode(f, ramp, {}, options);
        Check(Reported(encoded.report, "bilevel_pixels_changed") == "4" && Reported(encoded.report, "lossy_output") == "true", "threshold report");
        const auto back = Pixels(f, encoded.bytes, "threshold");
        Check(back.rgba8[0] == 0 && back.rgba8[4] == 255 && back.rgba8[8] == 255 && back.rgba8[12] == 0 && back.rgba8[16] == 0, "threshold pixels");
        Check(li::Encode(f, Make(Kind::bilevel, 9, 9, 3), {}, options).report.empty(), "exact image reported as changed");
    }
}
void Farbfeld() {
    const auto f = Format::farbfeld;
    const std::string head = "6661726266656c64";
    Expect(f, Hex(head + "0000000100000001" "0080008180ffffff"), 1, 1, "000180ff", "rounding");
    // Every 16-bit value against the nearest 8-bit value computed independently.
    auto all = Hex(head + "0000008000000080");
    for (std::uint32_t v = 0; v < 65536; ++v) {
        all.push_back(std::byte(v >> 8));
        all.push_back(std::byte(v & 255));
    }
    const auto image = Pixels(f, all, "all values");
    Check(image.sourceBitsPerChannel == 16, "farbfeld depth");
    for (std::uint32_t v = 0; v < 65536; ++v) {
        const auto distance = [&](std::uint32_t c) { return c * 257 > v ? c * 257 - v : v - c * 257; };
        Check(distance(image.rgba8[v]) <= 128, "farbfeld rounding");
    }
    Rejects(f, Hex(head + "0000000100000001" "0080008180ffff"), Error::truncated, "short data");
    Rejects(f, Hex(head + "ffffffffffffffff"), Error::limit_exceeded, "huge");
    Rejects(f, Hex(head + "0000000000000001"), Error::invalid_dimensions, "zero width");
    Rejects(f, Hex("6661726266656c65"), Error::wrong_magic, "magic");
}

void Boundaries() {
    for (const auto f : allFormats) {
        const std::string id = ids[int(f)];
        const auto image = Make(Kind::bilevel, 33, 17, 4);
        const auto bytes = li::Encode(f, image).bytes;
        li::Limits limits;
        limits.maximumSourceBytes = limits.maximumOutputBytes = bytes.size();
        limits.maximumPixels = 33 * 17;
        limits.maximumDimension = 33;
        Check(Reads(f, bytes, limits) == Error::none, id + " at the limits");
        limits.maximumPixels -= 1;
        Check(Reads(f, bytes, limits) == Error::limit_exceeded && li::Encode(f, image, limits).error == Error::limit_exceeded, id + " pixel limit");
        limits.maximumPixels += 1;
        limits.maximumDimension -= 1;
        Check(Reads(f, bytes, limits) == Error::limit_exceeded && li::Encode(f, image, limits).error == Error::limit_exceeded, id + " dimension limit");
        limits.maximumDimension += 1;
        limits.maximumSourceBytes -= 1;
        Check(Reads(f, bytes, limits) == Error::source_limit, id + " source limit");
        limits = {};
        limits.maximumOutputBytes = bytes.size();
        Check(bool(li::Encode(f, image, limits)), id + " output within the limit");
        limits.maximumOutputBytes = bytes.size() - 1;
        const auto over = li::Encode(f, image, limits);
        Check(over.error == Error::output_limit && over.bytes.empty(), id + " output limit");
        auto broken = image;
        broken.rgba8.pop_back();
        Check(li::Encode(f, broken).error == Error::invalid_image && li::Encode(f, Image{}).error == Error::invalid_image, id + " inconsistent image");
    }
}
// Sources covering every storage form, used for the truncation and mutation sweeps.
std::vector<std::pair<Format, Bytes>> Corpus() {
    std::vector<std::pair<Format, Bytes>> corpus;
    registry::Registry formats;
    arken_fmt_legacyimg_register(formats);
    for (const auto& sample : formats.samples())
        for (const auto f : allFormats)
            if (sample.format == ids[int(f)]) corpus.emplace_back(f, sample.bytes);
    corpus.emplace_back(Format::sgi, FfmpegSgi());
    corpus.emplace_back(Format::sgi, li::Encode(Format::sgi, Make(Kind::alpha, 40, 3, 8, 6)).bytes);
    corpus.emplace_back(Format::ras, FfmpegRas());
    corpus.emplace_back(Format::ras, Ras(9, 2, 1, 1, "102030405060", "40000100"));
    corpus.emplace_back(Format::xbm, Text("#define a_width 17\n#define a_height 1\nstatic unsigned short a_bits[] = {0x0001, 0x0001};"));
    corpus.emplace_back(Format::xpm, li::Encode(Format::xpm, Make(Kind::mask, 12, 9, 8)).bytes);
    corpus.emplace_back(Format::xpm, Text("! XPM2\n2 2 2 1\n! c red\nb c None\n!b\nb!"));
    return corpus;
}
void Sweeps() {
    for (const auto& [f, bytes] : Corpus()) {
        const std::string id = ids[int(f)];
        (void)Pixels(f, bytes, id);
        // Bytes after the last pixel ("}", ";", an SGI terminator) may go without loss.
        std::size_t needed = bytes.size();
        const auto text = std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        if (f == Format::xbm || (f == Format::xpm && text.starts_with("/*"))) needed = text.rfind('}') + 1;
        for (std::size_t cut = 0; cut < needed; ++cut) {
            Bytes prefix(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut)); // exact allocation for ASan
            Check(Reads(f, prefix) != Error::none, id + " truncated at " + std::to_string(cut) + " accepted");
            (void)li::Sniff(f, prefix);
        }
        Random random{static_cast<std::uint32_t>(bytes.size() * 7919 + 1)};
        li::Limits limits;
        limits.maximumPixels = 1 << 20;
        for (int round = 0; round < 12000; ++round) {
            auto mutated = bytes;
            for (std::uint32_t edits = 1 + random.next(4); edits; --edits) {
                const std::size_t at = random.next(static_cast<std::uint32_t>(random.next(2) ? mutated.size() : std::min<std::size_t>(mutated.size(), 128)));
                switch (random.next(5)) {
                    case 0: mutated[at] = std::byte(random.next(256)); break;
                    case 1: mutated[at] ^= std::byte(1u << random.next(8)); break;
                    case 2: mutated[at] = mutated[random.next(static_cast<std::uint32_t>(mutated.size()))]; break;
                    case 3: mutated.insert(mutated.begin() + static_cast<std::ptrdiff_t>(at), std::byte(random.next(256))); break;
                    default: if (mutated.size() > 1) mutated.erase(mutated.begin() + static_cast<std::ptrdiff_t>(at)); break;
                }
            }
            mutated.shrink_to_fit();
            (void)li::Sniff(f, mutated);
            const auto decoded = li::Decode(f, mutated, limits);
            Check(decoded ? decoded.image.rgba8.size() == std::size_t(decoded.image.width) * decoded.image.height * 4 && !decoded.image.rgba8.empty()
                : decoded.image.rgba8.empty() && !decoded.message.empty(), id + " mutation gave a partial result");
        }
        for (int round = 0; round < 500; ++round) {
            Bytes noise(random.next(700));
            for (auto& v : noise) v = std::byte(random.next(256));
            for (std::size_t i = 0; i < std::min(noise.size(), std::size_t(random.next(40))); ++i) noise[i] = bytes[std::min(i, bytes.size() - 1)];
            (void)Reads(f, noise, limits);
        }
    }
}
void Registry() {
    registry::Registry formats;
    arken_fmt_legacyimg_register(formats);
    Check(formats.formats().size() == 6, "format count");
    const std::pair<const char*, const char*> names[] = {{"a.xbm", "xbm"}, {"a.XPM", "xpm"}, {"a.sgi", "sgi"}, {"a.rgb", "sgi"}, {"a.rgba", "sgi"},
        {"a.bw", "sgi"}, {"a.ras", "ras"}, {"a.sun", "ras"}, {"a.wbmp", "wbmp"}, {"a.ff", "farbfeld"}};
    for (const auto& [file, id] : names) Check(formats.formatForFileName(file) && formats.formatForFileName(file)->id == id, std::string("extension of ") + file);
    for (const auto* id : ids)
        Check(std::any_of(formats.samples().begin(), formats.samples().end(), [&](const auto& s) { return s.format == id; }), std::string("no sample for ") + id);
    registry::Options threshold;
    threshold.set("bilevel", "threshold");
    for (const auto& sample : formats.samples()) {
        for (const auto& info : formats.formats())
            Check(info.sniff(sample.bytes) == (info.id == sample.format), info.id + " sniff of " + sample.name);
        for (const auto* id : ids) {
            const bool bilevel = !std::strcmp(id, "xbm") || !std::strcmp(id, "wbmp");
            const auto converted = formats.convert(sample.format, id, sample.bytes, bilevel ? threshold : registry::Options{});
            const std::string what = sample.name + " to " + id;
            if (sample.name == "rgba16" && !std::strcmp(id, "xpm")) {
                Check(converted.failure && converted.failure->code == "alpha_unrepresentable", what);
                continue;
            }
            Check(bool(converted), what + " failed: " + (converted.failure ? converted.failure->message : ""));
            Check(converted.mediaType == formats.format(id)->mediaType && converted.route == "decode:image:encode", what + " route");
            Check(formats.convert(sample.format, id, sample.bytes, bilevel ? threshold : registry::Options{}).bytes == converted.bytes, what + " determinism");
            const auto viaFarbfeld = [&](const char* from, std::span<const std::byte> b) { return formats.convert(from, "farbfeld", b).bytes; };
            if (!bilevel) Check(viaFarbfeld(id, converted.bytes) == viaFarbfeld(sample.format.c_str(), sample.bytes), what + " changed pixels");
        }
    }
    const auto& xbm = formats.samples().front().bytes;
    const auto code = [&](const char* to, const char* option, const char* value, registry::Limits limits = {}) {
        registry::Options options;
        if (option) options.set(option, value);
        const auto result = formats.convert("xbm", to, xbm, options, limits);
        return result.failure ? result.failure->code : std::string("none");
    };
    Check(code("sgi", "sgi_rle", "maybe") == "invalid_options" && code("sgi", "sgi_rle", "false") == "none", "sgi_rle option");
    Check(code("wbmp", "bilevel", "dither") == "invalid_options" && code("ras", "bilevel", "strict") == "invalid_options", "bilevel option");
    Check(code("farbfeld", "quality", "5") == "invalid_options", "unknown option");
    registry::Limits limits;
    limits.maximumModelBytes = 9 * 2 * 4;
    Check(code("farbfeld", nullptr, nullptr, limits) == "none", "model limit boundary");
    limits.maximumModelBytes -= 1;
    Check(code("farbfeld", nullptr, nullptr, limits) == "limit_exceeded", "model limit");
    limits = {};
    const auto palette = Text(Xpm("\"1 1 3 1\",\"a c red\",\"b c red\",\"c c red\",\"a\""));
    limits.maximumItems = 3;
    Check(bool(formats.convert("xpm", "sgi", palette, {}, limits)), "palette limit boundary");
    limits.maximumItems = 2;
    const auto crowded = formats.convert("xpm", "sgi", palette, {}, limits);
    Check(crowded.failure && crowded.failure->code == "limit_exceeded", "palette limit");
    limits = {};
    limits.maximumOutputBytes = 100;
    Check(code("farbfeld", nullptr, nullptr, limits) == "output_limit", "output limit");
}

// --convert FROM TO IN OUT [NAME=VALUE...]: one registry conversion, for tests/oracle.py.
int Convert(int argc, char** argv) {
    registry::Registry formats;
    arken_fmt_legacyimg_register(formats);
    std::ifstream in(argv[4], std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    registry::Options options;
    for (int i = 6; i < argc; ++i) {
        const std::string option = argv[i];
        options.set(option.substr(0, option.find('=')), option.substr(option.find('=') + 1));
    }
    const auto result = formats.convert(argv[2], argv[3], std::as_bytes(std::span(text)), options);
    if (!result) {
        std::printf("%s: %s\n", result.failure->code.c_str(), result.failure->message.c_str());
        return 3;
    }
    std::ofstream(argv[5], std::ios::binary).write(reinterpret_cast<const char*>(result.bytes.data()), static_cast<std::streamsize>(result.bytes.size()));
    for (const auto& [name, value] : result.report) std::printf("%s=%s ", name.c_str(), value.c_str());
    return 0;
}
}
int main(int argc, char** argv) {
    if (argc > 5 && !std::strcmp(argv[1], "--convert")) return Convert(argc, argv);
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(li::revision).c_str()); return 0; }
    try {
        RoundTrips(); Oracles(); SunRaster(); Sgi(); Xbm(); XpmReader(); XpmWriter(); Wbmp(); Bilevel(); Farbfeld(); Boundaries(); Sweeps(); Registry();
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("Legacy raster format checks passed: %u\n", checks);
    return 0;
}
