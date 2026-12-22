#include "arken_fmt_pnm_v1/pnm.hpp"
#include <array>
#include <bit>
#include <cmath>

namespace arken::fmt::pnm {
namespace {
struct Content {
    bool opaque = true;       // every alpha is 255
    bool sharpAlpha = true;   // every alpha is 0 or 255
    bool gray = true, bilevel = true;
};
Content Inspect(const std::vector<std::uint8_t>& rgba) {
    Content content;
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        const auto r = rgba[i], g = rgba[i + 1], b = rgba[i + 2], a = rgba[i + 3];
        content.opaque = content.opaque && a == 255;
        content.sharpAlpha = content.sharpAlpha && (a == 0 || a == 255);
        content.gray = content.gray && r == g && g == b;
        content.bilevel = content.bilevel && (r == 0 || r == 255);
    }
    content.bilevel = content.bilevel && content.gray;
    return content;
}
void Append(std::vector<std::byte>& out, std::string_view text) {
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
}
// Plain raster: numbers separated by one space, no line longer than 70 characters, a new line per row.
class PlainWriter {
public:
    explicit PlainWriter(std::vector<std::byte>& out) : out_(out) {}
    void put(std::uint32_t value, bool separate) {
        std::array<char, 3> digits{};
        std::size_t count = 0;
        do {
            digits[count++] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value);
        const std::size_t space = column_ && separate ? 1 : 0;
        if (column_ + space + count > 70) row();
        else if (space) push(' ');
        while (count) push(digits[--count]);
    }
    void row() {
        out_.push_back(std::byte{'\n'});
        column_ = 0;
    }

private:
    void push(char c) {
        out_.push_back(static_cast<std::byte>(c));
        ++column_;
    }
    std::vector<std::byte>& out_;
    std::size_t column_ = 0;
};
} // namespace

