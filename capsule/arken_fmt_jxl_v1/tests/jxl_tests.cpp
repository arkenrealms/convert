#include "arken_fmt_jxl_v1/jxl.hpp"
#include "fixtures.inc"
#include <jxl/encode.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>

namespace {
namespace jxl = arken::fmt::jxl;
namespace registry = arken::file_conversion::v1::registry;
using Image = arken::image::v1::Image;
using File = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
void CheckError(jxl::Error got, jxl::Error want, const std::string& what) {
    Check(got == want, what + ": got " + std::string(jxl::ErrorCode(got)));
}
template <std::size_t N> File Bytes(const unsigned char (&data)[N]) {
    File file(N);
    std::memcpy(file.data(), data, N);
    return file;
}
struct Random {
    std::uint32_t state = 2463534242u;
    std::uint32_t next() { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; }
};
Image Make(std::uint32_t width, std::uint32_t height, int kind) {
    Image image;
    image.width = width; image.height = height;
    Random random;
    for (std::uint32_t y = 0; y < height; ++y)
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint32_t noise = random.next();
            const auto put = [&](std::uint32_t v) { image.rgba8.push_back(static_cast<std::uint8_t>(v)); };
            if (kind == 0) { put(x * 3 + y); put(y * 5); put(x + y * 2); put(255); }                      // smooth, opaque
            else if (kind == 1) { put(noise); put(noise >> 8); put(noise >> 16); put(noise >> 24); }        // noise, any alpha
            else if (kind == 2) { put(x * 3); put(y * 3); put(77); put(x % 3 ? 255 : 0); }                   // colour under zero alpha
            else { put(x / 8 % 2 * 255); put(x / 8 % 2 * 255); put(x / 8 % 2 * 255); put(255); }           // two colours
        }
    return image;
}
int Largest(const Image& a, const Image& b, std::size_t firstChannel, std::size_t lastChannel) {
    Check(a.width == b.width && a.height == b.height && a.rgba8.size() == b.rgba8.size(), "size changed");
    int worst = 0;
    for (std::size_t i = 0; i < a.rgba8.size(); ++i)
        if (i % 4 >= firstChannel && i % 4 <= lastChannel) worst = std::max(worst, std::abs(int(a.rgba8[i]) - int(b.rgba8[i])));
    return worst;
}
double Rms(const Image& a, const Image& b) {
    double sum = 0;
    for (std::size_t i = 0; i < a.rgba8.size(); ++i) if (i % 4 != 3) sum += std::pow(double(a.rgba8[i]) - b.rgba8[i], 2);
    return std::sqrt(sum / (double(a.rgba8.size()) * 0.75));
}

