#include "arken_fmt_gifw_v1/gifw.hpp"
#include "quantise.hpp"
#include <algorithm>
#include <array>
#include <new>

namespace arken::fmt::gifw {
namespace {
using detail::Rgb;
using Rgba = const std::uint8_t*;
Rgb At(Rgba pixel) noexcept { return {pixel[0], pixel[1], pixel[2]}; }

// Output bytes with a hard ceiling: once the ceiling is hit nothing more is stored.
class Writer {
public:
    explicit Writer(std::uint64_t maximum) : maximum_(maximum) {}
    void Byte(std::uint32_t value) {
        if (bytes_.size() >= maximum_) { full_ = true; return; }
        bytes_.push_back(static_cast<std::byte>(value & 0xffu));
    }
    void Little16(std::uint32_t value) { Byte(value); Byte(value >> 8); }
    [[nodiscard]] bool Full() const noexcept { return full_; }
    [[nodiscard]] std::vector<std::byte> Take() noexcept { return std::move(bytes_); }

private:
    std::vector<std::byte> bytes_;
    std::uint64_t maximum_;
    bool full_ = false;
};
// Least-significant-bit-first codes packed into sub-blocks of at most 255 bytes.
class CodeStream {
public:
    explicit CodeStream(Writer& out) : out_(out) {}
    void Put(std::uint32_t code, std::uint32_t width) {
        bits_ |= code << held_;
        held_ += width;
        while (held_ >= 8) { Store(bits_ & 0xffu); bits_ >>= 8; held_ -= 8; }
    }
    void Finish() {
        if (held_) Store(bits_ & 0xffu);
        Flush();
        out_.Byte(0);
    }

private:
    void Store(std::uint32_t value) {
        block_[used_++] = static_cast<std::uint8_t>(value);
        if (used_ == block_.size()) Flush();
    }
    void Flush() {
        if (!used_) return;
        out_.Byte(static_cast<std::uint32_t>(used_));
        for (std::size_t i = 0; i < used_; ++i) out_.Byte(block_[i]);
        used_ = 0;
    }
    Writer& out_;
    std::array<std::uint8_t, 255> block_{};
    std::size_t used_ = 0;
    std::uint32_t bits_ = 0, held_ = 0;
};
// (prefix code, next index) -> code. Emptied by moving to a new generation. At most 4096
// entries live in 16384 slots, so a probe always ends.
class Dictionary {
public:
    Dictionary() : slots_(size) {}
    void Clear() noexcept { ++generation_; }
    // The code stored for the pair, or 0xffffffff after storing `code` for it.
    std::uint32_t FindOrAdd(std::uint32_t prefix, std::uint32_t index, std::uint32_t code) noexcept {
        const std::uint32_t key = (prefix << 8) | index;
        std::uint32_t at = (key * 2654435761u) >> 18;
        for (; slots_[at].generation == generation_; at = (at + 1) & (size - 1))
            if (slots_[at].key == key) return slots_[at].code;
        slots_[at] = {generation_, key, code};
        return 0xffffffffu;
    }

private:
    static constexpr std::uint32_t size = 1u << 14;
    struct Slot { std::uint64_t generation = 0; std::uint32_t key = 0, code = 0; };
    std::vector<Slot> slots_;
    std::uint64_t generation_ = 1;
};
// The table is cleared as soon as its last code (4095) is assigned, so no output relies on a
// decoder's behaviour with a full table.
void Compress(Writer& out, const std::vector<std::uint8_t>& indices, std::uint32_t minimumCodeSize) {
    out.Byte(minimumCodeSize);
    CodeStream stream(out);
    Dictionary dictionary;
    const std::uint32_t clear = 1u << minimumCodeSize, end = clear + 1;
    std::uint32_t next = end + 1, width = minimumCodeSize + 1;
    stream.Put(clear, width);
    std::uint32_t prefix = indices.front();
    for (std::size_t i = 1; i < indices.size(); ++i) {
        const std::uint32_t found = dictionary.FindOrAdd(prefix, indices[i], next);
        if (found != 0xffffffffu) { prefix = found; continue; }
        stream.Put(prefix, width);
        if (out.Full()) return;
        prefix = indices[i];
        // The decoder is one entry behind: it widens when this code becomes its next free one.
        if (next == (1u << width)) ++width;
        if (++next == 4096) {
            stream.Put(clear, width);
            dictionary.Clear();
            next = end + 1; width = minimumCodeSize + 1;
        }
    }
    stream.Put(prefix, width);
    if (next == (1u << width)) ++width;
    stream.Put(end, width);
    stream.Finish();
}

std::vector<detail::Point> Points(const std::vector<std::uint8_t>& rgba, std::uint32_t threshold, const detail::ColourSet& colours) {
    std::vector<detail::Point> points;
    if (colours.Size() <= detail::maximumPoints) {
        const auto members = colours.Members();
        points.resize(members.size());
        for (std::size_t i = 0; i < members.size(); ++i) points[i].colour = members[i];
        for (std::size_t i = 0; i < rgba.size(); i += 4)
            if (rgba[i + 3] >= threshold) ++points[colours.Rank(detail::Pack(At(&rgba[i])))].count;
        return points;
    }
    // Too many distinct colours to weigh one by one: one point per 4x4x4 cell, at its mean.
    struct Cell { std::uint64_t r = 0, g = 0, b = 0; std::uint32_t count = 0; };
    std::vector<Cell> cells(detail::maximumPoints);
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        if (rgba[i + 3] < threshold) continue;
        const auto c = At(&rgba[i]);
        auto& cell = cells[(std::size_t(c.r >> 2) << 12) | (std::size_t(c.g >> 2) << 6) | (c.b >> 2)];
        cell.r += c.r; cell.g += c.g; cell.b += c.b; ++cell.count;
    }
    for (const auto& cell : cells) {
        if (!cell.count) continue;
        const std::uint64_t half = cell.count / 2;
        points.push_back({{static_cast<std::uint8_t>((cell.r + half) / cell.count), static_cast<std::uint8_t>((cell.g + half) / cell.count),
            static_cast<std::uint8_t>((cell.b + half) / cell.count)}, cell.count});
    }
    return points;
}
// Serpentine Floyd-Steinberg in integer sixteenths. Transparent pixels neither receive nor
// spread error. Output indices are offset by `base`.
void Dither(const std::vector<std::uint8_t>& rgba, std::uint32_t width, std::uint32_t height, std::uint32_t threshold,
            const std::vector<Rgb>& palette, std::uint32_t base, std::vector<std::uint8_t>& indices) {
    using Error = std::array<std::int32_t, 3>;
    detail::Matcher matcher(palette);
    std::vector<Error> row(std::size_t(width) + 2), below(std::size_t(width) + 2); // one guard cell each side
    for (std::uint32_t y = 0; y < height; ++y) {
        const bool reverse = y & 1u;
        for (std::uint32_t step = 0; step < width; ++step) {
            const std::size_t x = reverse ? width - 1 - step : step;
            const std::size_t at = std::size_t(y) * width + x;
            if (rgba[at * 4 + 3] < threshold) continue;
            std::array<std::int32_t, 3> wanted{};
            for (std::size_t c = 0; c < 3; ++c) // arithmetic shift: rounds to nearest
                wanted[c] = std::clamp(rgba[at * 4 + c] + ((row[x + 1][c] + 8) >> 4), 0, 255);
            const auto chosen = matcher.Nearest({static_cast<std::uint8_t>(wanted[0]), static_cast<std::uint8_t>(wanted[1]),
                static_cast<std::uint8_t>(wanted[2])});
            indices[at] = static_cast<std::uint8_t>(chosen + base);
            const std::array<std::int32_t, 3> got{palette[chosen].r, palette[chosen].g, palette[chosen].b};
            const std::size_t ahead = reverse ? x : x + 2, behind = reverse ? x + 2 : x;
            for (std::size_t c = 0; c < 3; ++c) {
                const std::int32_t error = wanted[c] - got[c];
                row[ahead][c] += error * 7;
                below[behind][c] += error * 3;
                below[x + 1][c] += error * 5;
                below[ahead][c] += error;
            }
        }
        row.swap(below);
        std::fill(below.begin(), below.end(), Error{});
    }
}
}

