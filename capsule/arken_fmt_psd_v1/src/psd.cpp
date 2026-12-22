#include "arken_fmt_psd_v1/psd.hpp"
#include "colour.hpp"
#include "container.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>

namespace arken::fmt::psd {
namespace {
using namespace detail;

// One PackBits row must fill `row` exactly; only no-op bytes (128) may follow.
bool UnpackRow(Bytes source, std::span<std::uint8_t> row) {
    std::size_t in = 0, out = 0;
    while (in < source.size()) {
        const unsigned control = U8(source, in++);
        if (control == 128) continue;
        const std::size_t count = control < 128 ? control + 1 : 257 - control;
        if (count > row.size() - out) return false;
        if (control < 128) {
            if (count > source.size() - in) return false;
            std::memcpy(row.data() + out, source.data() + in, count);
            in += count;
        } else {
            if (in == source.size()) return false;
            std::memset(row.data() + out, U8(source, in++), count);
        }
        out += count;
    }
    return out == row.size();
}

// Rows of the planar composite, on demand: raw rows are views, PackBits rows are expanded
// into one row buffer, so the only image-sized allocation is the result.
class Planes {
public:
    Error open(const Document& document, std::span<const std::uint32_t> used) {
        const auto data = document.composite;
        if (data.size() < 3) return data.size() == 1 ? Error::truncated : Error::no_composite;
        compression_ = Be16(data, 0);
        rowBytes_ = static_cast<std::size_t>((std::uint64_t(document.width) * document.depth + 7) / 8);
        height_ = document.height;
        const auto body = data.subspan(2);
        const std::uint64_t rows = std::uint64_t(document.channels) * height_;
        if (compression_ == 0) {
            const auto total = rows * rowBytes_;
            if (total > body.size()) return Error::truncated;
            body_ = body;
            trailing = body.size() - total;
            return Error::none;
        }
        if (compression_ == 2 || compression_ == 3) return Error::unsupported_compression;
        if (compression_ != 1) return Error::corrupt_data;
        entryBytes_ = document.version == 2 ? 4 : 2;
        if (rows * entryBytes_ > body.size()) return Error::truncated;
        table_ = body;
        body_ = body.subspan(static_cast<std::size_t>(rows * entryBytes_));
        // The shortest encoding of a row: runs of 128 bytes in two bytes each. Checking it here
        // bounds the result by the size of the source before anything is allocated.
        const std::uint64_t shortest = 2 * ((std::uint64_t(rowBytes_) + 127) / 128);
        std::uint64_t offset = 0;
        for (std::uint32_t channel = 0; channel < document.channels; ++channel) {
            offsets_[channel] = offset;
            const bool needed = std::find(used.begin(), used.end(), channel) != used.end();
            for (std::uint32_t y = 0; y < height_; ++y) {
                const auto length = rowLength(channel, y);
                if (needed && length < shortest) return Error::corrupt_data;
                offset += length;
            }
        }
        if (offset > body_.size()) return Error::truncated;
        trailing = body_.size() - offset;
        buffer_.resize(rowBytes_);
        return Error::none;
    }
    // Rows of one channel must be read in order. The view is valid until the next call.
    [[nodiscard]] bool row(std::uint32_t channel, std::uint32_t y, Bytes& out) {
        if (compression_ == 0) {
            out = body_.subspan(static_cast<std::size_t>((std::uint64_t(channel) * height_ + y) * rowBytes_), rowBytes_);
            return true;
        }
        const auto length = rowLength(channel, y);
        const auto packed = body_.subspan(static_cast<std::size_t>(offsets_[channel]), length);
        offsets_[channel] += length;
        if (!UnpackRow(packed, buffer_)) return false;
        out = std::as_bytes(std::span(buffer_));
        return true;
    }
    [[nodiscard]] std::uint32_t compression() const { return compression_; }
    std::uint64_t trailing = 0;

private:
    [[nodiscard]] std::uint32_t rowLength(std::uint32_t channel, std::uint32_t y) const {
        const auto at = static_cast<std::size_t>((std::uint64_t(channel) * height_ + y) * entryBytes_);
        return entryBytes_ == 4 ? Be32(table_, at) : Be16(table_, at);
    }
    Bytes table_, body_;
    std::uint32_t compression_ = 0, height_ = 0;
    std::size_t rowBytes_ = 0;
    unsigned entryBytes_ = 0;
    std::array<std::uint64_t, 56> offsets_{};
    std::vector<std::uint8_t> buffer_;
};

std::uint8_t Narrow(std::uint32_t wide) { return static_cast<std::uint8_t>((wide + 128u) / 257u); }

// Photoshop stores a transparent composite blended onto white: stored = colour*a + white*(1-a).
// `white` is the stored value of white in this channel.
template <class T> T Unmatte(T stored, std::uint32_t alpha, std::int64_t white, std::int64_t top) {
    const std::int64_t offset = (std::int64_t(stored) - white) * top;
    const std::int64_t half = alpha / 2;
    const std::int64_t shift = offset >= 0 ? (offset + half) / alpha : -((-offset + half) / alpha);
    return static_cast<T>(std::clamp<std::int64_t>(white + shift, 0, top));
}

class Renderer {
public:
    Renderer(const Document& document, const ProfileTransform& profile, Info& info)
        : document_(document), profile_(profile), info_(info), width_(document.width) {
        if (document.depth == 16) wide_.assign(width_ * 4, 65535);
        else if (document.depth == 32) real_.assign(width_ * 4, 1.0f);
        else samples_.assign(width_ * 4, 255);
        if (document.mode == Mode::lab) neutral_ = document.depth == 16 ? 32768 : 128;
        if (document.mode == Mode::indexed) preparePalette();
    }
    // `slot` 0..3 is a colour channel, 4 the alpha.
    void load(unsigned slot, Bytes row) {
        if (slot == 4) { loadAlpha(row); return; }
        const bool spread = document_.colourChannels == 1; // gray fills R, G and B
        for (std::size_t x = 0; x < width_; ++x) {
            const std::size_t at = x * 4 + slot;
            if (document_.depth == 16) {
                const auto value = static_cast<std::uint16_t>(Be16(row, x * 2));
                wide_[at] = value;
                if (spread) wide_[at + 1] = wide_[at + 2] = value;
            } else if (document_.depth == 32) {
                const auto value = real(row, x);
                real_[at] = value;
                if (spread) real_[at + 1] = real_[at + 2] = value;
            } else {
                const auto value = document_.depth == 1
                    ? static_cast<std::uint8_t>((U8(row, x / 8) >> (7 - x % 8)) & 1 ? 0 : 255) : U8(row, x);
                samples_[at] = value;
                if (spread) samples_[at + 1] = samples_[at + 2] = value;
            }
        }
    }
    [[nodiscard]] bool finish(std::uint8_t* rgba, bool matted) {
        if (matted) removeMatte();
        if (!convert(rgba)) return false;
        for (std::size_t x = 0; x < width_; ++x) rgba[x * 4 + 3] = alpha8(x);
        return true;
    }
    void useAlpha() {
        if (document_.depth == 32) realAlpha_.assign(width_, 1.0f);
        else alpha_.assign(width_, document_.depth == 16 ? 65535 : 255);
    }

private:
    float real(Bytes row, std::size_t x) {
        float value = std::bit_cast<float>(Be32(row, x * 4));
        if (!(value >= 0.0f && value <= 1.0f)) {
            ++info_.clippedSamples;
            // Keep finite values: a wide-gamut profile may bring them back into range.
            if (value != value) value = 0.0f;
            value = std::clamp(value, -65504.0f, 65504.0f);
        }
        return value;
    }
    void loadAlpha(Bytes row) {
        for (std::size_t x = 0; x < width_; ++x) {
            if (document_.depth == 32) realAlpha_[x] = std::clamp(real(row, x), 0.0f, 1.0f);
            else if (document_.depth == 16) alpha_[x] = static_cast<std::uint16_t>(Be16(row, x * 2));
            else if (document_.depth == 1) alpha_[x] = (U8(row, x / 8) >> (7 - x % 8)) & 1 ? 0 : 255;
            else alpha_[x] = U8(row, x);
        }
    }
    void removeMatte() {
        // Indexed pixels are palette numbers and bitmap pixels have no partial cover.
        if (document_.mode == Mode::indexed || document_.mode == Mode::bitmap) return;
        const unsigned count = document_.mode == Mode::cmyk ? 4 : 3;
        for (std::size_t x = 0; x < width_; ++x) {
            if (document_.depth == 32) {
                const float a = realAlpha_[x];
                if (!(a > 0.0f && a < 1.0f)) continue;
                for (unsigned c = 0; c < count; ++c)
                    real_[x * 4 + c] = std::clamp((real_[x * 4 + c] - (1.0f - a)) / a, -65504.0f, 65504.0f);
            } else {
                const std::uint32_t top = document_.depth == 16 ? 65535 : 255, a = alpha_[x];
                if (a == 0 || a == top) continue;
                for (unsigned c = 0; c < count; ++c) {
                    const std::int64_t white = neutral_ && c ? neutral_ : top;
                    if (document_.depth == 16) wide_[x * 4 + c] = Unmatte(wide_[x * 4 + c], a, white, top);
                    else samples_[x * 4 + c] = Unmatte(samples_[x * 4 + c], a, white, top);
                }
            }
            ++info_.unmattedPixels;
        }
    }
    void preparePalette() {
        for (std::size_t i = 0; i < 256; ++i) {
            for (std::size_t c = 0; c < 3; ++c) palette_[i * 4 + c] = U8(document_.palette, c * 256 + i);
            palette_[i * 4 + 3] = 255;
        }
        if (!profile_.usable()) return;
        auto converted = palette_;
        if (profile_.apply(palette_.data(), 8, converted.data(), 256)) palette_ = converted;
    }
    [[nodiscard]] bool convert(std::uint8_t* rgba) const {
        if (document_.mode == Mode::indexed) {
            for (std::size_t x = 0; x < width_; ++x) std::memcpy(rgba + x * 4, palette_.data() + samples_[x * 4] * 4u, 3);
            return true;
        }
        if (profile_.usable()) {
            const void* source = document_.depth == 32 ? static_cast<const void*>(real_.data())
                : document_.depth == 16 ? static_cast<const void*>(wide_.data()) : samples_.data();
            if (!profile_.apply(source, document_.depth, rgba, width_)) return false;
            // The white point matrices are rounded, so gray can come out one step off neutral.
            if (document_.mode == Mode::gray)
                for (std::size_t x = 0; x < width_; ++x) rgba[x * 4] = rgba[x * 4 + 2] = rgba[x * 4 + 1];
            return true;
        }
        for (std::size_t x = 0; x < width_; ++x) {
            const std::size_t at = x * 4;
            if (document_.mode == Mode::lab) {
                // 8-bit: a* and b* are offset by 128; 16-bit by 32768 in steps of 1/256.
                const double l = document_.depth == 16 ? wide_[at] * 100.0 / 65535 : samples_[at] * 100.0 / 255;
                const auto chroma = [&](std::size_t c) {
                    return document_.depth == 16 ? wide_[at + c] / 256.0 - 128 : samples_[at + c] - 128.0;
                };
                LabToSrgb(l, chroma(1), chroma(2), rgba + at);
            } else if (document_.mode == Mode::cmyk) {
                // Stored inverted (0 = full ink), so the simple inversion is a product.
                for (std::size_t c = 0; c < 3; ++c)
                    rgba[at + c] = document_.depth == 16
                        ? static_cast<std::uint8_t>((std::uint64_t(wide_[at + c]) * wide_[at + 3] * 255 + 65535ull * 65535 / 2) / (65535ull * 65535))
                        : static_cast<std::uint8_t>((std::uint32_t(samples_[at + c]) * samples_[at + 3] + 127) / 255);
            } else {
                for (std::size_t c = 0; c < 3; ++c)
                    rgba[at + c] = document_.depth == 32 ? EncodeSrgb(real_[at + c])
                        : document_.depth == 16 ? Narrow(wide_[at + c]) : samples_[at + c];
            }
        }
        return true;
    }
    [[nodiscard]] std::uint8_t alpha8(std::size_t x) const {
        if (info_.alpha == AlphaSource::paletteIndex) return samples_[x * 4] == *document_.transparentIndex ? 0 : 255;
        if (!realAlpha_.empty()) return static_cast<std::uint8_t>(realAlpha_[x] * 255.0f + 0.5f);
        if (alpha_.empty()) return 255;
        return document_.depth == 16 ? Narrow(alpha_[x]) : static_cast<std::uint8_t>(alpha_[x]);
    }

