#include "arken_fmt_jp2_v1/jp2.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <openjpeg.h>
#include <stdexcept>
#include <string>
namespace {
namespace jp2 = arken::fmt::jp2;
namespace registry = arken::file_conversion::v1::registry;
using Bytes = std::vector<std::byte>;
using jp2::Error;
using arken::image::v1::Image;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
void Expect(const jp2::DecodeResult& result, Error error, const std::string& what) {
    Check(result.error == error, what + ": got " + std::string(jp2::ErrorCode(result.error)));
    Check(!result || !result.image.rgba8.empty(), what + ": empty image");
    Check(bool(result) || result.image.rgba8.empty(), what + ": partial image");
}

// --- Fixtures: codestreams from the pinned library's encoder, boxes by hand ----------------
struct Plane {
    unsigned dx = 1, dy = 1, precision = 8;
    bool isSigned = false;
    std::function<int(unsigned, unsigned)> sample; // component coordinates; unsigned value before any offset
};
struct Coding {
    unsigned x0 = 0, y0 = 0, tile = 0, layers = 1, resolutions = 3;
    bool transform = false, lossy = false;
    OPJ_PROG_ORDER order = OPJ_LRCP;
    char tileParts = 0;
};
struct Buffer { Bytes bytes; std::size_t at = 0; };
OPJ_SIZE_T WriteBuffer(void* data, OPJ_SIZE_T size, void* user) {
    auto& buffer = *static_cast<Buffer*>(user);
    buffer.bytes.resize(std::max(buffer.bytes.size(), buffer.at + size));
    std::memcpy(buffer.bytes.data() + buffer.at, data, size);
    buffer.at += size;
    return size;
}
OPJ_OFF_T SkipBuffer(OPJ_OFF_T size, void* user) { static_cast<Buffer*>(user)->at += static_cast<std::size_t>(size); return size; }
OPJ_BOOL SeekBuffer(OPJ_OFF_T at, void* user) { static_cast<Buffer*>(user)->at = static_cast<std::size_t>(at); return OPJ_TRUE; }
// The image covers x0..x0+width, y0..y0+height of the reference grid.
Bytes Codestream(unsigned width, unsigned height, const std::vector<Plane>& planes, const Coding& coding = {}) {
    std::vector<opj_image_cmptparm_t> layout(planes.size());
    const auto up = [](unsigned value, unsigned step) { return (value + step - 1) / step; };
    for (std::size_t c = 0; c < planes.size(); ++c) {
        auto& p = layout[c];
        p.dx = planes[c].dx; p.dy = planes[c].dy; p.prec = planes[c].precision; p.sgnd = planes[c].isSigned;
        p.x0 = coding.x0; p.y0 = coding.y0;
        p.w = up(coding.x0 + width, p.dx) - up(coding.x0, p.dx);
        p.h = up(coding.y0 + height, p.dy) - up(coding.y0, p.dy);
    }
    auto* image = opj_image_create(static_cast<OPJ_UINT32>(planes.size()), layout.data(), OPJ_CLRSPC_UNSPECIFIED);
    image->x0 = coding.x0; image->y0 = coding.y0; image->x1 = coding.x0 + width; image->y1 = coding.y0 + height;
    for (std::size_t c = 0; c < planes.size(); ++c) {
        const int offset = planes[c].isSigned ? 1 << (planes[c].precision - 1) : 0;
        for (unsigned y = 0; y < layout[c].h; ++y)
            for (unsigned x = 0; x < layout[c].w; ++x) image->comps[c].data[y * layout[c].w + x] = planes[c].sample(x, y) - offset;
    }
    opj_cparameters_t parameters;
    opj_set_default_encoder_parameters(&parameters);
    parameters.tcp_numlayers = static_cast<int>(coding.layers);
    parameters.cp_disto_alloc = 1;
    for (unsigned l = 0; l + 1 < coding.layers; ++l) parameters.tcp_rates[l] = static_cast<float>(1u << (coding.layers - l));
    parameters.numresolution = static_cast<int>(coding.resolutions);
    parameters.irreversible = coding.lossy;
    parameters.tcp_mct = coding.transform;
    parameters.prog_order = coding.order;
    if (coding.tile) {
        parameters.tile_size_on = OPJ_TRUE;
        parameters.cp_tdx = parameters.cp_tdy = static_cast<int>(coding.tile);
    }
    if (coding.tileParts) {
        parameters.tp_on = 1;
        parameters.tp_flag = coding.tileParts;
    }
    auto* codec = opj_create_compress(OPJ_CODEC_J2K);
    auto* stream = opj_stream_create(1 << 16, OPJ_FALSE);
    Buffer buffer;
    opj_stream_set_user_data(stream, &buffer, nullptr);
    opj_stream_set_write_function(stream, WriteBuffer);
    opj_stream_set_skip_function(stream, SkipBuffer);
    opj_stream_set_seek_function(stream, SeekBuffer);
    const bool ok = opj_setup_encoder(codec, &parameters, image) && opj_start_compress(codec, image, stream)
        && opj_encode(codec, stream) && opj_end_compress(codec, stream);
    opj_stream_destroy(stream);
    opj_destroy_codec(codec);
    opj_image_destroy(image);
    Check(ok && !buffer.bytes.empty(), "fixture encoding failed");
    return buffer.bytes;
}
Bytes& Add(Bytes& out, std::uint64_t value, int bytes) {
    for (int shift = bytes * 8 - 8; shift >= 0; shift -= 8) out.push_back(static_cast<std::byte>((value >> shift) & 0xff));
    return out;
}
Bytes& Add(Bytes& out, const Bytes& more) { out.insert(out.end(), more.begin(), more.end()); return out; }
Bytes Box(std::string_view type, const Bytes& body) {
    Bytes out;
    Add(out, body.size() + 8, 4);
    for (const char c : type) out.push_back(static_cast<std::byte>(c));
    return Add(out, body);
}
Bytes Numbers(std::initializer_list<std::pair<unsigned, int>> values) {
    Bytes out;
    for (const auto& [value, bytes] : values) Add(out, value, bytes);
    return out;
}
Bytes Join(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const auto& part : parts) Add(out, part);
    return out;
}
Bytes Enumerated(unsigned space) { return Box("colr", Numbers({{1, 1}, {0, 2}, {space, 4}})); }
Bytes Profile(const Bytes& icc) { return Box("colr", Join({Numbers({{2, 1}, {0, 2}}), icc})); }
Bytes Definitions(std::initializer_list<std::array<unsigned, 3>> entries) {
    Bytes body;
    Add(body, entries.size(), 2);
    for (const auto& entry : entries)
        for (const auto value : entry) Add(body, value, 2);
    return Box("cdef", body);
}
Bytes Start(std::string_view brand = "jp2 ") {
    Bytes type;
    for (const char c : brand) type.push_back(static_cast<std::byte>(c));
    Add(type, 0, 4);
    Add(type, 0x6a703220, 4);
    return Join({Box("jP  ", Numbers({{0x0d0a870a, 4}})), Box("ftyp", type)});
}
Bytes ImageHeader(unsigned width, unsigned height, unsigned components, unsigned compression = 7) {
    return Box("ihdr", Numbers({{height, 4}, {width, 4}, {components, 2}, {7, 1}, {compression, 1}, {0, 2}}));
}
Bytes File(unsigned width, unsigned height, unsigned components, const Bytes& boxes, const Bytes& codestream, std::string_view brand = "jp2 ") {
    return Join({Start(brand), Box("jp2h", Join({ImageHeader(width, height, components), boxes})), Box("jp2c", codestream)});
}
unsigned Scaled(unsigned value, unsigned maximum) { return (value * 510u + maximum) / (2 * maximum); }
std::array<unsigned, 4> At(const Image& image, unsigned x, unsigned y) {
    const auto* p = image.rgba8.data() + (std::size_t(y) * image.width + x) * 4;
    return {p[0], p[1], p[2], p[3]};
}
Image Make(unsigned width, unsigned height, bool gray, bool alpha, bool noise = false) {
    Image image;
    image.width = width;
    image.height = height;
    std::uint32_t seed = 99;
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x) {
            seed = seed * 1664525u + 1013904223u;
            const unsigned r = noise ? seed >> 24 : (x * 7 + y) & 255, g = gray ? r : noise ? (seed >> 16) & 255 : (y * 5) & 255, b = gray ? r : noise ? (seed >> 8) & 255 : (x + y * 3) & 255;
            for (const unsigned value : {r, g, b, alpha ? (x * 13 + y * 31) % 255 : 255u}) image.rgba8.push_back(static_cast<std::uint8_t>(value));
        }
    return image;
}
std::function<int(unsigned, unsigned)> Ramp(unsigned precision, unsigned a, unsigned b) {
    return [=](unsigned x, unsigned y) { return static_cast<int>((x * a + y * b) & ((1u << precision) - 1)); };
}

