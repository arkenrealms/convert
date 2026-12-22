#include "arken_fmt_qoi_v1/qoi.hpp"
#include <algorithm>
#include <array>
#include <new>

namespace arken::fmt::qoi {
namespace {
using Bytes = std::span<const std::byte>;
constexpr std::array<std::uint8_t, 4> magic = {'q', 'o', 'i', 'f'};
constexpr std::array<std::uint8_t, 8> endMarker = {0, 0, 0, 0, 0, 0, 0, 1};
constexpr std::size_t headerBytes = 14;
constexpr std::uint32_t longestRun = 62; // 63 and 64 would collide with the RGB and RGBA tags
constexpr std::uint8_t tagIndex = 0x00, tagDiff = 0x40, tagLuma = 0x80, tagRun = 0xc0, tagRgb = 0xfe, tagRgba = 0xff;

struct Pixel {
    std::uint8_t r = 0, g = 0, b = 0, a = 0;
    bool operator==(const Pixel&) const = default;
};
std::size_t Slot(const Pixel& p) { return (p.r * 3u + p.g * 5u + p.b * 7u + p.a * 11u) % 64u; }
std::uint8_t U8(std::byte b) { return std::to_integer<std::uint8_t>(b); }
std::uint8_t Low(std::uint32_t v) { return static_cast<std::uint8_t>(v & 0xffu); }
std::uint32_t Be32(Bytes b, std::size_t p) {
    return (std::uint32_t{U8(b[p])} << 24) | (std::uint32_t{U8(b[p + 1])} << 16) | (std::uint32_t{U8(b[p + 2])} << 8) | U8(b[p + 3]);
}
// Wrapping channel difference as a signed value, -128..127.
int Delta(std::uint8_t now, std::uint8_t before) {
    const int wrapped = Low(std::uint32_t{now} - before);
    return wrapped < 128 ? wrapped : wrapped - 256;
}
int Wrap(int value) { return Delta(static_cast<std::uint8_t>(value & 0xff), 0); }
// Fewest chunk bytes that can describe this many pixels.
std::uint64_t LeastChunkBytes(std::uint64_t pixels) { return (pixels + longestRun - 1) / longestRun; }

DecodeResult DecodeFailed(Error error) {
    DecodeResult result;
    result.error = error;
    return result;
}
EncodeResult EncodeFailed(Error error) {
    EncodeResult result;
    result.error = error;
    return result;
}
Error CheckSize(std::uint32_t width, std::uint32_t height, const Limits& limits) {
    if (!width || !height) return Error::invalid_dimensions;
    if (width > limits.maximumDimension || height > limits.maximumDimension) return Error::dimension_limit;
    if (std::uint64_t{width} * height > std::min<std::uint64_t>(limits.maximumPixels, SIZE_MAX / 8)) return Error::pixel_limit;
    return Error::none;
}
}

DecodeResult Decode(Bytes source, const Limits& limits) noexcept {
    try {
        if (source.size() > limits.maximumSourceBytes) return DecodeFailed(Error::source_limit);
        for (std::size_t i = 0; i < std::min(source.size(), magic.size()); ++i)
            if (U8(source[i]) != magic[i]) return DecodeFailed(Error::wrong_magic);
        if (source.size() < headerBytes) return DecodeFailed(Error::truncated);
        const std::uint32_t width = Be32(source, 4), height = Be32(source, 8);
        const std::uint8_t channels = U8(source[12]), colorspace = U8(source[13]);
        if (channels != 3 && channels != 4) return DecodeFailed(Error::invalid_channels);
        if (colorspace > 1) return DecodeFailed(Error::invalid_colorspace);
        if (const auto error = CheckSize(width, height, limits); error != Error::none) return DecodeFailed(error);
        const std::uint64_t pixels = std::uint64_t{width} * height;
        if (source.size() < headerBytes + endMarker.size() + LeastChunkBytes(pixels)) return DecodeFailed(Error::truncated);

        DecodeResult result;
        result.channels = channels;
        result.colorspace = static_cast<Colorspace>(colorspace);
        result.image.width = width;
        result.image.height = height;
        result.image.rgba8.resize(static_cast<std::size_t>(pixels * 4));
        std::uint8_t* out = result.image.rgba8.data();
        std::array<Pixel, 64> seen{};
        Pixel pixel{0, 0, 0, 255};
        const std::size_t end = source.size() - endMarker.size(); // chunks never reach into the end marker
        std::size_t at = headerBytes;
        for (std::uint64_t left = pixels; left;) {
            if (at >= end) return DecodeFailed(Error::truncated);
            const std::uint8_t tag = U8(source[at++]);
            std::uint32_t count = 1;
            if (tag == tagRgb || tag == tagRgba) {
                const std::size_t operands = tag == tagRgb ? 3 : 4;
                if (end - at < operands) return DecodeFailed(Error::truncated);
                pixel.r = U8(source[at]);
                pixel.g = U8(source[at + 1]);
                pixel.b = U8(source[at + 2]);
                if (operands == 4) pixel.a = U8(source[at + 3]);
                at += operands;
            } else if ((tag & 0xc0) == tagIndex) {
                pixel = seen[tag];
            } else if ((tag & 0xc0) == tagDiff) {
                pixel.r = Low(pixel.r + ((tag >> 4) & 3u) - 2u);
                pixel.g = Low(pixel.g + ((tag >> 2) & 3u) - 2u);
                pixel.b = Low(pixel.b + (tag & 3u) - 2u);
            } else if ((tag & 0xc0) == tagLuma) {
                if (at >= end) return DecodeFailed(Error::truncated);
                const std::uint32_t second = U8(source[at++]), green = (tag & 0x3fu) - 32u;
                pixel.r = Low(pixel.r + green + (second >> 4) - 8u);
                pixel.g = Low(pixel.g + green);
                pixel.b = Low(pixel.b + green + (second & 15u) - 8u);
            } else {
                count = (tag & 0x3fu) + 1;
                if (count > left) return DecodeFailed(Error::run_overflow);
            }
            // Also after a run: a run before any other chunk makes opaque black available to INDEX.
            seen[Slot(pixel)] = pixel;
            const std::uint8_t alpha = channels == 4 ? pixel.a : std::uint8_t{255};
            if (alpha != pixel.a) result.ignoredAlphaPixels += count;
            left -= count;
            for (; count; --count) {
                out[0] = pixel.r;
                out[1] = pixel.g;
                out[2] = pixel.b;
                out[3] = alpha;
                out += 4;
            }
        }
        for (std::size_t i = 0; i < endMarker.size(); ++i)
            if (U8(source[at + i]) != endMarker[i]) return DecodeFailed(Error::invalid_end_marker);
        if (at != end) return DecodeFailed(Error::trailing_data);
        return result;
    } catch (const std::bad_alloc&) { return DecodeFailed(Error::allocation_failed); }
}

EncodeResult Encode(const arken::image::v1::Image& image, const Limits& limits) noexcept {
    try {
        if (!image.width || !image.height || !image.embeddedJpeg.empty()) return EncodeFailed(Error::invalid_image);
        if (const auto error = CheckSize(image.width, image.height, limits); error != Error::none) return EncodeFailed(error);
        const std::uint64_t pixels = std::uint64_t{image.width} * image.height;
        if (image.rgba8.size() != pixels * 4) return EncodeFailed(Error::invalid_image);
        if (headerBytes + endMarker.size() + LeastChunkBytes(pixels) > limits.maximumOutputBytes) return EncodeFailed(Error::output_limit);
        const std::uint8_t* in = image.rgba8.data();
        EncodeResult result;
        result.channels = 3;
        for (std::uint64_t i = 0; i < pixels; ++i)
            if (in[i * 4 + 3] != 255) {
                result.channels = 4;
                break;
            }

        auto& out = result.bytes;
        const auto put = [&out](std::uint32_t value) { out.push_back(static_cast<std::byte>(value & 0xffu)); };
        for (const auto b : magic) put(b);
        for (const auto side : {image.width, image.height})
            for (int shift = 24; shift >= 0; shift -= 8) put(side >> shift);
        put(result.channels);
        put(static_cast<std::uint32_t>(Colorspace::srgb));

        const std::uint64_t chunkEnd = limits.maximumOutputBytes - endMarker.size();
        std::array<Pixel, 64> seen{};
        Pixel previous{0, 0, 0, 255};
        std::uint32_t run = 0;
        const auto flushRun = [&] {
            if (run) put(tagRun | (run - 1));
            run = 0;
        };
        for (std::uint64_t i = 0; i < pixels; ++i, in += 4) {
            const Pixel pixel{in[0], in[1], in[2], in[3]};
            if (pixel == previous) {
                // Not entered in the table, not even at the start: the reference encoder does not either.
                if (++run == longestRun) flushRun();
                continue;
            }
            flushRun();
            const auto slot = Slot(pixel);
            const int r = Delta(pixel.r, previous.r), g = Delta(pixel.g, previous.g), b = Delta(pixel.b, previous.b);
            const int rg = Wrap(r - g), bg = Wrap(b - g);
            if (seen[slot] == pixel) {
                put(tagIndex | static_cast<std::uint32_t>(slot));
            } else {
                seen[slot] = pixel;
                if (pixel.a != previous.a) {
                    for (const std::uint32_t v : {tagRgba, pixel.r, pixel.g, pixel.b, pixel.a}) put(v);
                } else if (r >= -2 && r <= 1 && g >= -2 && g <= 1 && b >= -2 && b <= 1) {
                    put(static_cast<std::uint32_t>(tagDiff | (r + 2) << 4 | (g + 2) << 2 | (b + 2)));
                } else if (rg >= -8 && rg <= 7 && g >= -32 && g <= 31 && bg >= -8 && bg <= 7) {
                    put(static_cast<std::uint32_t>(tagLuma | (g + 32)));
                    put(static_cast<std::uint32_t>((rg + 8) << 4 | (bg + 8)));
                } else {
                    for (const std::uint32_t v : {tagRgb, pixel.r, pixel.g, pixel.b}) put(v);
                }
            }
            if (out.size() > chunkEnd) return EncodeFailed(Error::output_limit);
            previous = pixel;
        }
        flushRun();
        if (out.size() > chunkEnd) return EncodeFailed(Error::output_limit);
        for (const auto b : endMarker) put(b);
        return result;
    } catch (const std::bad_alloc&) { return EncodeFailed(Error::allocation_failed); }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::wrong_magic: return "wrong_magic";
        case Error::invalid_dimensions: return "invalid_dimensions";
        case Error::invalid_channels: return "invalid_channels";
        case Error::invalid_colorspace: return "invalid_colorspace";
        case Error::dimension_limit: return "dimension_limit";
        case Error::pixel_limit: return "pixel_limit";
        case Error::run_overflow: return "run_overflow";
        case Error::invalid_end_marker: return "invalid_end_marker";
        case Error::trailing_data: return "trailing_data";
        case Error::invalid_image: return "invalid_image";
        case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "QOI image converted.";
        case Error::source_limit: return "The QOI file is larger than this conversion admits.";
        case Error::truncated: return "The QOI file ends before all its pixels and its end marker.";
        case Error::wrong_magic: return "The file is not a QOI image.";
        case Error::invalid_dimensions: return "The QOI header declares a width or height of zero.";
        case Error::invalid_channels: return "The QOI header declares a channel count other than 3 or 4.";
        case Error::invalid_colorspace: return "The QOI header declares a colorspace other than 0 (sRGB) or 1 (linear).";
        case Error::dimension_limit: return "The image is wider or taller than this conversion admits.";
        case Error::pixel_limit: return "The image has more pixels than this conversion admits.";
        case Error::run_overflow: return "The QOI file is corrupt: a run of pixels continues past the end of the image.";
        case Error::invalid_end_marker: return "The QOI file is corrupt: its pixels are not followed by the end marker.";
        case Error::trailing_data: return "The QOI file has data after its end marker.";
        case Error::invalid_image: return "The image pixels are inconsistent with the image size.";
        case Error::output_limit: return "The QOI output is larger than this conversion admits.";
        case Error::allocation_failed: return "There is not enough memory for this image.";
    }
    return "QOI conversion failed.";
}
} // namespace arken::fmt::qoi