// A second user of the pinned encoder, for variants the capsule reads but does not write.
struct Variant {
    std::uint32_t width = 5, height = 3, bits = 8, exponent = 0, channels = 3;
    JxlOrientation orientation = JXL_ORIENT_IDENTITY;
    bool premultiplied = false;
    bool linear = false;
    std::vector<JxlExtraChannelType> extra;      // beyond alpha
    std::vector<std::vector<float>> extraPlanes; // one per entry of `extra`
    unsigned layers = 1;
    bool animation = false;
};
File Write(const Variant& v, const std::vector<float>& samples) {
    JxlEncoder* encoder = JxlEncoderCreate(nullptr);
    const auto need = [](JxlEncoderStatus status) { Check(status == JXL_ENC_SUCCESS, "test encoder failed"); };
    JxlBasicInfo info;
    JxlEncoderInitBasicInfo(&info);
    const bool alpha = v.channels == 2 || v.channels == 4;
    info.xsize = v.width; info.ysize = v.height; info.bits_per_sample = v.bits; info.exponent_bits_per_sample = v.exponent;
    info.num_color_channels = v.channels < 3 ? 1 : 3;
    info.num_extra_channels = (alpha ? 1u : 0u) + static_cast<std::uint32_t>(v.extra.size());
    info.alpha_bits = alpha ? v.bits : 0;
    info.alpha_exponent_bits = alpha ? v.exponent : 0;
    info.alpha_premultiplied = v.premultiplied ? JXL_TRUE : JXL_FALSE;
    info.uses_original_profile = JXL_TRUE;
    info.orientation = v.orientation;
    if (v.animation) { info.have_animation = JXL_TRUE; info.animation.tps_numerator = 10; info.animation.tps_denominator = 1; }
    JxlEncoderAllowExpertOptions(encoder);
    need(JxlEncoderSetCodestreamLevel(encoder, 10));
    need(JxlEncoderSetBasicInfo(encoder, &info));
    JxlColorEncoding colour;
    if (v.linear) JxlColorEncodingSetToLinearSRGB(&colour, v.channels < 3 ? JXL_TRUE : JXL_FALSE);
    else JxlColorEncodingSetToSRGB(&colour, v.channels < 3 ? JXL_TRUE : JXL_FALSE);
    need(JxlEncoderSetColorEncoding(encoder, &colour));
    if (v.premultiplied) {
        JxlExtraChannelInfo extra;
        JxlEncoderInitExtraChannelInfo(JXL_CHANNEL_ALPHA, &extra);
        extra.bits_per_sample = v.bits; extra.exponent_bits_per_sample = v.exponent; extra.alpha_premultiplied = JXL_TRUE;
        need(JxlEncoderSetExtraChannelInfo(encoder, 0, &extra));
    }
    for (std::size_t i = 0; i < v.extra.size(); ++i) {
        JxlExtraChannelInfo extra;
        JxlEncoderInitExtraChannelInfo(v.extra[i], &extra);
        extra.bits_per_sample = v.bits; extra.exponent_bits_per_sample = v.exponent;
        if (v.extra[i] == JXL_CHANNEL_SPOT_COLOR) { extra.spot_color[0] = 1; extra.spot_color[1] = 0; extra.spot_color[2] = 0; extra.spot_color[3] = 1; }
        need(JxlEncoderSetExtraChannelInfo(encoder, i + (alpha ? 1 : 0), &extra));
    }
    auto* settings = JxlEncoderFrameSettingsCreate(encoder, nullptr);
    need(JxlEncoderSetFrameLossless(settings, JXL_TRUE));
    need(JxlEncoderFrameSettingsSetOption(settings, JXL_ENC_FRAME_SETTING_EFFORT, 3));
    const JxlPixelFormat format = {v.channels, JXL_TYPE_FLOAT, JXL_NATIVE_ENDIAN, 0}, plane = {1, JXL_TYPE_FLOAT, JXL_NATIVE_ENDIAN, 0};
    for (unsigned layer = 0; layer < v.layers; ++layer) {
        if (v.animation) {
            JxlFrameHeader header;
            JxlEncoderInitFrameHeader(&header);
            header.duration = 1;
            need(JxlEncoderSetFrameHeader(settings, &header));
        }
        need(JxlEncoderAddImageFrame(settings, &format, samples.data(), samples.size() * sizeof(float)));
        for (std::size_t i = 0; i < v.extra.size(); ++i)
            need(JxlEncoderSetExtraChannelBuffer(settings, &plane, v.extraPlanes[i].data(), v.extraPlanes[i].size() * sizeof(float), static_cast<std::uint32_t>(i + (alpha ? 1 : 0))));
    }
    JxlEncoderCloseInput(encoder);
    File file(1 << 20);
    auto* next = reinterpret_cast<std::uint8_t*>(file.data());
    std::size_t left = file.size();
    need(JxlEncoderProcessOutput(encoder, &next, &left));
    file.resize(file.size() - left);
    JxlEncoderDestroy(encoder);
    return file;
}

void RoundTrips() {
    for (int kind = 0; kind < 4; ++kind)
        for (const auto& [width, height] : {std::pair{1u, 1u}, {1u, 300u}, {257u, 3u}, {40u, 30u}, {270u, 24u}, {20u, 260u}}) {
            const auto image = Make(width, height, kind);
            const auto encoded = jxl::Encode(image);
            CheckError(encoded.error, jxl::Error::none, "lossless encode");
            Check(encoded.alphaStored == (kind == 1 || kind == 2), "alpha storage");
            Check(jxl::Sniff(encoded.bytes), "sniff rejected own output");
            const auto decoded = jxl::Decode(encoded.bytes);
            CheckError(decoded.error, jxl::Error::none, "lossless decode");
            Check(decoded.image.width == width && decoded.image.height == height && decoded.image.rgba8 == image.rgba8, "lossless round trip changed pixels");
            Check(decoded.info.frames == 1 && decoded.info.bitsPerSample == 8 && !decoded.info.xyb && decoded.info.colour == jxl::Colour::srgb && !decoded.info.trailingBytes, "lossless info");
            Check(jxl::Encode(image).bytes == encoded.bytes, "encoding is not deterministic");
        }
    const auto smooth = Make(60, 45, 0), transparent = Make(60, 45, 2);
    for (int effort = 1; effort <= 9; ++effort) {
        for (const auto* image : {&smooth, &transparent}) {
            const auto exact = jxl::Encode(*image, {0.0f, effort});
            CheckError(exact.error, jxl::Error::none, "effort");
            Check(jxl::Decode(exact.bytes).image.rgba8 == image->rgba8, "effort " + std::to_string(effort) + " is not lossless");
        }
        const auto lossy = jxl::Encode(smooth, {1.0f, effort});
        CheckError(lossy.error, jxl::Error::none, "lossy effort");
        const auto decoded = jxl::Decode(lossy.bytes);
        Check(decoded && decoded.info.xyb && Rms(decoded.image, smooth) < 8.0, "lossy effort " + std::to_string(effort) + " is far from the source: " + std::to_string(Rms(decoded.image, smooth)));
        Check(jxl::Encode(smooth, {1.0f, effort}).bytes == lossy.bytes, "lossy encoding is not deterministic");
    }
    std::size_t previous = SIZE_MAX;
    double error = 0;
    for (const float distance : {0.1f, 1.0f, 4.0f, 15.0f, 25.0f}) {
        const auto noisy = Make(60, 45, 1);
        const auto encoded = jxl::Encode(noisy, {distance, 5});
        CheckError(encoded.error, jxl::Error::none, "distance");
        const auto decoded = jxl::Decode(encoded.bytes);
        Check(decoded && Largest(decoded.image, noisy, 3, 3) == 0, "lossy output changed alpha");
        const double rms = Rms(decoded.image, noisy);
        Check(encoded.bytes.size() < previous && rms > error, "distance does not trade size for error");
        previous = encoded.bytes.size(); error = rms;
    }
    Check(jxl::DistanceFromQuality(100) == 0 && jxl::DistanceFromQuality(90) == 1.0f && jxl::DistanceFromQuality(1) <= 25.0f, "quality mapping");
}