// --- Checks --------------------------------------------------------------------------------
void RoundTrips() {
    const std::pair<unsigned, unsigned> sizes[] = {{1, 1}, {1, 17}, {17, 1}, {5, 3}, {33, 31}, {130, 67}};
    for (const auto& [width, height] : sizes)
        for (const bool gray : {false, true})
            for (const bool alpha : {false, true})
                for (const bool noise : {false, true})
                    for (const bool container : {false, true}) {
                        const auto image = Make(width, height, gray, alpha, noise);
                        const auto encoded = jp2::Encode(image, {.container = container});
                        Check(bool(encoded), "encode failed");
                        Check(width == 1 || encoded.components == (gray ? 1u : 3u) + alpha, "unexpected component count");
                        const auto decoded = jp2::Decode(encoded.bytes);
                        Expect(decoded, Error::none, "round trip");
                        Check(decoded.image.width == width && decoded.image.height == height && decoded.image.rgba8 == image.rgba8, "lossless round trip changed pixels");
                        Check(decoded.info.reversible && decoded.info.codecWarnings == 0 && decoded.info.metadataBoxesDropped == 0 && !decoded.info.headerMismatch, "unexpected report");
                        Check(decoded.info.alpha == (!alpha ? jp2::Alpha::none : container ? jp2::Alpha::straight : jp2::Alpha::assumed), "alpha not reported");
                        Check(decoded.image.sourceBitsPerChannel == 8, "source depth not set");
                        Check(jp2::Encode(decoded.image, {.container = container}).bytes == encoded.bytes, "encoding is not deterministic");
                    }
}
void Lossy() {
    const auto image = Make(200, 160, false, false);
    const auto error = [&](const Bytes& bytes) {
        const auto decoded = jp2::Decode(bytes);
        Expect(decoded, Error::none, "lossy");
        Check(!decoded.info.reversible, "lossy output uses the reversible transform");
        double sum = 0;
        for (std::size_t i = 0; i < image.rgba8.size(); ++i)
            if (i % 4 != 3) sum += std::pow(double(image.rgba8[i]) - decoded.image.rgba8[i], 2);
        return 10 * std::log10(65025.0 * 3 * 200 * 160 / std::max(sum, 1e-9));
    };
    double last = 0;
    for (const unsigned quality : {25u, 35u, 45u}) {
        const auto encoded = jp2::Encode(image, {.quality = quality});
        Check(bool(encoded) && encoded.bytes == jp2::Encode(image, {.quality = quality}).bytes, "quality encode");
        const double psnr = error(encoded.bytes);
        Check(psnr > quality - 2.5 && psnr > last, "quality target missed");
        last = psnr;
    }
    for (const unsigned rate : {5u, 20u}) {
        const auto encoded = jp2::Encode(image, {.rate = rate});
        Check(bool(encoded) && encoded.bytes.size() <= 200 * 160 * 3 / rate + 200, "rate target missed");
        Check(error(encoded.bytes) > 15, "rate quality");
    }
    Check(jp2::Encode(image, {.quality = 40, .rate = 10}).error == Error::invalid_options && jp2::Encode(image, {.quality = 101}).error == Error::invalid_options
        && jp2::Encode(image, {.rate = 1}).error == Error::invalid_options, "bad options accepted");
}
void Depths() {
    for (unsigned precision = 1; precision <= 16; ++precision)
        for (const bool isSigned : {false, true}) {
            const auto maximum = (1u << precision) - 1;
            const auto sample = Ramp(precision, precision > 8 ? 977 : 1, precision > 8 ? 3121 : 3);
            const auto decoded = jp2::Decode(Codestream(40, 30, {{1, 1, precision, isSigned, sample}}));
            Expect(decoded, Error::none, "depth " + std::to_string(precision));
            Check(decoded.image.sourceBitsPerChannel == precision && decoded.info.signedComponents == isSigned && decoded.info.colour == jp2::ColourSource::assumed_gray, "depth report");
            for (unsigned y = 0; y < 30; ++y)
                for (unsigned x = 0; x < 40; ++x) {
                    const unsigned value = Scaled(static_cast<unsigned>(sample(x, y)), maximum);
                    Check(At(decoded.image, x, y) == std::array<unsigned, 4>{value, value, value, 255}, "depth scaling");
                }
        }
    Expect(jp2::Decode(Codestream(8, 8, {{1, 1, 17, false, Ramp(16, 1, 1)}})), Error::unsupported_bit_depth, "17 bits");
    // Mixed: 5-bit red, 12-bit signed green, 8-bit blue, 1-bit alpha.
    const Plane r{1, 1, 5, false, Ramp(5, 1, 2)}, g{1, 1, 12, true, Ramp(12, 100, 31)}, b{1, 1, 8, false, Ramp(8, 3, 4)}, a{1, 1, 1, false, Ramp(1, 1, 1)};
    const auto mixed = jp2::Decode(File(16, 16, 4, Join({Enumerated(16), Definitions({{0, 0, 1}, {1, 0, 2}, {2, 0, 3}, {3, 1, 0}})}), Codestream(16, 16, {r, g, b, a})));
    Expect(mixed, Error::none, "mixed depths");
    Check(mixed.image.sourceBitsPerChannel == 12, "mixed depth report");
    for (unsigned y = 0; y < 16; ++y)
        for (unsigned x = 0; x < 16; ++x)
            Check(At(mixed.image, x, y) == std::array<unsigned, 4>{Scaled((x + 2 * y) & 31, 31), Scaled((100 * x + 31 * y) & 4095, 4095), (3 * x + 4 * y) & 255, ((x + y) & 1) * 255}, "mixed depths scaling");
}
void LumaChroma() {
    const std::pair<unsigned, unsigned> factors[] = {{1, 1}, {2, 1}, {2, 2}, {1, 2}, {4, 1}, {4, 4}};
    for (const auto& [dx, dy] : factors)
        for (const unsigned origin : {0u, 3u})
            for (const unsigned precision : {8u, 10u}) {
                const auto y = Ramp(precision, 5, 9), cb = Ramp(precision, 11, 3), cr = Ramp(precision, 7, 13);
                Coding coding;
                coding.x0 = coding.y0 = origin;
                const auto stream = Codestream(21, 19, {{1, 1, precision, false, y}, {dx, dy, precision, false, cb}, {dx, dy, precision, true, cr}}, coding);
                const auto decoded = jp2::Decode(File(21, 19, 3, Enumerated(18), stream));
                Expect(decoded, Error::none, "sYCC");
                Check(decoded.image.width == 21 && decoded.image.height == 19 && decoded.info.colour == jp2::ColourSource::sycc
                    && decoded.info.upsampledComponents == (dx * dy > 1 ? 2u : 0u), "sYCC report");
                const double maximum = (1u << precision) - 1, half = 1u << (precision - 1);
                const auto index = [&](unsigned at, unsigned step, unsigned extent) {
                    const unsigned first = (origin + step - 1) / step, count = (origin + extent + step - 1) / step - first, i = (origin + at) / step;
                    return i <= first ? 0 : std::min(i - first, count - 1);
                };
                for (unsigned v = 0; v < 19; ++v)
                    for (unsigned u = 0; u < 21; ++u) {
                        const unsigned cx = index(u, dx, 21), cy = index(v, dy, 19);
                        const double l = y(u, v) / maximum, p = (cb(cx, cy) - half) / maximum, q = (cr(cx, cy) - half) / maximum;
                        const auto level = [](double value) { return static_cast<unsigned>(std::clamp(value, 0.0, 1.0) * 255 + 0.5); };
                        Check(At(decoded.image, u, v) == std::array<unsigned, 4>{level(l + 1.402 * q), level(l - 0.344136 * p - 0.714136 * q), level(l + 1.772 * p), 255}, "sYCC conversion");
                    }
                if (dx * dy > 1) Check(jp2::Decode(stream).info.colour == jp2::ColourSource::assumed_sycc && jp2::Decode(stream).image.rgba8 == decoded.image.rgba8, "bare sYCC codestream");
            }
    // Subsampled RGB channels are replicated without colour conversion.
    const auto decoded = jp2::Decode(File(8, 8, 3, Enumerated(16), Codestream(8, 8, {{1, 1, 8, false, Ramp(8, 1, 0)}, {2, 2, 8, false, Ramp(8, 40, 7)}, {1, 1, 8, false, Ramp(8, 0, 1)}})));
    Expect(decoded, Error::none, "subsampled RGB");
    Check(At(decoded.image, 5, 3) == std::array<unsigned, 4>{5, 87, 3, 255} && decoded.info.upsampledComponents == 1, "subsampled RGB values");
    // Every component subsampled alike: the image has the component's size.
    const auto coarse = jp2::Decode(Codestream(32, 32, {{4, 4, 8, false, Ramp(8, 9, 1)}}));
    Expect(coarse, Error::none, "uniform subsampling");
    Check(coarse.image.width == 8 && coarse.image.height == 8 && At(coarse.image, 7, 2)[0] == 65 && coarse.info.upsampledComponents == 0, "uniform subsampling values");
}
void Palettes() {
    const auto index = Codestream(16, 4, {{1, 1, 4, false, Ramp(4, 1, 1)}});
    Bytes table = Numbers({{12, 2}, {4, 1}, {7, 1}, {7, 1}, {9, 1}, {0, 1}}); // 8, 8, 10 and 1 bits
    for (unsigned e = 0; e < 12; ++e) Add(table, Numbers({{e * 20, 1}, {255 - e, 1}, {e * 90, 2}, {e & 1, 1}}));
    const auto palette = Box("pclr", table), mapping = Box("cmap", Numbers({{0, 2}, {1, 1}, {0, 1}, {0, 2}, {1, 1}, {1, 1}, {0, 2}, {1, 1}, {2, 1}, {0, 2}, {1, 1}, {3, 1}}));
    const auto expected = [](unsigned e) { e = std::min(e, 11u); return std::array<unsigned, 4>{e * 20, 255 - e, Scaled(e * 90, 1023), (e & 1) * 255}; };
    const auto straight = Definitions({{0, 0, 1}, {1, 0, 2}, {2, 0, 3}, {3, 1, 0}});
    auto decoded = jp2::Decode(File(16, 4, 1, Join({Enumerated(16), palette, mapping, straight}), index));
    Expect(decoded, Error::none, "palette");
    Check(decoded.info.paletteEntries == 12 && decoded.info.paletteIndicesClamped == 16 * 4 * 4 / 4 && decoded.info.bitsPerChannel == 10, "palette report");
    for (unsigned y = 0; y < 4; ++y)
        for (unsigned x = 0; x < 16; ++x) Check(At(decoded.image, x, y) == expected((x + y) & 15), "palette colours");
    // Columns selected through cmap in another order equal a channel definition of that order.
    const auto swapped = Box("cmap", Numbers({{0, 2}, {1, 1}, {2, 1}, {0, 2}, {1, 1}, {1, 1}, {0, 2}, {1, 1}, {0, 1}, {0, 2}, {1, 1}, {3, 1}}));
    const auto a = jp2::Decode(File(16, 4, 1, Join({Enumerated(16), palette, swapped, straight}), index));
    const auto b = jp2::Decode(File(16, 4, 1, Join({Enumerated(16), palette, mapping, Definitions({{0, 0, 3}, {1, 0, 2}, {2, 0, 1}, {3, 1, 0}})}), index));
    Expect(a, Error::none, "cmap order");
    Expect(b, Error::none, "cdef order");
    Check(a.image.rgba8 == b.image.rgba8 && At(a.image, 3, 0) == std::array<unsigned, 4>{Scaled(270, 1023), 252, 60, 255}, "channel order");
    // Palette without a component mapping, and depth declared for the index instead of the entries.
    decoded = jp2::Decode(File(16, 4, 1, Join({Enumerated(16), palette, straight}), index));
    Expect(decoded, Error::none, "palette without cmap");
    Check(decoded.info.componentMappingAssumed && At(decoded.image, 5, 1) == expected(6), "assumed mapping");
    const auto shallow = Box("pclr", Numbers({{2, 2}, {3, 1}, {3, 1}, {3, 1}, {3, 1}, {250, 1}, {16, 1}, {128, 1}, {1, 1}, {2, 1}, {3, 1}}));
    decoded = jp2::Decode(File(16, 4, 1, Join({Enumerated(16), shallow}), index));
    Expect(decoded, Error::none, "palette depth");
    Check(decoded.info.paletteDepthCorrected && At(decoded.image, 0, 0) == std::array<unsigned, 4>{250, 16, 128, 255}, "corrected palette depth");
    // Palette for colour, direct component for alpha.
    const auto pair = Codestream(16, 4, {{1, 1, 4, false, Ramp(4, 1, 1)}, {1, 1, 8, false, Ramp(8, 9, 0)}});
    const auto direct = Box("cmap", Numbers({{0, 2}, {1, 1}, {0, 1}, {0, 2}, {1, 1}, {1, 1}, {0, 2}, {1, 1}, {2, 1}, {1, 2}, {0, 1}, {0, 1}}));
    decoded = jp2::Decode(File(16, 4, 2, Join({Enumerated(16), palette, direct, straight}), pair));
    Expect(decoded, Error::none, "direct channel");
    Check(At(decoded.image, 7, 0) == std::array<unsigned, 4>{140, 248, Scaled(630, 1023), 63}, "direct channel values");

    Expect(jp2::Decode(File(16, 4, 1, Join({Enumerated(16), palette, palette, mapping}), index)), Error::invalid_palette, "two palettes");
    Expect(jp2::Decode(File(16, 4, 1, Join({Enumerated(16), mapping}), index)), Error::invalid_palette, "mapping without palette");
    Expect(jp2::Decode(File(16, 4, 1, Join({Enumerated(16), palette, Box("cmap", Numbers({{0, 2}, {1, 1}, {4, 1}}))}), index)), Error::invalid_palette, "bad column");
    Expect(jp2::Decode(File(16, 4, 1, Join({Enumerated(16), palette, Box("cmap", Numbers({{1, 2}, {1, 1}, {0, 1}}))}), index)), Error::invalid_palette, "bad component");
    table.pop_back();
    Expect(jp2::Decode(File(16, 4, 1, Join({Enumerated(16), Box("pclr", table), mapping}), index)), Error::invalid_palette, "short palette");
}
void Channels() {
    const Plane p0{1, 1, 8, false, Ramp(8, 3, 1)}, p1{1, 1, 8, false, Ramp(8, 1, 5)}, p2{1, 1, 8, false, Ramp(8, 7, 2)}, p3{1, 1, 8, false, Ramp(8, 8, 8)};
    const auto stream = Codestream(16, 16, {p0, p1, p2, p3});
    const auto with = [&](const Bytes& boxes) { return jp2::Decode(File(16, 16, 4, boxes, stream)); };
    const auto rgb = [](unsigned x, unsigned y) { return std::array<unsigned, 3>{3 * x + y, x + 5 * y, 7 * x + 2 * y}; };
    auto decoded = with(Join({Enumerated(16), Definitions({{0, 0, 3}, {1, 0, 2}, {2, 0, 1}, {3, 1, 0}})}));
    Expect(decoded, Error::none, "BGR");
    Check(decoded.info.alpha == jp2::Alpha::straight, "alpha kind");
    for (unsigned y = 0; y < 16; ++y)
        for (unsigned x = 0; x < 16; ++x) {
            const auto c = rgb(x, y);
            Check(At(decoded.image, x, y) == std::array<unsigned, 4>{c[2], c[1], c[0], 8 * (x + y)}, "BGR order");
        }
    // Alpha first, colours taken in order after it.
    decoded = with(Join({Enumerated(16), Definitions({{0, 1, 0}, {1, 0, 1}, {2, 0, 2}, {3, 0, 3}})}));
    Expect(decoded, Error::none, "ARGB");
    Check(At(decoded.image, 4, 2) == std::array<unsigned, 4>{14, 32, 48, 14}, "ARGB order");
    // Premultiplied: value * 255 / alpha, rounded to nearest, limited to 255; zero alpha gives zero.
    decoded = with(Join({Enumerated(16), Definitions({{0, 0, 1}, {1, 0, 2}, {2, 0, 3}, {3, 2, 0}})}));
    Expect(decoded, Error::none, "premultiplied");
    Check(decoded.info.alpha == jp2::Alpha::premultiplied, "premultiplied report");
    for (unsigned y = 0; y < 16; ++y)
        for (unsigned x = 0; x < 16; ++x) {
            const unsigned alpha = 8 * (x + y);
            const auto c = rgb(x, y);
            const auto restore = [&](unsigned value) { return alpha ? std::min(255u, (value * 510 + alpha) / (2 * alpha)) : 0u; };
            Check(At(decoded.image, x, y) == std::array<unsigned, 4>{restore(c[0]), restore(c[1]), restore(c[2]), alpha}, "un-premultiplied values");
        }
    decoded = with(Join({Enumerated(16), Definitions({{0, 0, 1}, {1, 0, 2}, {2, 0, 3}, {3, 65535, 65535}})}));
    Expect(decoded, Error::none, "unspecified channel");
    Check(decoded.info.channelsDropped == 1 && decoded.info.alpha == jp2::Alpha::none && At(decoded.image, 1, 1)[3] == 255, "unspecified channel dropped and counted");
    decoded = with(Enumerated(16));
    Check(bool(decoded) && decoded.info.alpha == jp2::Alpha::assumed && At(decoded.image, 1, 1)[3] == 16, "fourth channel is alpha");
    Expect(with(Join({Enumerated(16), Definitions({{0, 0, 1}, {1, 0, 2}, {2, 0, 3}, {3, 1, 1}})})), Error::unsupported_channels, "opacity of one colour");
    Expect(with(Join({Enumerated(17), Definitions({{0, 0, 1}, {1, 1, 0}, {2, 1, 0}, {3, 65535, 0}})})), Error::unsupported_channels, "two opacity channels");
    Expect(with(Join({Enumerated(16), Definitions({{0, 0, 1}, {0, 0, 2}, {2, 0, 3}, {3, 1, 0}})})), Error::invalid_channel_definition, "channel defined twice");
    Expect(with(Join({Enumerated(16), Definitions({{0, 0, 1}, {1, 0, 1}, {2, 0, 3}, {3, 1, 0}})})), Error::invalid_channel_definition, "colour defined twice");
    Expect(with(Join({Enumerated(16), Definitions({{4, 0, 1}})})), Error::invalid_channel_definition, "unknown channel");
    Expect(with(Join({Enumerated(16), Definitions({{0, 0, 9}})})), Error::colour_channel_mismatch, "unknown colour");
    Expect(with(Enumerated(17)), Error::colour_channel_mismatch, "four gray channels");
    Expect(jp2::Decode(File(16, 16, 1, Enumerated(16), Codestream(16, 16, {p0}))), Error::colour_channel_mismatch, "one sRGB channel");
    Expect(jp2::Decode(Codestream(16, 16, {p0, p1, p2, p3, p0})), Error::component_limit, "five components");
    // Premultiplied gray at 12 bits is rounded once.
    decoded = jp2::Decode(File(8, 8, 2, Join({Enumerated(17), Definitions({{0, 0, 1}, {1, 2, 0}})}),
        Codestream(8, 8, {{1, 1, 12, false, Ramp(12, 50, 9)}, {1, 1, 12, false, [](unsigned, unsigned) { return 1000; }}})));
    Expect(decoded, Error::none, "12-bit premultiplied");
    Check(At(decoded.image, 7, 7) == std::array<unsigned, 4>{Scaled(413, 1000), Scaled(413, 1000), Scaled(413, 1000), Scaled(1000, 4095)}, "12-bit un-premultiplication");
}
// Matrix/TRC display profile with sRGB primaries (or a gray one) and a linear curve.
Bytes LinearProfile(bool gray, bool singular = false) {
    const unsigned tags = gray ? 1 : 6;
    Bytes head(128), directory, data;
    Add(directory, tags, 4);
    const auto tag = [&](std::string_view name, const Bytes& body) {
        for (const char c : name) directory.push_back(static_cast<std::byte>(c));
        Add(Add(directory, 132 + 12 * tags + data.size(), 4), body.size(), 4);
        Add(data, body);
    };
    const auto curve = Numbers({{0x63757276, 4}, {0, 4}, {0, 4}});
    const auto xyz = [&](unsigned x, unsigned y, unsigned z) { return Numbers({{0x58595a20, 4}, {0, 4}, {x, 4}, {y, 4}, {z, 4}}); };
    if (gray) tag("kTRC", curve);
    else {
        tag("rXYZ", xyz(28578, 14582, 913));
        tag("gXYZ", singular ? xyz(28578, 14582, 913) : xyz(25235, 46981, 6364));
        tag("bXYZ", xyz(9377, 3973, 46802));
        for (const char* name : {"rTRC", "gTRC", "bTRC"}) tag(name, curve);
    }
    const auto put = [&](std::size_t at, std::uint32_t value) { for (int i = 0; i < 4; ++i) head[at + static_cast<std::size_t>(i)] = static_cast<std::byte>(value >> (24 - 8 * i)); };
    put(0, static_cast<std::uint32_t>(128 + directory.size() + data.size()));
    put(8, 0x02100000); put(12, 0x6d6e7472); put(16, gray ? 0x47524159 : 0x52474220); put(20, 0x58595a20); put(36, 0x61637370);
    put(68, 63190); put(72, 65536); put(76, 54061);
    return Join({head, directory, data});
}
void Colour() {
    const Plane p0{1, 1, 8, false, Ramp(8, 16, 0)}, p1{1, 1, 8, false, Ramp(8, 0, 16)}, p2{1, 1, 8, false, Ramp(8, 8, 8)};
    const auto stream = Codestream(16, 16, {p0, p1, p2}), mono = Codestream(16, 16, {p0}), deep = Codestream(16, 16, {{1, 1, 16, false, Ramp(16, 200, 0)}});
    const auto with = [&](const Bytes& boxes) { return jp2::Decode(File(16, 16, 3, boxes, stream)); };
    const auto srgb = [](double linear) { return (linear <= 0.0031308 ? 12.92 * linear : 1.055 * std::pow(linear, 1 / 2.4) - 0.055) * 255; };
    auto decoded = with(Profile(LinearProfile(false)));
    Expect(decoded, Error::none, "RGB profile");
    Check(decoded.info.colour == jp2::ColourSource::icc, "profile report");
    for (unsigned y = 0; y < 16; ++y)
        for (unsigned x = 0; x < 16; ++x) {
            const auto c = At(decoded.image, x, y);
            Check(std::abs(c[0] - srgb(x * 16 / 255.0)) <= 1.5 && std::abs(c[1] - srgb(y * 16 / 255.0)) <= 1.5 && std::abs(c[2] - srgb((x + y) * 8 / 255.0)) <= 1.5 && c[3] == 255, "linear profile conversion");
        }
    decoded = jp2::Decode(File(16, 16, 3, Profile(LinearProfile(false)), stream), {}, {.ignoreProfile = true});
    Expect(decoded, Error::none, "profile ignored");
    Check(decoded.info.profileIgnored && At(decoded.image, 9, 3) == std::array<unsigned, 4>{144, 48, 96, 255}, "ignored profile leaves samples");
    decoded = jp2::Decode(File(16, 16, 1, Profile(LinearProfile(true)), mono));
    Expect(decoded, Error::none, "gray profile");
    Check(std::abs(At(decoded.image, 8, 0)[0] - srgb(128 / 255.0)) <= 1.5 && At(decoded.image, 8, 0)[0] == At(decoded.image, 8, 0)[2], "gray profile conversion");
    // Sixteen-bit samples keep their precision through the profile: 200/65535 linear is 10 in sRGB, not 0.
    decoded = jp2::Decode(File(16, 16, 1, Profile(LinearProfile(true)), deep));
    Expect(decoded, Error::none, "16-bit gray profile");
    for (unsigned x = 0; x < 16; ++x) Check(std::abs(At(decoded.image, x, 0)[0] - srgb(x * 200 / 65535.0)) <= 1.5, "16-bit profile precision");

    Expect(with(Enumerated(12)), Error::unsupported_cmyk, "CMYK");
    Expect(with(Enumerated(11)), Error::unsupported_cmyk, "CMY");
    Expect(with(Enumerated(14)), Error::unsupported_lab, "CIELab");
    Expect(with(Enumerated(21)), Error::unsupported_colour_space, "ROMM RGB");
    decoded = with(Join({Enumerated(21), Enumerated(16), Enumerated(17)}));
    Expect(decoded, Error::none, "alternative colour specification");
    Check(decoded.info.colour == jp2::ColourSource::srgb && decoded.info.colourSpecificationsIgnored == 2, "ignored specifications counted");
    decoded = with({});
    Check(bool(decoded) && decoded.info.colour == jp2::ColourSource::assumed_rgb, "missing colour specification");
    decoded = with(Box("colr", Numbers({{4, 1}, {0, 2}, {1, 4}})));
    Check(bool(decoded) && decoded.info.colourSpecificationsIgnored == 1, "vendor colour ignored and counted");
    Expect(with(Profile(LinearProfile(true))), Error::colour_channel_mismatch, "gray profile on RGB");
    Expect(with(Profile(LinearProfile(false, true))), Error::invalid_icc_profile, "collinear primaries");
    Expect(with(Profile(Bytes(1))), Error::invalid_icc_profile, "one-byte profile");
    auto damaged = LinearProfile(false);
    damaged.resize(200);
    Expect(with(Profile(damaged)), Error::invalid_icc_profile, "cut profile");
    for (const auto& [space, error] : {std::pair{0x434d594bu, Error::unsupported_cmyk}, {0x4c616220u, Error::unsupported_lab}, {0x58595a20u, Error::unsupported_icc_profile}}) {
        auto other = LinearProfile(false);
        for (unsigned i = 0; i < 4; ++i) other[16 + i] = static_cast<std::byte>(space >> (24 - 8 * i));
        Expect(with(Profile(other)), error, "profile colour space");
    }
    jp2::Limits limits;
    limits.maximumIccBytes = static_cast<std::uint32_t>(LinearProfile(false).size());
    const auto file = File(16, 16, 3, Profile(LinearProfile(false)), stream);
    Expect(jp2::Decode(file, limits), Error::none, "profile at the limit");
    --limits.maximumIccBytes;
    Expect(jp2::Decode(file, limits), Error::icc_profile_limit, "profile over the limit");
}
void Containers() {
    const auto image = Make(16, 16, false, false);
    const auto stream = jp2::Encode(image, {.container = false}).bytes;
    const auto header = Box("jp2h", Join({ImageHeader(16, 16, 3), Enumerated(16)}));
    const auto good = [&](const Bytes& bytes, const std::string& what) {
        const auto decoded = jp2::Decode(bytes);
        Expect(decoded, Error::none, what);
        Check(decoded.image.rgba8 == image.rgba8, what + ": pixels");
        return decoded.info;
    };
    Bytes wide = Join({Start(), header, Numbers({{1, 4}, {0x6a703263, 4}, {0, 4}, {static_cast<unsigned>(stream.size() + 16), 4}}), stream});
    good(wide, "64-bit box length");
    good(Join({Start(), header, Numbers({{0, 4}, {0x6a703263, 4}}), stream}), "box to the end of the file");
    Check(good(Join({Start(), header, Numbers({{0, 4}, {0x6a703263, 4}}), stream, Bytes(9)}), "bytes after EOC").trailingBytesIgnored == 9, "trailing bytes counted");
    Check(good(Join({Start(), header, Box("jp2c", stream), Bytes(5)}), "bytes after the last box").trailingBytesIgnored == 5, "trailing bytes counted");
    Check(good(Join({Start(), Box("xml ", Bytes(30)), Box("jp2h", Join({ImageHeader(16, 16, 3), Enumerated(16), Box("res ", Bytes(18))})), Box("jp2c", stream), Box("uuid", Bytes(20))}), "metadata").metadataBoxesDropped == 3, "metadata counted");
    Check(good(Join({Start(), header, Box("jp2c", stream), Box("jp2c", stream)}), "second codestream").codestreamsIgnored == 1, "second codestream counted");
    Check(good(File(17, 16, 3, Enumerated(16), stream), "header mismatch").headerMismatch, "header mismatch reported");
    Check(good(File(16, 16, 3, Enumerated(16), stream, "jpx "), "JPX").container == jp2::Container::jpx, "JPX brand");
    Check(good(File(16, 16, 3, Enumerated(16), stream, "jph "), "JPH").container == jp2::Container::jph, "JPH brand");
    good(Join({Start("jpx "), Box("rreq", Bytes(5)), Box("jpch", ImageHeader(16, 16, 3)), Box("jplh", Box("cgrp", Enumerated(16))), Box("jp2c", stream)}), "JPX layer headers");
    good(stream, "bare codestream");
    Expect(jp2::Decode(Join({Start("jpx "), header, Box("jp2c", stream), Box("jp2c", stream)})), Error::multiple_codestreams, "JPX with two codestreams");
    Expect(jp2::Decode(Join({Start("jpx "), header, Box("jplh", {}), Box("jplh", {}), Box("jp2c", stream)})), Error::unsupported_composition, "JPX with two layers");
    Expect(jp2::Decode(Join({Start("jpx "), header, Box("comp", Bytes(8)), Box("jp2c", stream)})), Error::unsupported_composition, "JPX composition");
    Expect(jp2::Decode(Join({Start("jpx "), header, Box("ftbl", Bytes(8))})), Error::fragmented_codestream, "JPX fragments");
    Expect(jp2::Decode(Join({Start(), header})), Error::missing_codestream, "no codestream");
    Expect(jp2::Decode(Join({Start(), Box("jp2h", Join({ImageHeader(16, 16, 3, 5), Enumerated(16)})), Box("jp2c", stream)})), Error::unsupported_compression, "other compression");
    Expect(jp2::Decode(Join({Start(), Box("jp2h", Join({ImageHeader(16, 16, 3), ImageHeader(16, 15, 3)})), Box("jp2c", stream)})), Error::invalid_container, "contradicting headers");
    Expect(jp2::Decode(Join({Start(), header, Numbers({{7, 4}, {0x78787878, 4}, {0, 4}, {0, 4}, {0, 4}}), Box("jp2c", stream)})), Error::invalid_container, "box shorter than its header");
    Expect(jp2::Decode(Numbers({{0x89504e47, 4}, {0x0d0a1a0a, 4}, {13, 4}, {0, 4}})), Error::wrong_magic, "PNG");
    Expect(jp2::Decode({}), Error::truncated, "empty");
}
std::size_t Find(const Bytes& bytes, unsigned marker, std::size_t from = 0) {
    for (auto i = from; i + 1 < bytes.size(); ++i)
        if (bytes[i] == static_cast<std::byte>(marker >> 8) && bytes[i + 1] == static_cast<std::byte>(marker & 255)) return i;
    throw std::runtime_error("marker not found");
}
void Set(Bytes& bytes, std::size_t at, std::uint64_t value, int count) {
    for (int i = 0; i < count; ++i) bytes.at(at + static_cast<std::size_t>(i)) = static_cast<std::byte>(value >> (8 * (count - 1 - i)));
}
unsigned Length(const Bytes& b, std::size_t sot) {
    unsigned value = 0;
    for (std::size_t i = 6; i < 10; ++i) value = value << 8 | std::to_integer<unsigned>(b[sot + i]);
    return value;
}
void Codestreams() {
    const std::vector<Plane> planes = {{1, 1, 8, false, Ramp(8, 3, 1)}, {1, 1, 8, false, Ramp(8, 1, 5)}, {1, 1, 8, false, Ramp(8, 7, 2)}};
    const auto expected = jp2::Decode(Codestream(70, 50, planes));
    Expect(expected, Error::none, "plain codestream");
    for (const auto order : {OPJ_LRCP, OPJ_RLCP, OPJ_RPCL, OPJ_PCRL, OPJ_CPRL})
        for (const unsigned tile : {0u, 32u}) {
            Coding coding;
            coding.order = order;
            coding.tile = tile;
            coding.layers = 3;
            coding.transform = true;
            coding.tileParts = 'R';
            const auto decoded = jp2::Decode(Codestream(70, 50, planes, coding));
            Expect(decoded, Error::none, "progression order");
            Check(decoded.image.rgba8 == expected.image.rgba8 && decoded.info.tiles == (tile ? 6u : 1u) && decoded.info.layers == 3 && decoded.info.tileParts >= decoded.info.tiles, "progression order pixels");
        }
    Coding tiled;
    tiled.tile = 32;
    const auto base = Codestream(70, 50, planes, tiled);
    const auto first = Find(base, 0xff90), second = first + Length(base, first);
    auto bytes = base;
    bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(first), bytes.begin() + static_cast<std::ptrdiff_t>(second));
    Expect(jp2::Decode(bytes), Error::missing_tiles, "missing tile");
    bytes = base;
    Set(bytes, second + 4, 0, 2);
    Expect(jp2::Decode(bytes), Error::invalid_codestream, "tile twice");
    bytes = base;
    Set(bytes, second + 4, 6, 2);
    Expect(jp2::Decode(bytes), Error::invalid_codestream, "tile index out of range");
    bytes = base;
    Set(bytes, first + 11, 2, 1);
    Expect(jp2::Decode(bytes), Error::truncated, "missing tile-part");
    // Last tile-part without a length runs to EOC.
    auto last = first;
    while (last + Length(base, last) + 2 < base.size()) last += Length(base, last);
    bytes = base;
    Set(bytes, last + 6, 0, 4);
    const auto open = jp2::Decode(bytes);
    Expect(open, Error::none, "open tile-part");
    Check(open.image.rgba8 == expected.image.rgba8, "open tile-part pixels");
    // A tile-part count of n - 1 (TPsot == TNsot), written by one well known producer.
    Coding split;
    split.tileParts = 'R';
    split.resolutions = 3;
    const auto parts = Codestream(70, 50, planes, split);
    bytes = parts;
    for (auto at = Find(bytes, 0xff90); at + 2 < bytes.size(); at += Length(bytes, at)) Set(bytes, at + 11, 2, 1);
    const auto corrected = jp2::Decode(bytes);
    Expect(corrected, Error::none, "tile-part count one too low");
    Check(corrected.image.rgba8 == expected.image.rgba8, "tile-part count pixels");
    // Only the end marker missing: every tile-part is complete, so the image is.
    bytes = base;
    bytes.resize(bytes.size() - 2);
    const auto unterminated = jp2::Decode(bytes);
    Expect(unterminated, Error::none, "missing EOC");
    Check(unterminated.info.missingEndMarker && unterminated.image.rgba8 == expected.image.rgba8, "missing EOC reported");
    bytes = base;
    Set(bytes, Find(bytes, 0xff52) + 10, 9, 1); // code-block width exponent 11
    Expect(jp2::Decode(bytes), Error::invalid_codestream, "code-block size");
}
// Headers of a few bytes that make the codec walk or allocate out of all proportion.
void HeaderBombs() {
    const auto size = [](unsigned width, unsigned height, unsigned tile, unsigned step, unsigned components) {
        auto out = Numbers({{0xff4fff51, 4}, {38 + 3 * components, 2}, {0, 2}, {width, 4}, {height, 4}, {0, 4}, {0, 4}, {tile, 4}, {tile, 4}, {0, 4}, {0, 4}, {components, 2}});
        for (unsigned c = 0; c < components; ++c) out = Join({out, Numbers({{7, 1}, {step, 1}, {step, 1}})});
        return out;
    };
    const auto tilePart = [](unsigned index, unsigned count, std::size_t data) {
        return Join({Numbers({{0xff90000a, 4}, {index, 2}, {static_cast<unsigned>(14 + data), 4}, {0, 1}, {count, 1}, {0xff93, 2}}), Bytes(data)});
    };
    const auto end = Numbers({{0xffd9, 2}});
    // Component 0 has precincts one sample wide, component 1 one sample high: the position
    // progression then visits every sample for a few hundred packets.
    const auto styles = Numbers({{0xff52, 2}, {13, 2}, {1, 1}, {2, 1}, {1, 2}, {0, 1}, {0, 1}, {4, 1}, {4, 1}, {0, 1}, {1, 1}, {0xf0, 1},
        {0xff53, 2}, {10, 2}, {1, 1}, {1, 1}, {0, 1}, {4, 1}, {4, 1}, {0, 1}, {1, 1}, {0x0f, 1}, {0xff5c0004, 4}, {0x4040, 2}});
    const auto progressions = [](unsigned count) {
        auto out = Numbers({{0xff5f, 2}, {2 + 7 * count, 2}});
        for (unsigned i = 0; i < count; ++i) out = Join({out, Numbers({{0, 1}, {0, 1}, {1, 2}, {33, 1}, {2, 1}, {2, 1}})});
        return out;
    };
    const auto crossed = [&](unsigned side, const Bytes& extra) { return Join({size(side, side, side, 1, 2), styles, extra, tilePart(0, 1, 2 * side), end}); };
    Expect(jp2::Decode(crossed(256, {})), Error::none, "crossed precincts");
    Expect(jp2::Decode(crossed(256, progressions(4))), Error::none, "progression changes");
    Expect(jp2::Decode(crossed(4096, progressions(30))), Error::complexity_limit, "progression bomb");
    Expect(jp2::Decode(crossed(256, Numbers({{0xff5f, 2}, {8, 2}, {0, 4}, {0, 2}}))), Error::invalid_codestream, "progression change size");
    auto late = Join({size(4096, 4096, 4096, 1, 2), styles, tilePart(0, 1, 8192), end});
    const auto changes = progressions(30);
    const auto sot = Find(late, 0xff90);
    late.insert(late.begin() + static_cast<std::ptrdiff_t>(sot) + 12, changes.begin(), changes.end());
    Set(late, sot + 6, 14 + changes.size() + 8192, 4);
    Expect(jp2::Decode(late), Error::complexity_limit, "progression bomb in a tile header");
    // 16641 tiles over a single sample: nearly all may be left out, each costs a table entry.
    const auto style = Numbers({{0xff52, 2}, {12, 2}, {0, 1}, {0, 1}, {1, 2}, {0, 1}, {0, 1}, {4, 1}, {4, 1}, {0, 1}, {1, 1}, {0xff5c0004, 4}, {0x4040, 2}});
    const auto tiny = [&](unsigned side) { return Join({size(side, side, 1, 255, 1), style, tilePart(0, 1, 1), end}); };
    Expect(jp2::Decode(tiny(128)), Error::none, "tiles at limit");
    Expect(jp2::Decode(tiny(129)), Error::complexity_limit, "tile limit");
    // Without the end marker a tile-part count must prove the codestream complete.
    for (const unsigned count : {0u, 1u}) {
        const auto whole = Join({size(8, 8, 8, 1, 1), style, tilePart(0, count, 1)});
        Expect(jp2::Decode(Join({whole, end})), Error::none, "tile-part count with end marker");
        Expect(jp2::Decode(whole), count ? Error::none : Error::truncated, "tile-part count without end marker");
        auto boxed = File(8, 8, 1, Enumerated(17), whole);
        Expect(jp2::Decode(boxed), Error::none, "box length without end marker");
        Set(boxed, boxed.size() - whole.size() - 8, 0, 4);
        Expect(jp2::Decode(boxed), count ? Error::none : Error::truncated, "open box without end marker");
    }
}
void LimitChecks() {
    const auto image = Make(40, 20, false, true);
    const auto file = jp2::Encode(image).bytes;
    const auto at = [&](auto change) { jp2::Limits limits; change(limits); return limits; };
    Expect(jp2::Decode(file, at([&](auto& l) { l.maximumSourceBytes = file.size(); })), Error::none, "source at limit");
    Expect(jp2::Decode(file, at([&](auto& l) { l.maximumSourceBytes = file.size() - 1; })), Error::source_limit, "source limit");
    Expect(jp2::Decode(file, at([](auto& l) { l.maximumPixels = 800; })), Error::none, "pixels at limit");
    Expect(jp2::Decode(file, at([](auto& l) { l.maximumPixels = 799; })), Error::pixel_limit, "pixel limit");
    Expect(jp2::Decode(file, at([](auto& l) { l.maximumDimension = 40; })), Error::none, "dimension at limit");
    Expect(jp2::Decode(file, at([](auto& l) { l.maximumDimension = 39; })), Error::dimension_limit, "dimension limit");
    Expect(jp2::Decode(file, at([](auto& l) { l.maximumBlocksPerTile = 4; })), Error::complexity_limit, "block limit");
    Expect(jp2::Decode(file, at([](auto& l) { l.maximumPackets = 1; })), Error::complexity_limit, "packet limit");
    Check(bool(jp2::Encode(image, {}, at([&](auto& l) { l.maximumOutputBytes = file.size(); }))), "output at limit");
    Check(jp2::Encode(image, {}, at([&](auto& l) { l.maximumOutputBytes = file.size() - 1; })).error == Error::output_limit, "output limit");
    Check(jp2::Encode(image, {}, at([](auto& l) { l.maximumOutputBytes = 10; })).error == Error::output_limit, "tiny output limit");
    Check(jp2::Encode(image, {}, at([](auto& l) { l.maximumPixels = 799; })).error == Error::pixel_limit, "encode pixel limit");
    Check(jp2::Encode(image, {}, at([](auto& l) { l.maximumDimension = 39; })).error == Error::dimension_limit, "encode dimension limit");
    auto broken = image;
    broken.rgba8.pop_back();
    Check(jp2::Encode(broken).error == Error::invalid_image && jp2::Encode(Image{}).error == Error::invalid_image, "inconsistent image accepted");
    // Absurd headers are refused before the codec sees them.
    auto stream = jp2::Encode(image, {.container = false}).bytes;
    auto huge = stream;
    Set(huge, 8, 0xffffffff, 4);
    Expect(jp2::Decode(huge), Error::dimension_limit, "huge width");
    auto layered = stream;
    Set(layered, Find(layered, 0xff52) + 6, 65535, 2);
    Expect(jp2::Decode(layered, at([](auto& l) { l.maximumPackets = 65535; })), Error::complexity_limit, "layer count");
    // One precinct per sample: 1x1 tiles worth of packets in a 4000x4000 image.
    const auto big = Numbers({{0xff4fff51, 4}, {41, 2}, {0, 2}, {4000, 4}, {4000, 4}, {0, 4}, {0, 4}, {4000, 4}, {4000, 4}, {0, 4}, {0, 4}, {1, 2}, {7, 1}, {1, 1}, {1, 1},
        {0xff52, 2}, {13, 2}, {1, 1}, {0, 1}, {1, 2}, {0, 1}, {0, 1}, {4, 1}, {4, 1}, {0, 1}, {1, 1}, {0, 1}, {0xff5c0004, 4}, {0x2040, 2}, {0xff90000a, 4}, {0, 2}, {14, 4}, {0, 1}, {1, 1}, {0xff93, 2}, {0xffd9, 2}});
    Expect(jp2::Decode(big), Error::complexity_limit, "precinct bomb");
}
void Damage() {
    const auto image = Make(24, 20, false, true);
    Coding coding;
    coding.tile = 16;
    coding.layers = 2;
    const auto palette = Box("pclr", Numbers({{2, 2}, {3, 1}, {7, 1}, {7, 1}, {7, 1}, {1, 1}, {2, 1}, {3, 1}, {4, 1}, {5, 1}, {6, 1}}));
    const auto mapping = Box("cmap", Numbers({{0, 2}, {1, 1}, {0, 1}, {0, 2}, {1, 1}, {1, 1}, {0, 2}, {1, 1}, {2, 1}}));
    const std::vector<Bytes> sources = {jp2::Encode(image).bytes, jp2::Encode(image, {.container = false}).bytes, jp2::Encode(image, {.quality = 35}).bytes,
        File(24, 20, 3, Profile(LinearProfile(false)), Codestream(24, 20, {{1, 1, 8, false, Ramp(8, 3, 1)}, {1, 1, 8, false, Ramp(8, 1, 5)}, {1, 1, 8, false, Ramp(8, 7, 2)}}, coding)),
        File(24, 20, 3, Enumerated(18), Codestream(24, 20, {{1, 1, 10, false, Ramp(10, 30, 1)}, {2, 2, 8, false, Ramp(8, 1, 5)}, {2, 2, 8, true, Ramp(8, 7, 2)}}, coding)),
        File(24, 20, 1, Join({Enumerated(16), palette, mapping}), Codestream(24, 20, {{1, 1, 1, false, Ramp(1, 1, 1)}}))};
    unsigned accepted = 0, rejected = 0;
    for (std::size_t s = 0; s < sources.size(); ++s) {
        const auto& source = sources[s];
        for (std::size_t cut = 0; cut < source.size(); ++cut) {
            const auto decoded = jp2::Decode(std::span(source).first(cut));
            // The one tolerated cut is a bare codestream without its end marker.
            Expect(decoded, s == 1 && cut == source.size() - 2 ? Error::none : decoded.error, "prefix");
            Check(!decoded || (s == 1 && cut == source.size() - 2 && decoded.info.missingEndMarker), "truncated source accepted");
        }
        jp2::Limits limits;
        limits.maximumPixels = 1 << 16;
        std::uint32_t seed = 4242 + static_cast<std::uint32_t>(s);
        const auto next = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
        for (unsigned round = 0; round < 1500; ++round) {
            auto bytes = source;
            for (unsigned change = 0; change <= round % 4; ++change) {
                const auto where = next() % (round % 2 ? std::min<std::size_t>(bytes.size(), 260) : bytes.size());
                bytes[where] = round % 3 ? static_cast<std::byte>(next()) : bytes[where] ^ static_cast<std::byte>(1u << (next() % 8));
            }
            const auto decoded = jp2::Decode(bytes, limits);
            if (decoded) {
                ++accepted;
                Check(decoded.image.rgba8.size() == std::size_t(decoded.image.width) * decoded.image.height * 4 && decoded.image.width && decoded.image.height, "inconsistent image");
            } else {
                ++rejected;
                Check(decoded.image.rgba8.empty() && jp2::ErrorCode(decoded.error) != "unknown" && !jp2::ErrorMessage(decoded.error).empty(), "untyped failure");
            }
        }
    }
    Check(accepted > 100 && rejected > 100, "mutation sweep is not balanced");
}
void Registry() {
    registry::Registry formats;
    arken_fmt_jp2_register(formats);
    const std::pair<const char*, const char*> names[] = {{"a.JP2", "jp2"}, {"a.j2k", "j2k"}, {"a.j2c", "j2k"}, {"a.jpc", "j2k"}, {"a.jpx", "jpx"}, {"a.jpf", "jpx"}};
    for (const auto& [name, id] : names) Check(formats.format(id) && formats.formatForFileName(name) == formats.format(id), "format lookup failed");
    Check(formats.samples().size() == 3 && !formats.canConvert("jp2", "jpx"), "unexpected routes");
    for (const auto& sample : formats.samples()) {
        for (const auto& info : formats.formats()) Check(info.sniff(sample.bytes) == (info.id == sample.format), "sniffing is ambiguous");
        const auto pixels = jp2::Decode(sample.bytes).image.rgba8;
        for (const char* target : {"jp2", "j2k"}) {
            const auto converted = formats.convert(sample.format, target, sample.bytes);
            Check(bool(converted) && converted.mediaType == formats.format(target)->mediaType && !converted.lossy, "sample route failed");
            Check(jp2::Decode(converted.bytes).image.rgba8 == pixels, "sample route changed pixels");
            if (sample.format == std::string(target)) Check(converted.bytes == sample.bytes, "sample did not round trip");
            for (const auto& [name, value] : {std::pair{"quality", "40"}, {"rate", "20"}, {"ignore_icc_profile", "true"}}) {
                registry::Options options;
                options.set(name, value);
                Check(bool(formats.convert(sample.format, target, sample.bytes, options)), "option route failed");
            }
        }
    }
    const auto& sample = formats.samples().front();
    const auto failure = [&](std::initializer_list<std::pair<const char*, const char*>> values, const registry::Limits& limits = {}) {
        registry::Options options;
        for (const auto& [name, value] : values) options.set(name, value);
        const auto converted = formats.convert("jp2", "jp2", sample.bytes, options, limits);
        return converted ? std::string("none") : converted.failure->code;
    };
    Check(failure({{"quality", "19"}}) == "invalid_options" && failure({{"rate", "x"}}) == "invalid_options" && failure({{"ignore_icc_profile", "yes"}}) == "invalid_options"
        && failure({{"quality", "40"}, {"rate", "10"}}) == "invalid_options" && failure({{"colour", "1"}}) == "invalid_options", "bad option accepted");
    registry::Limits limits;
    limits.maximumModelBytes = 255;
    Check(failure({}, limits) == "pixel_limit", "model limit ignored");
    limits = {};
    limits.maximumOutputBytes = 100;
    Check(failure({}, limits) == "output_limit", "output limit ignored");
}

