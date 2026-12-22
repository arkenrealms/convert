#include "arken_fmt_radiance_v1/radiance.hpp"
#include <algorithm>
#include <cmath>
#include <new>

namespace arken::fmt::radiance {
namespace {
using Pixel = std::array<std::uint8_t, 4>;
constexpr std::size_t minimumRun = 4;

std::array<double, 256> LinearTable() {
    std::array<double, 256> table{};
    for (std::size_t i = 0; i < table.size(); ++i) {
        const double value = static_cast<double>(i) / 255;
        table[i] = value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
    }
    return table;
}
// Mantissas are rounded to nearest: readers other than Radiance's own scale the stored
// mantissa directly, so truncation would darken the picture. The largest mantissa is always
// 128..255, so no pixel can look like a run-length marker (2,2,<128) or an old run (1,1,1).
Pixel Shared(double r, double g, double b) {
    const double largest = std::max({r, g, b});
    if (!(largest > 0)) return {};
    int exponent = 0;
    (void)std::frexp(largest, &exponent);
    if (std::ldexp(largest, 8 - exponent) + 0.5 >= 256) ++exponent;
    const auto mantissa = [&](double v) { return static_cast<std::uint8_t>(std::ldexp(v, 8 - exponent) + 0.5); };
    return {mantissa(r), mantissa(g), mantissa(b), static_cast<std::uint8_t>(exponent + 128)};
}
void Text(std::vector<std::byte>& out, std::string_view text) {
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
}
void Component(std::vector<std::byte>& out, const std::vector<Pixel>& line, std::size_t component) {
    const auto runAt = [&](std::size_t at) {
        std::size_t count = 1;
        while (count < 127 && at + count < line.size() && line[at + count][component] == line[at][component]) ++count;
        return count;
    };
    std::size_t literal = 0; // first byte not yet written
    const auto flush = [&](std::size_t end) {
        while (literal < end) {
            const std::size_t count = std::min<std::size_t>(128, end - literal);
            out.push_back(static_cast<std::byte>(count));
            for (std::size_t i = 0; i < count; ++i) out.push_back(std::byte{line[literal + i][component]});
            literal += count;
        }
    };
    for (std::size_t at = 0; at < line.size();) {
        const auto count = runAt(at);
        if (count >= minimumRun) {
            flush(at);
            out.push_back(static_cast<std::byte>(128 + count));
            out.push_back(std::byte{line[at][component]});
            literal = at + count;
        }
        at += count;
    }
    flush(line.size());
}
}

EncodeResult Encode(const arken::image::v1::Image& image, const EncodeOptions& options, const Limits& limits) noexcept {
    EncodeResult result;
    const auto fail = [&](Error error) {
        EncodeResult failed;
        failed.error = error;
        return failed;
    };
    try {
        const std::uint64_t pixels = std::uint64_t{image.width} * image.height;
        if (!pixels) return fail(Error::invalid_image);
        if (image.width > limits.maximumDimension || image.height > limits.maximumDimension) return fail(Error::dimension_limit);
        if (pixels > limits.maximumPixels) return fail(Error::pixel_limit);
        if (image.rgba8.size() != pixels * 4) return fail(Error::invalid_image);
        const auto linear = LinearTable();
        auto& out = result.bytes;
        // sRGB primaries and D65 white, stated because Radiance's own default white is x=y=1/3.
        Text(out, "#?RADIANCE\nPRIMARIES=0.64 0.33 0.3 0.6 0.15 0.06 0.3127 0.329\nFORMAT=32-bit_rle_rgbe\n\n-Y ");
        Text(out, std::to_string(image.height));
        Text(out, " +X ");
        Text(out, std::to_string(image.width));
        Text(out, "\n");
        const bool rle = image.width >= 8 && image.width <= 0x7fff;
        std::vector<Pixel> line(image.width);
        const std::uint8_t* source = image.rgba8.data();
        for (std::uint32_t y = 0; y < image.height; ++y) {
            for (auto& pixel : line) {
                std::array<std::uint8_t, 3> c{source[0], source[1], source[2]};
                const std::uint32_t alpha = source[3];
                source += 4;
                if (alpha != 255) {
                    if (!options.background) return fail(Error::alpha_requires_background);
                    for (std::size_t i = 0; i < 3; ++i)
                        c[i] = static_cast<std::uint8_t>((c[i] * alpha + (*options.background)[i] * (255 - alpha) + 127) / 255);
                    ++result.flattenedPixels;
                }
                pixel = Shared(linear[c[0]], linear[c[1]], linear[c[2]]);
            }
            if (rle) {
                for (const auto b : {2u, 2u, image.width >> 8, image.width & 0xff}) out.push_back(static_cast<std::byte>(b));
                for (std::size_t component = 0; component < 4; ++component) Component(out, line, component);
            } else {
                for (const auto& pixel : line)
                    for (const auto b : pixel) out.push_back(std::byte{b});
            }
            if (out.size() > limits.maximumOutputBytes) return fail(Error::output_limit);
        }
        return result;
    } catch (const std::bad_alloc&) { return fail(Error::allocation_failed); }
}
} // namespace arken::fmt::radiance