std::uint8_t Srgb8(double linear) {
    linear = std::clamp(linear, 0.0, 1.0);
    return static_cast<std::uint8_t>(std::lround(255 * (linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - 0.055)));
}
double Linear(double encoded) { return encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4); }
Image Formula(const std::function<void(std::uint32_t, std::uint32_t, std::uint8_t*)>& pixel) { // the 12 x 8 fixtures
    Image image;
    image.width = 12; image.height = 8; image.rgba8.assign(12 * 8 * 4, 255);
    for (std::uint32_t y = 0; y < 8; ++y) for (std::uint32_t x = 0; x < 12; ++x) pixel(x, y, image.rgba8.data() + (y * 12 + x) * 4);
    return image;
}
void Rgb(std::uint32_t x, std::uint32_t y, std::uint8_t* p) {
    p[0] = static_cast<std::uint8_t>(x * 20); p[1] = static_cast<std::uint8_t>(y * 30); p[2] = static_cast<std::uint8_t>((x + y) * 12);
}
void ForeignFiles() { // cjxl 0.7.0 output with exact or computed expected values
    auto decoded = jxl::Decode(Bytes(fixtureRgb8));
    CheckError(decoded.error, jxl::Error::none, "cjxl rgb");
    Check(decoded.image.rgba8 == Formula(Rgb).rgba8, "cjxl rgb pixels");
    decoded = jxl::Decode(Bytes(fixtureGray));
    CheckError(decoded.error, jxl::Error::none, "cjxl gray");
    Check(decoded.image.rgba8 == Formula([](auto x, auto y, auto* p) { p[0] = p[1] = p[2] = static_cast<std::uint8_t>(x * 10 + y * 17); }).rgba8, "cjxl gray pixels");
    decoded = jxl::Decode(Bytes(fixtureJpeg));
    Check(decoded && decoded.info.jpegReconstructionDropped && decoded.image.width == 48 && decoded.image.height == 32, "JPEG transcode");
    // Display P3 samples: the published P3 -> sRGB matrix.
    decoded = jxl::Decode(Bytes(fixtureP3));
    CheckError(decoded.error, jxl::Error::none, "cjxl P3");
    Check(decoded.info.colour == jxl::Colour::enumerated, "P3 colour kind");
    const auto p3 = Formula([](auto x, auto y, auto* p) {
        Rgb(x, y, p);
        const double r = Linear(p[0] / 255.0), g = Linear(p[1] / 255.0), b = Linear(p[2] / 255.0);
        p[0] = Srgb8(1.2249401763 * r - 0.2249401763 * g);
        p[1] = Srgb8(-0.0420569547 * r + 1.0420569547 * g);
        p[2] = Srgb8(-0.0196375546 * r - 0.0786360456 * g + 1.0982736001 * b);
    });
    Check(Largest(decoded.image, p3, 0, 3) <= 1, "P3 conversion");
    // HDR is refused, or tone mapped on request.
    for (const auto& file : {Bytes(fixturePq), Bytes(fixtureHlg)}) {
        const auto refused = jxl::Decode(file);
        CheckError(refused.error, jxl::Error::hdr_unsupported, "HDR");
        Check(refused.image.rgba8.empty(), "failure carries an image");
        const auto mapped = jxl::Decode(file, {true});
        CheckError(mapped.error, jxl::Error::none, "tone mapping");
        Check(mapped.info.toneMapped && mapped.image.rgba8[0] == 0, "tone mapped image");
        const auto* end = mapped.image.rgba8.data() + mapped.image.rgba8.size() - 4;
        Check(end[0] > 150 && end[1] > 150, "tone mapped highlights are dark");
    }
}

