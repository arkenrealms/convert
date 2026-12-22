#include "arken_fmt_psd_v1/psd.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace psd = arken::fmt::psd;
namespace registry = arken::file_conversion::v1::registry;
using Bytes = std::vector<std::byte>;
using Pixels = std::vector<std::uint8_t>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
void Be(Bytes& out, std::uint64_t value, unsigned width) {
    while (width--) out.push_back(width < 8 ? std::byte((value >> (8 * width)) & 0xff) : std::byte{0});
}
void Join(Bytes& out, const Bytes& more) { out.insert(out.end(), more.begin(), more.end()); }

// A PackBits writer independent of the reader: literals, runs and no-op bytes.
Bytes Pack(std::span<const std::byte> row, bool noops) {
    Bytes out;
    for (std::size_t at = 0; at < row.size();) {
        std::size_t run = 1;
        while (at + run < row.size() && run < 128 && row[at + run] == row[at]) ++run;
        if (noops) out.push_back(std::byte{128});
        if (run > 1) {
            Be(out, 257 - run, 1);
            out.push_back(row[at]);
            at += run;
            continue;
        }
        std::size_t literal = 1;
        while (at + literal < row.size() && literal < 128 && (at + literal + 1 >= row.size() || row[at + literal] != row[at + literal + 1])) ++literal;
        Be(out, literal - 1, 1);
        out.insert(out.end(), row.begin() + std::ptrdiff_t(at), row.begin() + std::ptrdiff_t(at + literal));
        at += literal;
    }
    return out;
}
struct Source {
    unsigned version = 1, channels = 3, width = 2, height = 2, depth = 8, mode = 3, compression = 0;
    Bytes colourData, resources, layers; // section contents
    Bytes planes;                        // uncompressed planar samples
    bool noops = false;
    [[nodiscard]] Bytes build() const {
        Bytes out;
        Be(out, 0x38425053, 4);
        Be(out, version, 2);
        Be(out, 0, 6);
        Be(out, channels, 2);
        Be(out, height, 4);
        Be(out, width, 4);
        Be(out, depth, 2);
        Be(out, mode, 2);
        Be(out, colourData.size(), 4);
        Join(out, colourData);
        Be(out, resources.size(), 4);
        Join(out, resources);
        Be(out, layers.size(), version == 2 ? 8 : 4);
        Join(out, layers);
        Be(out, compression, 2);
        if (compression != 1) {
            Join(out, planes);
            return out;
        }
        const std::size_t row = (std::size_t(width) * depth + 7) / 8;
        Bytes body;
        for (std::size_t at = 0; at < planes.size(); at += row) {
            const auto packed = Pack(std::span(planes).subspan(at, row), noops);
            Be(out, packed.size(), version == 2 ? 4 : 2);
            Join(body, packed);
        }
        Join(out, body);
        return out;
    }
    Source& resource(unsigned id, const Bytes& data, const std::string& name = "") {
        Be(resources, 0x3842494d, 4);
        Be(resources, id, 2);
        Be(resources, name.size(), 1);
        for (const char c : name) resources.push_back(std::byte(c));
        if (!(name.size() & 1)) Be(resources, 0, 1);
        Be(resources, data.size(), 4);
        Join(resources, data);
        if (data.size() & 1) Be(resources, 0, 1);
        return *this;
    }
    Source& layerCount(int count) {
        layers.clear();
        Be(layers, 2, version == 2 ? 8 : 4);
        Be(layers, static_cast<std::uint16_t>(count), 2);
        return *this;
    }
    Source& samples(std::initializer_list<std::uint32_t> values) {
        planes.clear();
        for (const auto v : values) Be(planes, v, depth == 1 ? 1 : depth / 8);
        return *this;
    }
    Source& floats(std::initializer_list<float> values) {
        planes.clear();
        for (const auto v : values) Be(planes, std::bit_cast<std::uint32_t>(v), 4);
        return *this;
    }
};
Source Make(unsigned mode, unsigned channels, unsigned depth, unsigned width, unsigned height) {
    Source s;
    s.mode = mode;
    s.channels = channels;
    s.depth = depth;
    s.width = width;
    s.height = height;
    return s;
}
psd::DecodeResult Good(const Bytes& bytes, const std::string& what, psd::AlphaPolicy policy = psd::AlphaPolicy::first) {
    auto result = psd::Decode(bytes, policy);
    Check(bool(result), what + ": " + std::string(psd::ErrorCode(result.error)));
    Check(result.image.rgba8.size() == std::size_t(result.image.width) * result.image.height * 4, what + ": size");
    return result;
}
void Expect(const Bytes& bytes, const Pixels& expected, const std::string& what, unsigned tolerance = 0,
            psd::AlphaPolicy policy = psd::AlphaPolicy::first) {
    const auto result = Good(bytes, what, policy);
    Check(result.image.rgba8.size() == expected.size(), what + ": extent");
    for (std::size_t i = 0; i < expected.size(); ++i)
        Check(unsigned(std::abs(int(result.image.rgba8[i]) - int(expected[i]))) <= tolerance,
              what + ": byte " + std::to_string(i) + " is " + std::to_string(result.image.rgba8[i]) + ", expected " + std::to_string(expected[i]));
}
void Reject(const Bytes& bytes, psd::Error error, const std::string& what, const psd::Limits& limits = {}) {
    const auto result = psd::Decode(bytes, psd::AlphaPolicy::first, limits);
    Check(result.error == error, what + ": got " + std::string(psd::ErrorCode(result.error)));
    Check(result.image.rgba8.empty() && !psd::ErrorMessage(error).empty(), what + ": partial result");
}