EncodeResult Encode(const arken::image::v1::Image& image, const Options& options, const Limits& limits) noexcept {
    EncodeResult result;
    const auto fail = [](Error error) { EncodeResult failed; failed.error = error; return failed; };
    try {
        if (options.colors < 2 || options.colors > 256 || options.alphaThreshold > 255) return fail(Error::invalid_options);
        if (image.rgba8.empty() && !image.embeddedJpeg.empty()) return fail(Error::unsupported_content);
        if (!image.width || !image.height) return fail(Error::invalid_image);
        if (image.width > 65535 || image.height > 65535) return fail(Error::dimension_limit);
        const std::uint64_t pixels = std::uint64_t(image.width) * image.height;
        if (pixels > limits.maximumPixels) return fail(Error::pixel_limit);
        if (image.rgba8.size() != pixels * 4) return fail(Error::invalid_image);
        const auto& rgba = image.rgba8;
        const std::uint32_t threshold = options.alphaThreshold;

        detail::ColourSet colours;
        for (std::size_t i = 0; i < rgba.size(); i += 4) {
            const std::uint32_t alpha = rgba[i + 3], colour = detail::Pack(At(&rgba[i]));
            if (alpha >= threshold) {
                colours.Add(colour);
                if (alpha != 255) ++result.alphaThresholded;
            } else {
                ++result.transparentPixels;
                if (alpha) ++result.alphaThresholded;
                if (colour) ++result.transparentRgbDropped;
            }
        }
        colours.Seal();
        result.colorsBefore = colours.Size();
        result.transparent = result.transparentPixels != 0;
        // Index 0 is the transparent index when there is one; it is also the background index,
        // which some decoders use to fill the canvas.
        const std::uint32_t base = result.transparent ? 1 : 0;
        std::vector<Rgb> palette;
        std::vector<std::uint8_t> indices(static_cast<std::size_t>(pixels));
        if (colours.Size() + base <= options.colors) {
            palette = colours.Members();
            for (std::size_t i = 0; i < indices.size(); ++i)
                if (rgba[i * 4 + 3] >= threshold)
                    indices[i] = static_cast<std::uint8_t>(colours.Rank(detail::Pack(At(&rgba[i * 4]))) + base);
        } else {
            result.quantized = true;
            result.dithered = options.dither;
            {
                auto points = Points(rgba, threshold, colours);
                palette = detail::MedianCut(points, options.colors - base);
            }
            if (options.dither) Dither(rgba, image.width, image.height, threshold, palette, base, indices);
            else {
                detail::Matcher matcher(palette);
                for (std::size_t i = 0; i < indices.size(); ++i)
                    if (rgba[i * 4 + 3] >= threshold)
                        indices[i] = static_cast<std::uint8_t>(matcher.Nearest(At(&rgba[i * 4])) + base);
            }
            // Entries no pixel ended up using are removed.
            std::array<bool, 256> used{};
            for (const auto index : indices) used[index] = true;
            std::array<std::uint8_t, 256> moved{};
            std::vector<Rgb> kept;
            for (std::size_t i = 0; i < palette.size(); ++i) {
                if (!used[i + base]) continue;
                moved[i + base] = static_cast<std::uint8_t>(kept.size() + base);
                kept.push_back(palette[i]);
            }
            if (kept.size() != palette.size()) {
                for (auto& index : indices) index = moved[index];
                palette = std::move(kept);
            }
        }
        result.colorsAfter = static_cast<std::uint32_t>(palette.size());
        if (base) palette.insert(palette.begin(), Rgb{});

        std::uint32_t depth = 1; // the colour table holds 2^depth entries
        while ((std::size_t(1) << depth) < palette.size()) ++depth;
        Writer out(limits.maximumOutputBytes);
        for (const char c : {'G', 'I', 'F', '8', '9', 'a'}) out.Byte(static_cast<std::uint8_t>(c));
        out.Little16(image.width); out.Little16(image.height);
        out.Byte(0xf0u | (depth - 1)); // global colour table, 8 bits per primary
        out.Byte(0); out.Byte(0);      // background index, no pixel aspect ratio
        palette.resize(std::size_t(1) << depth);
        for (const auto& c : palette) { out.Byte(c.r); out.Byte(c.g); out.Byte(c.b); }
        if (result.transparent)
            for (const std::uint32_t value : {0x21u, 0xf9u, 4u, 1u, 0u, 0u, 0u, 0u}) out.Byte(value); // transparent index 0
        out.Byte(0x2c);
        out.Little16(0); out.Little16(0); out.Little16(image.width); out.Little16(image.height);
        out.Byte(0); // no local table, not interlaced
        Compress(out, indices, std::max(depth, 2u));
        out.Byte(0x3b);
        if (out.Full()) return fail(Error::output_limit);
        result.bytes = out.Take();
        return result;
    } catch (const std::bad_alloc&) {
        return fail(Error::allocation_failed);
    } catch (...) {
        return fail(Error::invalid_image);
    }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::invalid_image: return "invalid_image";
        case Error::unsupported_content: return "unsupported_content";
        case Error::dimension_limit: return "dimension_limit";
        case Error::pixel_limit: return "pixel_limit";
        case Error::output_limit: return "output_limit";
        case Error::invalid_options: return "invalid_options";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "GIF image written.";
        case Error::invalid_image: return "The image pixels are inconsistent with the declared width and height.";
        case Error::unsupported_content: return "The image holds an undecoded JPEG payload instead of pixels.";
        case Error::dimension_limit: return "GIF images are at most 65535 pixels wide and high.";
        case Error::pixel_limit: return "The image has more pixels than this conversion admits.";
        case Error::output_limit: return "The GIF output is larger than this conversion admits.";
        case Error::invalid_options: return "GIF options are out of range: colors is 2 to 256 and alpha_threshold is 0 to 255.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "GIF conversion failed.";
}
} // namespace arken::fmt::gifw