// An XYB-coded HLG file mastered for 1000 cd/m2 has the BT.2100 OOTF applied once, for the 255 cd/m2 target.
void LossyHlg() {
    constexpr std::uint32_t size = 64;
    constexpr double signals[] = {0.25, 0.5, 0.7, 0.9};
    std::vector<float> samples;
    for (std::uint32_t y = 0; y < size; ++y)
        for (std::uint32_t x = 0; x < size; ++x)
            for (int c = 0; c < 3; ++c) samples.push_back(static_cast<float>(signals[x / 32 + y / 32 * 2]));
    JxlEncoder* encoder = JxlEncoderCreate(nullptr);
    const auto need = [](JxlEncoderStatus status) { Check(status == JXL_ENC_SUCCESS, "HLG test encoder failed"); };
    JxlBasicInfo info;
    JxlEncoderInitBasicInfo(&info);
    info.xsize = info.ysize = size; info.bits_per_sample = 16; info.uses_original_profile = JXL_FALSE; info.intensity_target = 1000;
    need(JxlEncoderSetBasicInfo(encoder, &info));
    JxlColorEncoding colour{};
    colour.color_space = JXL_COLOR_SPACE_RGB; colour.white_point = JXL_WHITE_POINT_D65; colour.primaries = JXL_PRIMARIES_2100;
    colour.transfer_function = JXL_TRANSFER_FUNCTION_HLG; colour.rendering_intent = JXL_RENDERING_INTENT_RELATIVE;
    need(JxlEncoderSetColorEncoding(encoder, &colour));
    auto* settings = JxlEncoderFrameSettingsCreate(encoder, nullptr);
    need(JxlEncoderSetFrameDistance(settings, 0.1f));
    const JxlPixelFormat format = {3, JXL_TYPE_FLOAT, JXL_NATIVE_ENDIAN, 0};
    need(JxlEncoderAddImageFrame(settings, &format, samples.data(), samples.size() * sizeof(float)));
    JxlEncoderCloseInput(encoder);
    File file(1 << 16);
    auto* next = reinterpret_cast<std::uint8_t*>(file.data());
    std::size_t left = file.size();
    need(JxlEncoderProcessOutput(encoder, &next, &left));
    file.resize(file.size() - left);
    JxlEncoderDestroy(encoder);
    CheckError(jxl::Decode(file).error, jxl::Error::hdr_unsupported, "lossy HLG");
    const auto decoded = jxl::Decode(file, {true});
    CheckError(decoded.error, jxl::Error::none, "lossy HLG tone mapping");
    Check(decoded.info.xyb && decoded.info.toneMapped, "lossy HLG info");
    const double gamma = 1.2 * std::pow(1.111, std::log2(255.0 / 1000.0));
    for (std::uint32_t i = 0; i < 4; ++i) {
        const double e = signals[i];
        const double scene = e <= 0.5 ? e * e / 3 : (std::exp((e - 0.55991073) / 0.17883277) + 0.28466892) / 12;
        const int want = Srgb8(std::pow(scene, gamma));
        const int got = decoded.image.rgba8[((i / 2 * 32 + 16) * size + i % 2 * 32 + 16) * 4 + 1];
        Check(std::abs(got - want) <= 3, "lossy HLG level " + std::to_string(i) + ": " + std::to_string(got) + ", expected " + std::to_string(want));
    }
}