// Minimal ICC profiles.
void Put(Bytes& bytes, std::size_t at, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) bytes.at(at + i) = std::byte((value >> (24 - 8 * i)) & 255);
}
void IccHeader(Bytes& p, std::uint32_t deviceClass, std::uint32_t space, std::uint32_t pcs, std::uint32_t tags) {
    Put(p, 0, std::uint32_t(p.size()));
    Put(p, 8, 0x02100000);
    Put(p, 12, deviceClass);
    Put(p, 16, space);
    Put(p, 20, pcs);
    Put(p, 36, 0x61637370);
    Put(p, 68, 63190);
    Put(p, 72, 65536);
    Put(p, 76, 54061);
    Put(p, 128, tags);
}
// sRGB primaries, optionally with red and blue swapped, and linear curves.
Bytes RgbProfile(bool swapped) {
    Bytes p(348);
    IccHeader(p, 0x6d6e7472, 0x52474220, 0x58595a20, 6);
    const std::uint32_t tags[] = {0x7258595a, 0x6758595a, 0x6258595a, 0x72545243, 0x67545243, 0x62545243};
    const double xyz[][3] = {{0.4360747, 0.2225045, 0.0139322}, {0.3850649, 0.7168786, 0.0971045}, {0.1430804, 0.0606169, 0.7141733}};
    std::size_t at = 204;
    for (unsigned i = 0; i < 6; ++i) {
        Put(p, 132 + 12 * i, tags[i]);
        Put(p, 136 + 12 * i, std::uint32_t(at));
        Put(p, 140 + 12 * i, i < 3 ? 20 : 12);
        if (i < 3) {
            Put(p, at, 0x58595a20);
            for (unsigned c = 0; c < 3; ++c) Put(p, at + 8 + 4 * c, std::uint32_t(std::lround(xyz[swapped ? 2 - i : i][c] * 65536)));
            at += 20;
        } else {
            Put(p, at, 0x63757276);
            at += 28;
        }
    }
    return p;
}
Bytes GrayProfile() {
    Bytes p(156);
    IccHeader(p, 0x6d6e7472, 0x47524159, 0x58595a20, 1);
    Put(p, 132, 0x6b545243);
    Put(p, 136, 144);
    Put(p, 140, 12);
    Put(p, 144, 0x63757276);
    return p;
}
// CMYK, Lab PCS, one lut8 A2B0 whose result depends on K only: no K is white, full K is black.
Bytes CmykProfile() {
    constexpr std::size_t tag = 48 + 4 * 256 + 16 * 3 + 3 * 256;
    Bytes p(144 + tag);
    IccHeader(p, 0x70727472, 0x434d594b, 0x4c616220, 1);
    Put(p, 132, 0x41324230);
    Put(p, 136, 144);
    Put(p, 140, std::uint32_t(tag));
    std::size_t at = 144;
    Put(p, at, 0x6d667431);
    p[at + 8] = std::byte{4};
    p[at + 9] = std::byte{3};
    p[at + 10] = std::byte{2};
    for (unsigned i = 0; i < 3; ++i) Put(p, at + 12 + i * 16, 0x00010000);
    at += 48;
    for (unsigned c = 0; c < 4; ++c)
        for (unsigned i = 0; i < 256; ++i) p[at++] = std::byte(i);
    for (unsigned entry = 0; entry < 16; ++entry) {
        p[at++] = std::byte((entry & 1) ? 0 : 255);
        p[at++] = std::byte{128};
        p[at++] = std::byte{128};
    }
    for (unsigned c = 0; c < 3; ++c)
        for (unsigned i = 0; i < 256; ++i) p[at++] = std::byte(i);
    return p;
}
std::uint8_t Srgb(double linear) {
    linear = std::clamp(linear, 0.0, 1.0);
    return std::uint8_t(std::lround(255 * (linear <= 0.0031308 ? 12.92 * linear : 1.055 * std::pow(linear, 1 / 2.4) - 0.055)));
}