    const Document& document_;
    const ProfileTransform& profile_;
    Info& info_;
    std::size_t width_;
    std::uint32_t neutral_ = 0;
    std::vector<std::uint8_t> samples_;
    std::vector<std::uint16_t> wide_, alpha_;
    std::vector<float> real_, realAlpha_;
    std::array<std::uint8_t, 1024> palette_{};
};

DecodeResult Run(Bytes source, AlphaPolicy policy, const Limits& limits) {
    DecodeResult result;
    const auto fail = [&](Error error) {
        result.error = error;
        result.image = {};
        return result;
    };
    Document document;
    if (const auto error = ReadDocument(source, limits, document); error != Error::none) return fail(error);
    auto& info = result.info;
    info.version = document.version;
    info.channels = document.channels;
    info.bitsPerChannel = document.depth;
    info.mode = document.mode;
    info.layers = document.layers;
    info.layerCountKnown = document.layerCountKnown;
    info.compositeDeclared = document.compositeDeclared;
    info.metadataBlocks = document.metadataBlocks;
    info.paths = document.paths;
    info.pixelAspectIgnored = !document.squarePixels;

    const auto colours = document.colourChannels, extra = document.channels - colours;
    const auto isSpot = [&](std::uint32_t index) { return index < document.spot.size() && document.spot[index]; };
    if (extra && policy != AlphaPolicy::ignore) {
        if (document.mergedTransparency) info.alpha = AlphaSource::mergedTransparency;
        else if (policy == AlphaPolicy::first && !isSpot(0)) info.alpha = AlphaSource::extraChannel;
    }
    const bool alphaChannel = info.alpha != AlphaSource::none;
    info.droppedChannels = extra - (alphaChannel ? 1 : 0);
    // The display records describe saved channels only, not the merged transparency.
    const std::uint32_t described = document.mergedTransparency ? extra - (extra ? 1 : 0) : extra;
    for (std::uint32_t i = 0; i < described; ++i) info.spotChannels += isSpot(i) ? 1 : 0;
    if (document.mode == Mode::indexed && document.transparentIndex && *document.transparentIndex < 256) {
        if (alphaChannel || policy == AlphaPolicy::ignore) info.transparentIndexIgnored = true;
        else info.alpha = AlphaSource::paletteIndex;
    }

    std::vector<std::uint32_t> used;
    for (std::uint32_t c = 0; c < colours + (alphaChannel ? 1 : 0); ++c) used.push_back(c);
    Planes planes;
    if (const auto error = planes.open(document, used); error != Error::none) return fail(error);
    info.compression = planes.compression();
    info.trailingBytes = planes.trailing;

    ProfileTransform profile;
    if (!document.profile.empty()) {
        const bool linear = document.depth == 32;
        const bool relevant = document.mode == Mode::rgb || document.mode == Mode::indexed || document.mode == Mode::cmyk
            || (document.mode == Mode::gray && !linear);
        info.profile = !relevant ? ProfileUse::notApplicable
            : profile.open(document.profile, document.mode, linear) ? ProfileUse::applied : ProfileUse::unusable;
    }

    auto& image = result.image;
    image.width = document.width;
    image.height = document.height;
    image.sourceBitsPerChannel = static_cast<std::uint8_t>(document.depth);
    const std::size_t stride = std::size_t(document.width) * 4;
    image.rgba8.resize(stride * document.height);
    Renderer renderer(document, profile, info);
    if (alphaChannel) renderer.useAlpha();
    // A document saved without a composite holds one flat colour here (white).
    bool flat = true;
    std::array<std::array<std::uint8_t, 4>, 4> first{};
    const std::size_t sampleBytes = document.depth / 8; // 0 for bitmap, which has no layers
    for (std::uint32_t y = 0; y < document.height; ++y) {
        for (std::uint32_t c = 0; c < used.size(); ++c) {
            Bytes row;
            if (!planes.row(c, y, row)) return fail(Error::corrupt_data);
            if (flat && c < colours && sampleBytes) {
                if (!y) std::memcpy(first[c].data(), row.data(), sampleBytes);
                flat = !std::memcmp(first[c].data(), row.data(), sampleBytes)
                    && !std::memcmp(row.data(), row.data() + sampleBytes, row.size() - sampleBytes);
            }
            renderer.load(c < colours ? c : 4, row);
        }
        if (!renderer.finish(image.rgba8.data() + y * stride, info.alpha == AlphaSource::mergedTransparency))
            return fail(Error::corrupt_data);
    }
    if (flat && sampleBytes && document.layers && !document.compositeDeclared) return fail(Error::no_composite);
    return result;
}
}

DecodeResult Decode(std::span<const std::byte> source, AlphaPolicy policy, const Limits& limits) noexcept {
    try {
        return Run(source, policy, limits);
    } catch (...) { // allocation failure is the only exception raised here
        DecodeResult result;
        result.error = Error::allocation_failed;
        return result;
    }
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::wrong_magic: return "wrong_magic";
        case Error::unsupported_version: return "unsupported_version";
        case Error::invalid_header: return "invalid_header";
        case Error::unsupported_mode: return "unsupported_mode";
        case Error::unsupported_depth: return "unsupported_depth";
        case Error::dimension_limit: return "dimension_limit";
        case Error::pixel_limit: return "pixel_limit";
        case Error::invalid_palette: return "invalid_palette";
        case Error::invalid_resources: return "invalid_resources";
        case Error::unsupported_compression: return "unsupported_compression";
        case Error::corrupt_data: return "corrupt_data";
        case Error::no_composite: return "no_composite";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "Photoshop composite converted.";
        case Error::source_limit: return "The Photoshop file is larger than this conversion admits.";
        case Error::truncated: return "The Photoshop file is truncated.";
        case Error::wrong_magic: return "The file is not a Photoshop document.";
        case Error::unsupported_version: return "Only Photoshop document versions 1 (PSD) and 2 (PSB) are supported.";
        case Error::invalid_header: return "The Photoshop header is inconsistent.";
        case Error::unsupported_mode: return "Multichannel and unknown Photoshop colour modes have no RGB composite; only bitmap, grayscale, indexed, RGB, CMYK, duotone and Lab documents are supported.";
        case Error::unsupported_depth: return "Photoshop does not define this bit depth for the document's colour mode.";
        case Error::dimension_limit: return "The Photoshop document is wider or taller than this conversion admits.";
        case Error::pixel_limit: return "The Photoshop document has more pixels than this conversion admits.";
        case Error::invalid_palette: return "The indexed Photoshop document has no complete colour table.";
        case Error::invalid_resources: return "The Photoshop image resource section is damaged.";
        case Error::unsupported_compression: return "Only raw and RLE composite image data are supported, not ZIP.";
        case Error::corrupt_data: return "The Photoshop composite image data is damaged.";
        case Error::no_composite: return "This Photoshop document was saved without a composite image; save it again with Maximize Compatibility on, or flatten it.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "Photoshop conversion failed.";
}
std::string_view ModeName(Mode mode) noexcept {
    switch (mode) {
        case Mode::bitmap: return "bitmap";
        case Mode::gray: return "grayscale";
        case Mode::indexed: return "indexed";
        case Mode::rgb: return "rgb";
        case Mode::cmyk: return "cmyk";
        case Mode::multichannel: return "multichannel";
        case Mode::duotone: return "duotone";
        case Mode::lab: return "lab";
    }
    return "unknown";
}
} // namespace arken::fmt::psd