void Variants() {
    std::vector<float> rgb;
    for (int i = 0; i < 5 * 3 * 3; ++i) rgb.push_back(static_cast<float>(i * 5) / 255.0f);
    const auto at = [&](std::size_t x, std::size_t y, std::size_t c) { return static_cast<int>((y * 5 + x) * 3 + c) * 5; };
    for (int orientation = 1; orientation <= 8; ++orientation) {
        Variant v;
        v.orientation = static_cast<JxlOrientation>(orientation);
        const auto decoded = jxl::Decode(Write(v, rgb));
        CheckError(decoded.error, jxl::Error::none, "orientation");
        const bool turned = orientation >= 5;
        Check(decoded.image.width == (turned ? 3u : 5u) && decoded.image.height == (turned ? 5u : 3u) && decoded.info.orientationApplied == (orientation != 1), "orientation size");
        for (std::size_t y = 0; y < decoded.image.height; ++y)
            for (std::size_t x = 0; x < decoded.image.width; ++x) {
                std::size_t sx = x, sy = y; // stored position of displayed pixel (x, y), Exif numbering
                switch (orientation) {
                    case 2: sx = 4 - x; break;
                    case 3: sx = 4 - x; sy = 2 - y; break;
                    case 4: sy = 2 - y; break;
                    case 5: sx = y; sy = x; break;
                    case 6: sx = y; sy = 2 - x; break;
                    case 7: sx = 4 - y; sy = 2 - x; break;
                    case 8: sx = 4 - y; sy = x; break;
                    default: break;
                }
                for (std::size_t c = 0; c < 3; ++c)
                    Check(decoded.image.rgba8[(y * decoded.image.width + x) * 4 + c] == at(sx, sy, c), "orientation " + std::to_string(orientation) + " pixels");
            }
    }
    // Associated alpha is divided out in the image's own (here linear) space; colour under zero alpha stays as stored.
    Variant v;
    v.width = 4; v.height = 1; v.channels = 4; v.bits = 32; v.exponent = 8; v.premultiplied = true; v.linear = true;
    auto decoded = jxl::Decode(Write(v, {0.25f, 0.1f, 0.0f, 0.5f, 0.1f, 0.1f, 0.1f, 0.0f, 2.0f, -1.0f, 0.5f, 1.0f, 0.2f, 0.2f, 0.2f, 1.0f}));
    CheckError(decoded.error, jxl::Error::none, "premultiplied float");
    const std::vector<std::uint8_t> expected = {Srgb8(0.5), Srgb8(0.2), 0, 128, Srgb8(0.1), Srgb8(0.1), Srgb8(0.1), 0, 255, 0, Srgb8(0.5), 255, Srgb8(0.2), Srgb8(0.2), Srgb8(0.2), 255};
    std::string got;
    for (const auto value : decoded.image.rgba8) got += " " + std::to_string(value);
    Check(decoded.image.rgba8 == expected && decoded.info.floatSamples && decoded.info.clampedSamples == 2,
        "premultiplied float pixels:" + got + ", clamped " + std::to_string(decoded.info.clampedSamples));
    // Not-a-number samples become 0 and are counted.
    v = {}; v.width = 2; v.height = 1; v.bits = 32; v.exponent = 8;
    decoded = jxl::Decode(Write(v, {std::nanf(""), 0.5f, INFINITY, 1.0f, 0.0f, 0.25f}));
    CheckError(decoded.error, jxl::Error::none, "not a number");
    Check(decoded.image.rgba8[0] == 0 && decoded.image.rgba8[1] == 128 && decoded.image.rgba8[2] == 255 && decoded.info.clampedSamples == 2, "not-a-number pixels");
    // Gray with alpha, 16-bit.
    v = {}; v.width = 2; v.height = 1; v.channels = 2; v.bits = 16;
    decoded = jxl::Decode(Write(v, {0.5f, 1.0f, 1.0f, 0.25f}));
    Check(decoded && decoded.image.rgba8 == std::vector<std::uint8_t>{128, 128, 128, 255, 255, 255, 255, 64} && decoded.image.sourceBitsPerChannel == 16, "gray and alpha");
    // Spot colour is rendered; depth is dropped and counted.
    v = {}; v.width = 2; v.height = 1; v.extra = {JXL_CHANNEL_SPOT_COLOR, JXL_CHANNEL_DEPTH}; v.extraPlanes = {{1.0f, 0.0f}, {0.5f, 0.5f}};
    decoded = jxl::Decode(Write(v, {0, 0, 1, 0, 0, 1}));
    CheckError(decoded.error, jxl::Error::none, "extra channels");
    Check(decoded.info.spotChannels == 1 && decoded.info.extraChannelsDropped == 1, "extra channel counts");
    Check(decoded.image.rgba8 == std::vector<std::uint8_t>{255, 0, 0, 255, 0, 0, 255, 255}, "spot colour rendering");
    // Animation: the first frame, all frames counted, the frame limit at its boundary, truncation in a later frame.
    v = {}; v.animation = true; v.layers = 7;
    const auto animation = Write(v, rgb);
    decoded = jxl::Decode(animation);
    Check(decoded && decoded.info.frames == 7 && decoded.image.frameCount == 7 && decoded.image.rgba8[4] == 15, "animation");
    jxl::Limits limits;
    limits.maximumFrames = 7;
    Check(bool(jxl::Decode(animation, {}, limits)), "frame limit boundary");
    limits.maximumFrames = 6;
    CheckError(jxl::Decode(animation, {}, limits).error, jxl::Error::frame_limit, "frame limit");
    CheckError(jxl::Decode(std::span(animation).first(animation.size() - 3)).error, jxl::Error::truncated, "truncated last frame");
    // Layers of a still are composited; each one costs work.
    v = {}; v.width = 200; v.height = 200; v.layers = 40;
    const std::vector<float> flat(200 * 200 * 3, 0.5f);
    const auto layered = Write(v, flat);
    decoded = jxl::Decode(layered);
    Check(decoded && decoded.info.frames == 1 && decoded.image.rgba8[0] == 128, "layers");
    limits = {}; limits.workBaseBytes = 8u << 20; limits.workBytesPerPixel = 0;
    CheckError(jxl::Decode(layered, {}, limits).error, jxl::Error::work_limit, "work limit");
}