void Modes() {
    for (const unsigned version : {1u, 2u})
        for (const unsigned compression : {0u, 1u}) {
            const std::string tag = " v" + std::to_string(version) + " c" + std::to_string(compression);
            const auto expect = [&](Source s, const Pixels& expected, const std::string& what, unsigned tolerance = 0) {
                s.version = version;
                s.compression = compression;
                Expect(s.build(), expected, what + tag, tolerance);
                s.noops = true;
                Expect(s.build(), expected, what + tag + " with no-ops", tolerance);
            };
            expect(Make(3, 3, 8, 2, 2).samples({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}),
                {1, 5, 9, 255, 2, 6, 10, 255, 3, 7, 11, 255, 4, 8, 12, 255}, "rgb8");
            expect(Make(3, 3, 16, 2, 1).samples({0, 65535, 128, 129, 32768, 32639}),
                {0, 0, 128, 255, 255, 1, 127, 255}, "rgb16 rounding");
            expect(Make(3, 3, 32, 3, 1).floats({0, 1, 0.5f, 0.0031308f, 0.2f, 4, 0.18f, -1, 0}),
                {0, 10, 118, 255, 255, 124, 0, 255, 188, 255, 0, 255}, "rgb32 linear");
            expect(Make(1, 1, 8, 3, 1).samples({0, 77, 255}), {0, 0, 0, 255, 77, 77, 77, 255, 255, 255, 255, 255}, "gray8");
            expect(Make(1, 1, 16, 1, 1).samples({0x8080}), {128, 128, 128, 255}, "gray16");
            expect(Make(1, 1, 32, 1, 1).floats({0.5f}), {188, 188, 188, 255}, "gray32");
            expect(Make(8, 1, 8, 1, 1).samples({9}), {9, 9, 9, 255}, "duotone");
            // Bit set = black, first pixel in the high bit, rows padded to a byte.
            Pixels bits;
            for (const unsigned v : {0, 255, 0, 255, 0, 255, 0, 255, 255, 0})
                for (unsigned c = 0; c < 4; ++c) bits.push_back(std::uint8_t(c == 3 ? 255 : v));
            expect(Make(0, 1, 1, 10, 1).samples({0xaa, 0x40}), bits, "bitmap");
            // Stored inverted: 255 is no ink.
            expect(Make(4, 4, 8, 4, 1).samples({255, 0, 255, 200, 255, 255, 255, 100, 255, 255, 255, 50, 255, 255, 0, 128}),
                {255, 255, 255, 255, 0, 255, 255, 255, 0, 0, 0, 255, 100, 50, 25, 255}, "cmyk8");
            expect(Make(4, 4, 16, 2, 1).samples({65535, 0, 65535, 65535, 65535, 65535, 65535, 32768}),
                {255, 255, 255, 255, 0, 128, 128, 255}, "cmyk16");
            // CIE Lab D50 of sRGB white, black, red (54.29, 80.81, 69.89) and mid gray.
            expect(Make(9, 3, 8, 4, 1).samples({255, 0, 138, 137, 128, 128, 209, 128, 128, 128, 198, 128}),
                {255, 255, 255, 255, 0, 0, 0, 255, 255, 0, 0, 255, 128, 128, 128, 255}, "lab8", 2);
            expect(Make(9, 3, 16, 2, 1).samples({65535, 35578, 32768, 53456, 32768, 50660}),
                {255, 255, 255, 255, 255, 0, 0, 255}, "lab16", 1);
        }
    Check(Good(Make(3, 3, 32, 3, 1).floats({0, 1, std::nanf(""), 0, 0, INFINITY, 0, -1, 0}).build(), "clip").info.clippedSamples == 3, "clipped samples not counted");
    // Version 1 writers sometimes store an unknown-length tail: counted, not read.
    auto tail = Make(3, 3, 8, 1, 1).samples({1, 2, 3}).build();
    Be(tail, 7, 3);
    Check(Good(tail, "tail").info.trailingBytes == 3, "trailing bytes not counted");
}
void Palettes() {
    auto s = Make(2, 1, 8, 3, 1).samples({0, 200, 255});
    for (unsigned c = 0; c < 3; ++c)
        for (unsigned i = 0; i < 256; ++i) Be(s.colourData, c == 0 ? i : c == 1 ? 255 - i : i / 2, 1);
    Expect(s.build(), {0, 255, 0, 255, 200, 55, 100, 255, 255, 0, 127, 255}, "indexed");
    auto transparent = s;
    Bytes index;
    Be(index, 200, 2);
    transparent.resource(1047, index, "odd");
    Expect(transparent.build(), {0, 255, 0, 255, 200, 55, 100, 0, 255, 0, 127, 255}, "indexed transparency");
    Expect(transparent.build(), {0, 255, 0, 255, 200, 55, 100, 255, 255, 0, 127, 255}, "indexed ignored transparency", 0, psd::AlphaPolicy::ignore);
    auto extra = transparent;
    extra.channels = 2;
    extra.samples({0, 200, 255, 10, 20, 30});
    Expect(extra.build(), {0, 255, 0, 10, 200, 55, 100, 20, 255, 0, 127, 30}, "indexed with alpha channel");
    auto profiled = s;
    profiled.resource(1039, RgbProfile(true));
    const auto converted = Good(profiled.build(), "indexed icc");
    Check(converted.info.profile == psd::ProfileUse::applied && converted.image.rgba8[4] == Srgb(100 / 255.0)
        && converted.image.rgba8[6] == Srgb(200 / 255.0), "indexed profile not applied");
    s.colourData.pop_back();
    Reject(s.build(), psd::Error::invalid_palette, "short palette");
}
void Alpha() {
    // Not a transparent composite: the first extra channel is taken as it is.
    auto s = Make(3, 5, 8, 2, 1).samples({10, 20, 30, 40, 50, 60, 0, 128, 1, 2});
    auto result = Good(s.build(), "rgba");
    Check(result.image.rgba8 == Pixels{10, 30, 50, 0, 20, 40, 60, 128} && result.info.alpha == psd::AlphaSource::extraChannel
        && result.info.droppedChannels == 1 && !result.info.unmattedPixels, "extra channel alpha");
    result = Good(s.build(), "transparency only", psd::AlphaPolicy::transparency);
    Check(result.image.rgba8 == Pixels{10, 30, 50, 255, 20, 40, 60, 255} && result.info.droppedChannels == 2, "alpha not ignored");
    // A negative layer count marks a composite blended onto white: colour 40 at half cover is stored as 147.
    for (const unsigned depth : {8u, 16u}) {
        const std::uint32_t scale = depth == 16 ? 257 : 1;
        auto merged = Make(3, 4, depth, 3, 1).samples({147 * scale, 255 * scale, 9 * scale, 255 * scale, 255 * scale, 9 * scale,
            127 * scale, 255 * scale, 9 * scale, 128 * scale, 0, 255 * scale}).layerCount(-2);
        result = Good(merged.build(), "merged");
        Check(result.info.alpha == psd::AlphaSource::mergedTransparency && result.info.layers == 2 && result.info.unmattedPixels == 1, "merged transparency missed");
        Check(result.image.rgba8 == Pixels{40, 255, 0, 128, 255, 255, 255, 0, 9, 9, 9, 255}, "matte not removed");
        result = Good(merged.build(), "merged ignored", psd::AlphaPolicy::ignore);
        Check(result.image.rgba8 == Pixels{147, 255, 127, 255, 255, 255, 255, 255, 9, 9, 9, 255}, "ignored alpha changed colour");
    }
    auto real = Make(3, 4, 32, 1, 1).floats({0.75f, 1, 0.5f, 0.5f}).layerCount(-1);
    Expect(real.build(), {188, 255, 0, 128}, "merged float");
    auto grayMerged = Make(1, 2, 8, 1, 1).samples({147, 128}).layerCount(-1);
    Expect(grayMerged.build(), {40, 40, 40, 128}, "merged gray");
    auto cmykMerged = Make(4, 5, 8, 1, 1).samples({147, 255, 255, 255, 128}).layerCount(-1);
    Expect(cmykMerged.build(), {40, 255, 255, 128}, "merged cmyk");
    // Lab white keeps its neutral chroma when the matte is removed.
    auto labMerged = Make(9, 4, 8, 1, 1).samples({127, 128, 128, 128}).layerCount(-1);
    Expect(labMerged.build(), {0, 0, 0, 128}, "merged lab");
    // 16- and 32-bit documents keep their layers in a tagged block behind the global mask.
    for (const unsigned version : {1u, 2u}) {
        auto tagged = Make(1, 2, 16, 1, 1).samples({65535, 0});
        tagged.version = version;
        Be(tagged.layers, 0, version == 2 ? 8 : 4);
        Be(tagged.layers, 0, 4);
        Be(tagged.layers, 0x3842494d, 4);
        Be(tagged.layers, 0x50617474, 4); // Patt, three bytes padded to four
        Be(tagged.layers, 3, 4);
        Be(tagged.layers, 0, 4);
        Be(tagged.layers, 0x3842494d, 4);
        Be(tagged.layers, 0x4c723136, 4); // Lr16
        Be(tagged.layers, 2, version == 2 ? 8 : 4);
        Be(tagged.layers, 0xfffb, 2);
        result = Good(tagged.build(), "tagged layers");
        Check(result.info.layers == 5 && result.info.layerCountKnown && result.info.alpha == psd::AlphaSource::mergedTransparency, "tagged layers missed");
    }
    auto unreadable = Make(1, 1, 8, 1, 1).samples({3});
    Be(unreadable.layers, 0xffffffff, 4);
    Check(!Good(unreadable.build(), "unreadable layers").info.layerCountKnown, "unreadable layer section not reported");
    // A spot colour is never alpha.
    auto spot = Make(4, 5, 8, 1, 1).samples({255, 255, 255, 255, 0});
    Bytes display;
    Be(display, 1, 4);
    Be(display, 0, 10);
    Be(display, 100, 2);
    Be(display, 2, 1);
    spot.resource(1077, display);
    result = Good(spot.build(), "spot");
    Check(result.image.rgba8[3] == 255 && result.info.spotChannels == 1 && result.info.droppedChannels == 1, "spot channel became alpha");
    Expect(Make(0, 2, 1, 2, 1).samples({0x40, 0x80}).build(), {255, 255, 255, 0, 0, 0, 0, 255}, "bitmap alpha");
}
void Profiles() {
    for (const unsigned depth : {8u, 16u}) {
        const std::uint32_t scale = depth == 16 ? 257 : 1;
        auto s = Make(3, 4, depth, 1, 1).samples({100 * scale, 0, 200 * scale, 77 * scale}).resource(1039, RgbProfile(true));
        const auto result = Good(s.build(), "rgb icc");
        Check(result.info.profile == psd::ProfileUse::applied, "rgb profile not applied");
        Expect(s.build(), {Srgb(200 / 255.0), 0, Srgb(100 / 255.0), 77}, "rgb icc", 1);
        auto gray = Make(1, 1, depth, 1, 1).samples({100 * scale}).resource(1039, GrayProfile());
        const auto g = Srgb(100 / 255.0);
        Expect(gray.build(), {g, g, g, 255}, "gray icc", 1);
        auto ramp = Make(1, 1, depth, 256, 1).resource(1039, GrayProfile());
        for (std::uint32_t i = 0; i < 256; ++i) Be(ramp.planes, i * scale, depth / 8);
        const auto neutral = Good(ramp.build(), "gray ramp").image.rgba8;
        for (std::size_t i = 0; i < 1024; i += 4)
            Check(neutral[i] == neutral[i + 1] && neutral[i] == neutral[i + 2] && (!i || neutral[i] >= neutral[i - 4]), "gray is not neutral");
        auto cmyk = Make(4, 5, depth, 2, 1).samples({0, 255 * scale, 9 * scale, 9 * scale, 0, 0, 255 * scale, 0, 12 * scale, 13 * scale})
            .resource(1039, CmykProfile());
        Expect(cmyk.build(), {255, 255, 255, 12, 0, 0, 0, 13}, "cmyk icc", 1);
    }
    // 32-bit samples are linear light: only the profile's primaries matter.
    auto real = Make(3, 3, 32, 1, 1).floats({0.5f, 0, 0.18f}).resource(1039, RgbProfile(true));
    Expect(real.build(), {118, 0, 188, 255}, "float icc", 1);
    // Wrong space, damaged or tiny profiles fall back and say so.
    const std::pair<unsigned, Bytes> bad[] = {{3, GrayProfile()}, {1, RgbProfile(false)}, {4, RgbProfile(false)}, {3, Bytes(8)}, {3, Bytes(200)}};
    for (const auto& [mode, profile] : bad) {
        auto s = mode == 3 ? Make(3, 3, 8, 1, 1).samples({5, 6, 7}) : mode == 1 ? Make(1, 1, 8, 1, 1).samples({5}) : Make(4, 4, 8, 1, 1).samples({5, 6, 7, 255});
        s.resource(1039, profile);
        const auto result = Good(s.build(), "unusable icc");
        Check(result.info.profile == psd::ProfileUse::unusable && result.image.rgba8[0] == 5, "unusable profile not reported");
    }
    Check(Good(Make(8, 1, 8, 1, 1).samples({5}).resource(1039, GrayProfile()).build(), "duotone icc").info.profile
        == psd::ProfileUse::notApplicable, "duotone profile use");
}
void Rejections() {
    const auto good = Make(3, 3, 8, 2, 2).samples({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12});
    const auto patched = [&](std::size_t at, unsigned value) {
        auto bytes = good.build();
        bytes[at] = std::byte(value);
        return bytes;
    };
    Reject({}, psd::Error::truncated, "empty");
    Reject(patched(0, 'R'), psd::Error::wrong_magic, "magic");
    Reject(patched(5, 3), psd::Error::unsupported_version, "version 3");
    Reject(patched(5, 0), psd::Error::unsupported_version, "version 0");
    Check(bool(psd::Decode(patched(8, 0x20))), "reserved header bytes must be ignored"); // spaces in old files
    Reject(patched(13, 0), psd::Error::invalid_header, "zero channels");
    Reject(patched(13, 57), psd::Error::invalid_header, "57 channels");
    Reject(patched(13, 2), psd::Error::invalid_header, "two-channel RGB");
    Reject(patched(17, 0), psd::Error::invalid_header, "zero height");
    Reject(patched(21, 0), psd::Error::invalid_header, "zero width");
    Reject(patched(23, 24), psd::Error::invalid_header, "24-bit");
    Reject(patched(23, 1), psd::Error::unsupported_depth, "1-bit RGB");
    Reject(patched(25, 7), psd::Error::unsupported_mode, "multichannel");
    Reject(patched(25, 5), psd::Error::unsupported_mode, "mode 5");
    for (const auto& [mode, depth] : {std::pair{0u, 8u}, {2u, 16u}, {4u, 32u}, {9u, 32u}, {8u, 32u}}) {
        auto s = Make(mode, 4, depth, 1, 1);
        Reject(s.build(), psd::Error::unsupported_depth, "mode " + std::to_string(mode) + " depth " + std::to_string(depth));
    }
    for (const unsigned compression : {2u, 3u}) {
        auto s = good;
        s.compression = compression;
        Reject(s.build(), psd::Error::unsupported_compression, "zip");
    }
    auto s = good;
    s.compression = 4;
    Reject(s.build(), psd::Error::corrupt_data, "compression 4");
    // Damaged PackBits: short row, overlong row, literal past the row's bytes, run without a value.
    s = Make(1, 1, 8, 4, 1);
    s.compression = 1;
    const auto packed = [&](std::initializer_list<unsigned> row) {
        auto bytes = s.build();
        Be(bytes, row.size(), 2);
        for (const auto v : row) Be(bytes, v, 1);
        return bytes;
    };
    Expect(packed({253, 7}), {7, 7, 7, 255, 7, 7, 7, 255, 7, 7, 7, 255, 7, 7, 7, 255}, "run");
    Reject(packed({254, 7}), psd::Error::corrupt_data, "short row");
    Reject(packed({252, 7}), psd::Error::corrupt_data, "overlong row");
    Reject(packed({253, 7, 0, 1}), psd::Error::corrupt_data, "row past its end");
    Reject(packed({3, 1, 2, 3}), psd::Error::corrupt_data, "literal past the row");
    Reject(packed({0, 1, 254}), psd::Error::corrupt_data, "run without value");
    Reject(packed({}), psd::Error::corrupt_data, "empty row");
    s = good;
    s.resource(1000, Bytes(3), "x");
    s.resources[0] = std::byte{'9'};
    Reject(s.build(), psd::Error::invalid_resources, "resource signature");
    s = good;
    s.resource(1000, Bytes(4));
    s.resources[11] = std::byte{200};
    Reject(s.build(), psd::Error::invalid_resources, "resource length");
    // Saved without a composite: the flag is off and the image is one flat colour.
    Bytes version;
    Be(version, 1, 4);
    Be(version, 0, 1);
    s = Make(3, 3, 8, 2, 1).samples({255, 255, 255, 255, 255, 255}).layerCount(3).resource(1057, version);
    for (const unsigned compression : {0u, 1u}) {
        s.compression = compression;
        Reject(s.build(), psd::Error::no_composite, "no composite");
    }
    s.samples({255, 255, 255, 255, 255, 254});
    s.compression = 0;
    Check(!Good(s.build(), "undeclared composite").info.compositeDeclared, "undeclared composite not reported");
    s.samples({255, 255, 255, 255, 255, 255}).layerCount(0);
    Check(bool(psd::Decode(s.build())), "flat document without layers rejected");
    auto missing = good.build();
    missing.resize(missing.size() - 14);
    Reject(missing, psd::Error::no_composite, "no image data section");
}
void Bounds() {
    auto s = Make(1, 1, 8, 16, 8);
    s.planes.assign(128, std::byte{9});
    const auto bytes = s.build();
    psd::Limits limits;
    limits.maximumPixels = 128;
    limits.maximumDimension = 16;
    limits.maximumSourceBytes = bytes.size();
    Check(bool(psd::Decode(bytes, psd::AlphaPolicy::first, limits)), "limits at the boundary rejected");
    auto tight = limits;
    tight.maximumPixels = 127;
    Reject(bytes, psd::Error::pixel_limit, "pixel limit", tight);
    tight = limits;
    tight.maximumDimension = 15;
    Reject(bytes, psd::Error::dimension_limit, "dimension limit", tight);
    tight = limits;
    tight.maximumSourceBytes = bytes.size() - 1;
    Reject(bytes, psd::Error::source_limit, "source limit", tight);
    for (const auto& [version, width] : {std::pair{1u, 30'000u}, {2u, 300'000u}}) {
        auto wide = Make(1, 1, 8, width, 1);
        wide.version = version;
        wide.compression = 1;
        wide.planes.assign(width, std::byte{1});
        Good(wide.build(), "widest document");
        ++wide.width;
        wide.planes.push_back(std::byte{1});
        Reject(wide.build(), psd::Error::dimension_limit, "wider than the format");
    }
    // Declared sizes far beyond the source fail before the image is allocated.
    auto bomb = Make(3, 56, 8, 300'000, 400);
    bomb.version = 2;
    auto declared = bomb.build();
    declared.resize(declared.size() + 9);
    Reject(declared, psd::Error::truncated, "raw bomb");
    bomb.compression = 1;
    declared = bomb.build();
    declared.resize(declared.size() + 9);
    Reject(declared, psd::Error::truncated, "RLE bomb");
    bomb.channels = 3;
    auto table = bomb.build();
    table.resize(table.size() + 3 * 400 * 4);
    Reject(table, psd::Error::corrupt_data, "zero row lengths");
    // 56 channels: three colours, alpha and 52 dropped.
    auto many = Make(3, 56, 8, 1, 1);
    for (unsigned i = 0; i < 56; ++i) Be(many.planes, i, 1);
    const auto result = Good(many.build(), "56 channels");
    Check(result.image.rgba8 == Pixels{0, 1, 2, 3} && result.info.droppedChannels == 52, "56 channels");
}
std::vector<Bytes> Variants() {
    std::vector<Bytes> out;
    std::uint32_t seed = 7;
    for (const auto& [mode, channels, depth] : {std::tuple{0u, 1u, 1u}, {1u, 2u, 8u}, {1u, 1u, 16u}, {2u, 1u, 8u}, {3u, 3u, 8u},
             {3u, 4u, 16u}, {3u, 4u, 32u}, {4u, 5u, 8u}, {4u, 4u, 16u}, {8u, 1u, 8u}, {9u, 4u, 8u}, {9u, 3u, 16u}})
        for (const unsigned version : {1u, 2u})
            for (const unsigned compression : {0u, 1u}) {
                auto s = Make(mode, channels, depth, 11, 5);
                s.version = version;
                s.compression = compression;
                if (mode == 2) s.colourData.assign(768, std::byte{5});
                s.resource(1039, mode == 1 ? GrayProfile() : mode == 4 ? CmykProfile() : RgbProfile(true)).layerCount(-1);
                const std::size_t size = std::size_t((11 * depth + 7) / 8) * 5 * channels;
                for (std::size_t i = 0; i < size; ++i) {
                    seed = seed * 1664525u + 1013904223u;
                    s.planes.push_back(std::byte((seed >> 20) & ((i / 7) % 2 ? 0 : 255)));
                }
                out.push_back(s.build());
            }
    return out;
}
void Sweeps() {
    std::uint32_t seed = 99;
    const auto next = [&] { return seed = seed * 1664525u + 1013904223u; };
    unsigned accepted = 0;
    for (const auto& bytes : Variants()) {
        const auto whole = Good(bytes, "variant");
        Check(psd::Decode(bytes).image.rgba8 == whole.image.rgba8, "decoding is not deterministic");
        for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
            if (cut > 700 && cut + 700 < bytes.size() && cut % 13) continue;
            const auto partial = psd::Decode(std::span(bytes).first(cut));
            Check(!partial && partial.image.rgba8.empty(), "truncated input accepted at " + std::to_string(cut));
        }
        for (unsigned round = 0; round < 1500; ++round) {
            auto mutated = bytes;
            for (unsigned i = 0, n = 1 + (next() >> 16) % 4; i < n; ++i) {
                const auto at = (next() >> 8) % (round % 3 ? mutated.size() : std::min<std::size_t>(mutated.size(), 700));
                mutated[at] = round % 2 ? std::byte((next() >> 16) & 255) : mutated[at] ^ std::byte(1u << ((next() >> 16) % 8));
            }
            psd::Limits limits;
            limits.maximumPixels = 1 << 20;
            const auto result = psd::Decode(mutated, psd::AlphaPolicy::first, limits);
            Check(result ? result.image.rgba8.size() == std::size_t(result.image.width) * result.image.height * 4
                         : result.image.rgba8.empty(), "mutation gave a partial image");
            accepted += result ? 1 : 0;
        }
    }
    Check(accepted > 1000, "the mutation sweep never reached the pixels");
}
void Registry() {
    registry::Registry formats;
    arken_fmt_psd_register(formats);
    // A raw sink stands in for the image encoders, which belong to other capsules.
    formats.addFormat({"rgba", "RGBA", "image", {"rgba"}, "application/octet-stream", {}});
    registry::Encoder sink;
    sink.format = "rgba";
    sink.model = std::string(registry::kind::image);
    sink.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        const auto& pixels = registry::ModelAs<arken::image::v1::Image>(model).rgba8;
        const auto raw = std::as_bytes(std::span(pixels));
        out.bytes.assign(raw.begin(), raw.end());
        return out;
    };
    formats.addEncoder(sink);
    Check(formats.formats().size() == 3 && formats.formatForFileName("Art.PSB") == formats.format("psb")
        && formats.formatForFileName("a.psd")->mediaType == "image/vnd.adobe.photoshop", "format lookup");
    const std::vector<Pixels> expected = {
        {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255},
        {255, 127, 127, 255, 255, 0, 0, 128, 255, 127, 127, 0, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255},
        {255, 255, 255, 255, 0, 255, 255, 255}, {}};
    Check(formats.samples().size() == expected.size(), "sample count");
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto& sample = formats.samples()[i];
        Check(formats.format(sample.format)->sniff(sample.bytes) && !formats.format(sample.format == "psd" ? "psb" : "psd")->sniff(sample.bytes), "sniff");
        const auto converted = formats.convert(sample.format, "rgba", sample.bytes);
        Check(bool(converted) && converted.route == "decode:image:encode", "sample " + sample.name + " did not convert");
        Check(formats.convert(sample.format, "rgba", sample.bytes).bytes == converted.bytes, "sample is not deterministic");
        if (!expected[i].empty())
            Check(std::ranges::equal(converted.bytes, std::as_bytes(std::span(expected[i]))), "sample " + sample.name + " pixels");
        else Check(converted.bytes.size() == 72, "bitmap sample extent");
    }
    const auto& sample = formats.samples()[1].bytes;
    for (const char* policy : {"first", "transparency", "ignore"}) {
        registry::Options options;
        options.set("alpha", policy);
        const auto converted = formats.convert("psd", "rgba", sample, options);
        Check(bool(converted) && (converted.bytes[7] == std::byte{128}) == (std::string(policy) != "ignore"), "alpha option");
    }
    registry::Options options;
    options.set("alpha", "maybe");
    Check(formats.convert("psd", "rgba", sample, options).failure->code == "invalid_options", "bad option value accepted");
    const auto converted = formats.convert("psd", "rgba", sample);
    const auto reports = [&](const char* name, const char* value) {
        return std::ranges::find(converted.report, std::pair<std::string, std::string>(name, value)) != converted.report.end();
    };
    Check(reports("alpha", "merged_transparency") && reports("layers_not_carried", "1") && reports("white_matte_removed_pixels", "1"), "report");
    // Content that is left behind is named in the report.
    const auto reported = [&](const Bytes& bytes, const registry::Options& chosen = {}) {
        const auto done = formats.convert("psd", "rgba", bytes, chosen);
        Check(bool(done), "report case did not convert");
        std::string all = ";";
        for (const auto& [name, value] : done.report) all += name + "=" + value + ";";
        return all;
    };
    auto indexed = Make(2, 2, 8, 1, 1).samples({5, 9});
    indexed.colourData.resize(768);
    indexed.resource(1047, {std::byte{0}, std::byte{5}});
    Check(reported(indexed.build()).find(";transparency_index_ignored=true;") != std::string::npos, "lost palette transparency");
    registry::Options opaque, own;
    opaque.set("alpha", "ignore");
    own.set("alpha", "transparency");
    Check(reported(indexed.build(), opaque).find(";transparency_index_ignored=true;") != std::string::npos, "ignored palette transparency");
    Check(reported(indexed.build(), own).find("transparency_index_ignored") == std::string::npos, "used palette transparency reported as lost");
    const auto withAspect = [](double ratio) {
        auto s = Make(1, 1, 8, 1, 1).samples({5});
        Bytes aspect;
        Be(aspect, 2, 4);
        Be(aspect, std::bit_cast<std::uint64_t>(ratio), 8);
        return s.resource(1064, aspect);
    };
    const auto plain = reported(withAspect(1).resource(1058, {}).build());
    for (const char* name : {"metadata_blocks_dropped", "paths_dropped", "pixel_aspect_ratio_ignored"})
        Check(plain.find(name) == std::string::npos, std::string(name) + " reported without cause");
    const auto rich = reported(withAspect(1.0926).resource(1028, Bytes(3)).resource(1058, Bytes(8)).resource(1060, Bytes(5))
        .resource(1025, Bytes(26)).resource(2000, Bytes(26), "Path 1").resource(2997, Bytes(26)).resource(2999, Bytes(4)).build());
    for (const char* entry : {";metadata_blocks_dropped=3;", ";paths_dropped=3;", ";pixel_aspect_ratio_ignored=true;"})
        Check(rich.find(entry) != std::string::npos, std::string("missing report ") + entry);
    registry::Limits limits;
    limits.maximumModelBytes = 23;
    Check(formats.convert("psd", "rgba", sample, {}, limits).failure->code == "pixel_limit", "model limit ignored");
    limits.maximumModelBytes = 24;
    Check(bool(formats.convert("psd", "rgba", sample, {}, limits)), "model limit boundary");
}
// Oracle hook for tests/oracle_compare.py: "--decode <policy> in out" writes a one-line report and raw RGBA.
int DecodeFile(const char* policy, const char* in, const char* out) {
    std::ifstream file(in, std::ios::binary);
    const std::string raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto result = psd::Decode(std::as_bytes(std::span(raw)), !std::strcmp(policy, "ignore") ? psd::AlphaPolicy::ignore
        : !std::strcmp(policy, "transparency") ? psd::AlphaPolicy::transparency : psd::AlphaPolicy::first);
    const auto& info = result.info;
    std::printf("%s %u %u mode=%s depth=%u channels=%u alpha=%u profile=%u layers=%u known=%d declared=%d trailing=%llu clipped=%llu spot=%u\n",
        std::string(psd::ErrorCode(result.error)).c_str(), result.image.width, result.image.height, std::string(psd::ModeName(info.mode)).c_str(),
        info.bitsPerChannel, info.channels, unsigned(info.alpha), unsigned(info.profile), info.layers, info.layerCountKnown,
        info.compositeDeclared, static_cast<unsigned long long>(info.trailingBytes), static_cast<unsigned long long>(info.clippedSamples), info.spotChannels);
    if (!result) return 3;
    std::ofstream(out, std::ios::binary).write(reinterpret_cast<const char*>(result.image.rgba8.data()), std::streamsize(result.image.rgba8.size()));
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(psd::revision).c_str());
            return 0;
        }
    if (argc == 5 && !std::strcmp(argv[1], "--decode")) return DecodeFile(argv[2], argv[3], argv[4]);
    try {
        Modes();
        Palettes();
        Alpha();
        Profiles();
        Rejections();
        Bounds();
        Sweeps();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("PSD format checks passed: %u\n", checks);
    return 0;
}