EncodeResult Encode(const arken::image::v1::Image& image, Format format, const EncodeOptions& options, const Limits& limits) noexcept {
    EncodeResult result;
    const auto fail = [&](Error error) {
        result = {};
        result.error = error;
        return std::move(result);
    };
    try {
        if (image.width == 0 || image.height == 0) return fail(Error::invalid_image);
        if (image.width > limits.maximumDimension || image.height > limits.maximumDimension) return fail(Error::dimension_limit);
        const std::uint64_t pixels = std::uint64_t(image.width) * image.height;
        if (pixels > limits.maximumPixels) return fail(Error::pixel_limit);
        if (image.rgba8.size() != pixels * 4) return fail(Error::invalid_image);
        if (options.ascii && (format == Format::pam || format == Format::pfm)) return fail(Error::ascii_unavailable);

        const auto content = Inspect(image.rgba8);
        if (format != Format::pam && !content.opaque) return fail(Error::alpha_unsupported);
        if (format == Format::pbm && !content.bilevel) return fail(Error::not_bilevel);
        if (format == Format::pgm && !content.gray) return fail(Error::not_grayscale);
        if (format == Format::pnm) format = content.bilevel ? Format::pbm : content.gray ? Format::pgm : Format::ppm;

        const auto& rgba = image.rgba8;
        const std::size_t width = image.width, height = image.height;
        const std::string extent = std::to_string(width) + " " + std::to_string(height) + "\n";
        auto& out = result.bytes;
        std::uint64_t raster = 0;
        std::string header;
        std::uint32_t depth = 1;
        const bool color = format == Format::ppm || ((format == Format::pam || format == Format::pfm) && !content.gray);
        const bool bits = format == Format::pam && content.bilevel && content.sharpAlpha;
        switch (format) {
            case Format::pbm:
                result.magic = options.ascii ? "P1" : "P4";
                header = result.magic + "\n" + extent;
                raster = options.ascii ? (width + (width + 69) / 70) * std::uint64_t(height) : std::uint64_t((width + 7) / 8) * height;
                break;
            case Format::pgm:
            case Format::ppm:
                depth = color ? 3 : 1;
                result.magic = color ? (options.ascii ? "P3" : "P6") : (options.ascii ? "P2" : "P5");
                header = result.magic + "\n" + extent + "255\n";
                raster = pixels * depth * (options.ascii ? 4 : 1); // at most three digits and one separator
                break;
            case Format::pam:
                depth = (color ? 3u : 1u) + (content.opaque ? 0u : 1u);
                result.magic = "P7";
                result.tupleType = std::string(bits ? "BLACKANDWHITE" : color ? "RGB" : "GRAYSCALE") + (content.opaque ? "" : "_ALPHA");
                header = "P7\nWIDTH " + std::to_string(width) + "\nHEIGHT " + std::to_string(height) + "\nDEPTH " + std::to_string(depth)
                    + "\nMAXVAL " + (bits ? "1" : "255") + "\nTUPLTYPE " + result.tupleType + "\nENDHDR\n";
                raster = pixels * depth;
                break;
            case Format::pfm:
                depth = color ? 3 : 1;
                result.magic = color ? "PF" : "Pf";
                header = result.magic + "\n" + extent + "-1.0\n";
                raster = pixels * depth * 4;
                break;
            case Format::pnm: break; // resolved above
        }
        // For plain output `raster` is an upper bound, so the exact size is checked below instead.
        const bool plain = options.ascii;
        const std::uint64_t least = plain && depth * pixels > 0 && format != Format::pbm ? pixels * depth * 2 : raster;
        if (header.size() + least > limits.maximumOutputBytes) return fail(Error::output_limit);
        out.reserve(static_cast<std::size_t>(std::min(header.size() + raster, limits.maximumOutputBytes)));
        Append(out, header);

        if (plain) {
            PlainWriter writer(out);
            for (std::size_t y = 0; y < height; ++y) {
                for (std::size_t x = 0; x < width; ++x) {
                    const auto* p = rgba.data() + (y * width + x) * 4;
                    if (format == Format::pbm) writer.put(p[0] ? 0 : 1, false);
                    else for (std::uint32_t c = 0; c < depth; ++c) writer.put(p[c], true);
                }
                writer.row();
                if (out.size() > limits.maximumOutputBytes) return fail(Error::output_limit);
            }
        } else if (format == Format::pbm) {
            for (std::size_t y = 0; y < height; ++y)
                for (std::size_t x = 0; x < width; x += 8) {
                    unsigned byte = 0;
                    for (std::size_t i = 0; i < 8; ++i)
                        byte = byte << 1 | (x + i < width && rgba[(y * width + x + i) * 4] == 0 ? 1u : 0u);
                    out.push_back(static_cast<std::byte>(byte));
                }
        } else if (format == Format::pfm) {
            std::array<std::uint32_t, 256> samples{};
            for (std::size_t k = 0; k < samples.size(); ++k) {
                const double v = static_cast<double>(k) / 255;
                const double value = options.transfer == Transfer::linear ? v : v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
                samples[k] = std::bit_cast<std::uint32_t>(static_cast<float>(value));
            }
            for (std::size_t y = height; y-- > 0;)
                for (std::size_t x = 0; x < width; ++x)
                    for (std::uint32_t c = 0; c < depth; ++c) {
                        const auto sample = samples[rgba[(y * width + x) * 4 + c]];
                        for (int shift = 0; shift < 32; shift += 8) out.push_back(static_cast<std::byte>(sample >> shift & 0xff));
                    }
        } else {
            const std::uint32_t colors = color ? 3 : 1;
            for (std::size_t i = 0; i < rgba.size(); i += 4) {
                for (std::uint32_t c = 0; c < colors; ++c) out.push_back(static_cast<std::byte>(bits ? rgba[i + c] & 1 : rgba[i + c]));
                if (depth > colors) out.push_back(static_cast<std::byte>(bits ? rgba[i + 3] & 1 : rgba[i + 3]));
            }
        }
        return result;
    } catch (...) { // only allocation can throw
        return fail(Error::output_limit);
    }
}
} // namespace arken::fmt::pnm