void Box(File& out, const char* type, std::span<const std::byte> body, int sizeKind = 0) {
    const auto be = [&](std::uint64_t value, int bytes) { while (bytes--) out.push_back(std::byte(value >> (bytes * 8) & 0xff)); };
    be(sizeKind == 2 ? 0 : sizeKind == 1 ? 1 : body.size() + 8, 4);
    for (int i = 0; i < 4; ++i) out.push_back(std::byte(type[i]));
    if (sizeKind == 1) be(body.size() + 16, 8);
    out.insert(out.end(), body.begin(), body.end());
}
File Start() {
    const unsigned char bytes[] = {0,0,0,12,'J','X','L',' ',13,10,0x87,10, 0,0,0,20,'f','t','y','p','j','x','l',' ',0,0,0,0,'j','x','l',' '};
    return Bytes(bytes);
}
void Part(File& out, std::uint32_t index, std::span<const std::byte> body) {
    File part;
    for (int shift = 24; shift >= 0; shift -= 8) part.push_back(std::byte(index >> shift & 0xff));
    part.insert(part.end(), body.begin(), body.end());
    Box(out, "jxlp", part);
}
void Containers() {
    const auto image = Formula(Rgb);
    const auto stream = Bytes(fixtureRgb8);
    const auto whole = std::span<const std::byte>(stream);
    const auto same = [&](const File& file, const std::string& what) {
        auto decoded = jxl::Decode(file);
        CheckError(decoded.error, jxl::Error::none, what);
        Check(decoded.image.rgba8 == image.rgba8, what + ": pixels");
        return decoded.info;
    };
    for (int kind = 0; kind < 3; ++kind) { auto file = Start(); Box(file, "jxlc", whole, kind); Check(same(file, "jxlc").container, "container flag"); }
    auto file = Start();
    Box(file, "jxll", whole.first(1)); Box(file, "Exif", whole.first(9)); Box(file, "jxlc", whole); Box(file, "xml ", {}); Box(file, "what", {}); Box(file, "free", {});
    Check(same(file, "metadata").metadataBoxesDropped == 3, "metadata count");
    file = Start(); Box(file, "brob", Bytes({'j','b','r','d',0})); Box(file, "jxlc", whole);
    Check(same(file, "packed reconstruction").jpegReconstructionDropped, "packed reconstruction flag");
    file = Start(); // every byte in its own part, an empty part in the middle
    for (std::size_t i = 0; i < stream.size(); ++i) Part(file, static_cast<std::uint32_t>(i), whole.subspan(i, 1));
    Part(file, static_cast<std::uint32_t>(stream.size()) | 0x80000000u, {});
    same(file, "one-byte parts");
    file = Start(); Part(file, 1 | 0x80000000u, whole.subspan(20)); Part(file, 0, whole.first(20)); same(file, "parts out of order");
    auto bare = stream; bare.resize(bare.size() + 5);
    Check(same(bare, "trailing bytes").trailingBytes == 5, "trailing byte count");

    const auto rejects = [&](const File& bad, jxl::Error want, const std::string& what) { CheckError(jxl::Decode(bad).error, want, what); };
    file = Start(); rejects(file, jxl::Error::truncated, "no codestream");
    file = Start(); Box(file, "jxlc", whole); Box(file, "jxlc", whole); rejects(file, jxl::Error::invalid_container, "two codestreams");
    file = Start(); Box(file, "jxlc", whole); Part(file, 0x80000000u, whole); rejects(file, jxl::Error::invalid_container, "mixed codestreams");
    file = Start(); Part(file, 0, whole.first(20)); rejects(file, jxl::Error::truncated, "missing last part");
    file = Start(); Part(file, 0, whole.first(20)); Part(file, 2 | 0x80000000u, whole.subspan(20)); rejects(file, jxl::Error::truncated, "missing middle part");
    file = Start(); Part(file, 0, whole.first(20)); Part(file, 0 | 0x80000000u, whole.subspan(20)); rejects(file, jxl::Error::invalid_container, "duplicate part");
    file = Start(); Part(file, 0x80000000u, whole.first(20)); Part(file, 1 | 0x80000000u, whole.subspan(20)); rejects(file, jxl::Error::invalid_container, "part after the last");
    file = Start(); Box(file, "jxlc", whole); file[23] = std::byte{'x'}; rejects(file, jxl::Error::invalid_container, "wrong brand");
    file = Start(); file.resize(12); Box(file, "jxlc", whole); rejects(file, jxl::Error::invalid_container, "no file type");
    file = Start(); Box(file, "jxlc", whole); Box(file, "Exif", whole); file.pop_back(); rejects(file, jxl::Error::truncated, "cut metadata box");
    file = Start(); Box(file, "jxlc", whole); file[35] = std::byte{3}; rejects(file, jxl::Error::invalid_container, "box smaller than its header");
    rejects(Bytes({'P', 'N', 'G', '!'}), jxl::Error::wrong_magic, "wrong magic");
    rejects({}, jxl::Error::truncated, "empty");
}