// --- Oracle front end (tests/oracle/compare.py); never used by the default run -------------
std::vector<std::byte> Load(const char* path) {
    std::ifstream file(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::vector<std::byte> bytes(text.size());
    if (!text.empty()) std::memcpy(bytes.data(), text.data(), text.size());
    return bytes;
}
void Store(const char* path, const void* data, std::size_t size) {
    std::ofstream(path, std::ios::binary).write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
}
// --decode <in> <out.rgba>: "ok <width> <height> <report...>" or "fail <code>".
int DecodeFile(const char* in, const char* out) {
    registry::Registry formats;
    arken_fmt_jp2_register(formats);
    const auto decoded = formats.decoders().front().run(Load(in), {}, {});
    if (!decoded) {
        std::printf("fail %s\n", decoded.failure->code.c_str());
        return 0;
    }
    const auto& image = registry::ModelAs<arken::image::v1::Image>(decoded.model);
    Store(out, image.rgba8.data(), image.rgba8.size());
    std::printf("ok");
    for (const auto& [name, value] : decoded.report) std::printf(" %s=%s", name.c_str(), value.c_str());
    std::printf("\n");
    return 0;
}
// --encode <in.rgba> <width> <height> <out> <jp2|j2k> <quality|0> <rate|0>
int EncodeFile(char** a) {
    arken::image::v1::Image image;
    image.width = static_cast<std::uint32_t>(std::atoi(a[1]));
    image.height = static_cast<std::uint32_t>(std::atoi(a[2]));
    const auto bytes = Load(a[0]);
    image.rgba8.resize(bytes.size());
    std::memcpy(image.rgba8.data(), bytes.data(), bytes.size());
    jp2::EncodeOptions options;
    options.container = !std::strcmp(a[4], "jp2");
    options.quality = static_cast<std::uint32_t>(std::atoi(a[5]));
    options.rate = static_cast<std::uint32_t>(std::atoi(a[6]));
    const auto encoded = jp2::Encode(image, options);
    if (!encoded) {
        std::printf("fail %s\n", std::string(jp2::ErrorCode(encoded.error)).c_str());
        return 0;
    }
    Store(a[3], encoded.bytes.data(), encoded.bytes.size());
    std::printf("ok %zu\n", encoded.bytes.size());
    return 0;
}
}
int main(int argc, char** argv) {
    if (argc == 4 && !std::strcmp(argv[1], "--decode")) return DecodeFile(argv[2], argv[3]);
    if (argc == 9 && !std::strcmp(argv[1], "--encode")) return EncodeFile(argv + 2);
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(jp2::revision).c_str());
            return 0;
        }
    try {
        RoundTrips();
        Lossy();
        Depths();
        LumaChroma();
        Palettes();
        Channels();
        Colour();
        Containers();
        Codestreams();
        HeaderBombs();
        LimitChecks();
        Damage();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("JPEG 2000 format checks passed: %u\n", checks);
    return 0;
}