void LimitsAndRejections() {
    const auto file = Bytes(fixtureRgb8);
    const auto with = [&](auto change) { jxl::Limits limits; change(limits); return jxl::Decode(file, {}, limits).error; };
    using E = jxl::Error;
    CheckError(with([&](auto& l) { l.maximumSourceBytes = file.size(); }), E::none, "source boundary");
    CheckError(with([&](auto& l) { l.maximumSourceBytes = file.size() - 1; }), E::source_limit, "source limit");
    CheckError(with([](auto& l) { l.maximumPixels = 96; }), E::none, "pixel boundary");
    CheckError(with([](auto& l) { l.maximumPixels = 95; }), E::pixel_limit, "pixel limit");
    CheckError(with([](auto& l) { l.maximumDimension = 12; }), E::none, "dimension boundary");
    CheckError(with([](auto& l) { l.maximumDimension = 11; }), E::dimension_limit, "dimension limit");
    CheckError(with([](auto& l) { l.maximumWorkBytes = 1000; }), E::memory_limit, "memory limit");
    // A 24-byte header claiming 2^30 x 2^30 pixels is refused before any plane is allocated.
    auto huge = file;
    std::fill(huge.begin() + 2, huge.end(), std::byte{0xfe});
    Check(!jxl::Decode(huge), "huge header accepted");

    const auto image = Make(45, 35, 1);
    const auto encoded = jxl::Encode(image);
    const auto encode = [&](const Image& source, jxl::EncodeOptions options, auto change) { jxl::Limits limits; change(limits); return jxl::Encode(source, options, limits); };
    CheckError(encode(image, {}, [&](auto& l) { l.maximumOutputBytes = encoded.bytes.size() - 1; }).error, E::output_limit, "output limit");
    CheckError(encode(image, {}, [&](auto& l) { l.maximumOutputBytes = 0; }).error, E::output_limit, "zero output limit");
    const auto roomy = encode(image, {}, [&](auto& l) { l.maximumOutputBytes = encoded.bytes.size() + 64; });
    Check(roomy && roomy.bytes == encoded.bytes, "output just under the limit");
    CheckError(encode(image, {}, [](auto& l) { l.maximumPixels = 45 * 35 - 1; }).error, E::pixel_limit, "encode pixel limit");
    CheckError(encode(image, {}, [](auto& l) { l.maximumDimension = 44; }).error, E::dimension_limit, "encode dimension limit");
    CheckError(encode(image, {}, [](auto& l) { l.maximumWorkBytes = 1000; }).error, E::memory_limit, "encode memory limit");
    for (const jxl::EncodeOptions bad : {jxl::EncodeOptions{-1.0f, 7}, {25.5f, 7}, {std::nanf(""), 7}, {0.0f, 0}, {0.0f, 10}})
        CheckError(jxl::Encode(image, bad).error, E::invalid_options, "bad encode options");
    CheckError(jxl::Encode(Image{}).error, E::invalid_image, "empty image");
    auto shorter = image; shorter.rgba8.pop_back();
    CheckError(jxl::Encode(shorter).error, E::invalid_image, "short pixel buffer");
}

void Damage() {
    std::vector<File> files = {Bytes(fixtureRgb8), Bytes(fixtureGray), Bytes(fixtureP3), Bytes(fixturePq), Bytes(fixtureJpeg)};
    registry::Registry formats;
    arken_fmt_jxl_register(formats);
    for (const auto& sample : formats.samples()) files.push_back(sample.bytes);
    files.push_back(jxl::Encode(Make(40, 30, 1), {1.0f, 7}).bytes);
    files.push_back(jxl::Encode(Make(40, 30, 2), {0.0f, 7}).bytes);
    { auto file = Start(); Part(file, 1 | 0x80000000u, std::span(files[0]).subspan(20)); Part(file, 0, std::span(files[0]).first(20)); files.push_back(file); }
    unsigned survived = 0, refused = 0;
    jxl::Limits limits;
    limits.maximumPixels = 1u << 20; limits.maximumWorkBytes = 256u << 20; limits.workBaseBytes = 1u << 30;
    Random random;
    for (const auto& file : files) {
        const auto step = std::max<std::size_t>(1, file.size() / 400);
        for (std::size_t cut = 0; cut < file.size(); cut += step) {
            const auto partial = jxl::Decode(std::span(file).first(cut), {true}, limits);
            Check(!partial && partial.image.rgba8.empty(), "truncated input accepted at " + std::to_string(cut) + " of " + std::to_string(file.size()));
        }
        for (int round = 0; round < 250; ++round) {
            auto bad = file;
            for (std::uint32_t flips = 1 + random.next() % 4; flips; --flips) {
                const auto at = random.next() % bad.size();
                bad[at] ^= std::byte(1u << (random.next() % 8));
            }
            const auto decoded = jxl::Decode(bad, {true}, limits);
            if (decoded) { ++survived; Check(decoded.image.rgba8.size() == std::size_t(decoded.image.width) * decoded.image.height * 4, "inconsistent image"); }
            else { ++refused; Check(decoded.image.rgba8.empty() && jxl::ErrorCode(decoded.error) != "unknown", "failure carries an image"); }
        }
    }
    Check(survived && refused, "mutation sweep is one-sided");
}

void Registry() {
    registry::Registry formats;
    arken_fmt_jxl_register(formats);
    Check(formats.format("jxl") && formats.formatForFileName("Photo.JXL") == formats.format("jxl"), "format lookup");
    Check(formats.samples().size() == 3, "samples");
    for (const auto& sample : formats.samples()) {
        Check(formats.format("jxl")->sniff(sample.bytes), "sniff rejected a sample");
        const auto converted = formats.convert("jxl", "jxl", sample.bytes);
        Check(bool(converted) && converted.mediaType == "image/jxl" && !converted.lossy, "sample " + sample.name);
        Check(formats.convert("jxl", "jxl", sample.bytes).bytes == converted.bytes, "sample is not deterministic");
        Check(jxl::Decode(converted.bytes).image.rgba8 == jxl::Decode(sample.bytes).image.rgba8, "sample pixels changed");
    }
    const auto report = [](const auto& conversion, std::string_view name) {
        for (const auto& [key, value] : conversion.report) if (key == name) return value;
        return std::string();
    };
    const auto rgba16 = jxl::Decode(formats.samples()[0].bytes);
    Check(rgba16 && rgba16.image.rgba8 == Formula([](auto x, auto y, auto* p) {
        const auto round = [](std::uint32_t v) { return static_cast<std::uint8_t>((v + 128) / 257); };
        p[0] = round(x * 5000); p[1] = round(y * 8000); p[2] = round((x + y) * 3000); p[3] = round(65535 - x * 5000);
    }).rgba8, "16-bit sample pixels");
    const auto animation = formats.convert("jxl", "jxl", formats.samples()[2].bytes);
    Check(report(animation, "source_frames") == "3" && report(animation, "frames_dropped") == "2" && report(animation, "lossy_output") == "false", "animation report");
    const auto with = [&](std::initializer_list<std::pair<const char*, const char*>> values, const File& file) {
        registry::Options options;
        for (const auto& [name, value] : values) options.set(name, value);
        return formats.convert("jxl", "jxl", file, options);
    };
    const auto& lossy = formats.samples()[1].bytes;
    for (const char* distance : {"0.1", "1", "2.25", "15", "15.0"}) Check(report(with({{"distance", distance}}, lossy), "lossy_output") == "true", std::string("distance ") + distance);
    Check(report(with({{"distance", "0"}}, lossy), "lossy_output") == "false" && report(with({{"quality", "100"}}, lossy), "lossy_output") == "false", "lossless options");
    Check(report(with({{"quality", "1"}, {"effort", "1"}}, lossy), "lossy_output") == "true", "quality");
    for (const char* distance : {"0.09", "15.0001", "-1", "", ".5", "1.", "1.23456", "nan", "1e1", "99999"})
        Check(with({{"distance", distance}}, lossy).failure->code == "invalid_options", std::string("bad distance accepted: ") + distance);
    Check(with({{"quality", "0"}}, lossy).failure->code == "invalid_options" && with({{"effort", "10"}}, lossy).failure->code == "invalid_options"
        && with({{"tone_map", "yes"}}, lossy).failure->code == "invalid_options" && with({{"quality", "50"}, {"distance", "1"}}, lossy).failure->code == "invalid_options"
        && with({{"speed", "1"}}, lossy).failure->code == "invalid_options", "bad option accepted");
    Check(with({}, Bytes(fixturePq)).failure->code == "hdr_unsupported" && report(with({{"tone_map", "true"}}, Bytes(fixturePq)), "tone_mapped") == "true", "HDR route");
    registry::Limits limits; limits.maximumModelBytes = 4 * 95;
    Check(formats.convert("jxl", "jxl", Bytes(fixtureRgb8), {}, limits).failure->code == "pixel_limit", "model limit ignored");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(jxl::revision).c_str()); return 0; }
    try { RoundTrips(); ForeignFiles(); LossyHlg(); Variants(); Containers(); LimitsAndRejections(); Damage(); Registry(); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("JPEG XL format checks passed: %u\n", checks);
    return 0;
}
