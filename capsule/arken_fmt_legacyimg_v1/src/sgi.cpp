#include "codec.hpp"
#include <algorithm>

namespace arken::fmt::legacyimg::detail {
namespace {
constexpr std::size_t headerBytes = 512;
}
bool SniffSgi(Bytes b) {
    return b.size() >= 12 && b[0] == std::byte{0x01} && b[1] == std::byte{0xda} && b[2] <= std::byte{1}
        && (b[3] == std::byte{1} || b[3] == std::byte{2}) && b[4] == std::byte{0} && b[5] >= std::byte{1} && b[5] <= std::byte{3};
}

void ReadSgi(Reading& r) {
    const auto size = r.source.size();
    if (size < 2 || r.be16(0) != 0x01da) Throw(Error::wrong_magic, "The file is not an SGI image.");
    if (size < headerBytes) Throw(Error::truncated, "The SGI header is truncated.");
    const std::uint32_t storage = r.at(2), width = r.be16(6), dimension = r.be16(4), colormap = r.be32(104);
    const std::size_t bytes = r.at(3);
    if (storage > 1) Throw(Error::invalid_header, "The SGI storage type is neither verbatim nor RLE.");
    if (bytes != 1 && bytes != 2) Throw(Error::invalid_header, "The SGI sample size is neither one nor two bytes.");
    if (dimension < 1 || dimension > 3) Throw(Error::invalid_header, "The SGI dimension count is not 1, 2 or 3.");
    if (colormap != 0) Throw(Error::unsupported_variant, "SGI dithered, screen-index and colour-map files (colormap 1, 2, 3) are not supported.");
    const std::uint32_t height = dimension == 1 ? 1 : r.be16(8), channels = dimension == 3 ? r.be16(10) : 1;
    if (channels == 0) Throw(Error::invalid_header, "The SGI channel count is zero.");
    if (channels > 4) Throw(Error::unsupported_variant, "SGI images with more than four channels are not supported.");
    r.admit(width, height);
    const std::uint64_t rows = std::uint64_t(height) * channels, rowBytes = std::uint64_t(width) * bytes;
    const std::uint64_t needed = headerBytes + (storage ? rows * 8 : rows * rowBytes);
    if (size < needed) Throw(Error::truncated, storage ? "The SGI row tables are truncated." : "The SGI pixel data is truncated.");
    r.allocate();
    auto& rgba = r.image.rgba8;
    for (std::size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
    std::uint64_t rounded = 0, used = needed;
    for (std::uint32_t channel = 0; channel < channels; ++channel) {
        const bool alpha = channel == channels - 1 && channels % 2 == 0;
        const std::size_t target = alpha ? 3 : channel;
        for (std::uint32_t row = 0; row < height; ++row) {
            auto* pixel = rgba.data() + std::size_t(height - 1 - row) * width * 4;
            const auto put = [&](std::size_t x, std::uint32_t sample) {
                std::uint8_t value = static_cast<std::uint8_t>(sample);
                if (bytes == 2) {
                    value = ScaleTo8(sample, 65535);
                    rounded += value * 257u != sample;
                }
                auto* p = pixel + x * 4;
                p[target] = value;
                if (channels <= 2 && !alpha) p[1] = p[2] = value;
            };
            const auto sample = [&](std::size_t at) -> std::uint32_t { return bytes == 1 ? r.at(at) : r.be16(at); };
            const std::size_t index = std::size_t(channel) * height + row;
            if (!storage) {
                const std::size_t at = headerBytes + index * static_cast<std::size_t>(rowBytes);
                for (std::size_t x = 0; x < width; ++x) put(x, sample(at + x * bytes));
                continue;
            }
            const std::uint64_t offset = r.be32(headerBytes + index * 4), length = r.be32(headerBytes + (rows + index) * 4);
            if (offset < needed) Throw(Error::invalid_header, "An SGI row offset points into the header or tables.");
            if (offset > size || length > size - offset) Throw(Error::truncated, "An SGI row lies beyond the end of the file.");
            used = std::max(used, offset + length);
            std::size_t at = static_cast<std::size_t>(offset);
            const std::size_t end = static_cast<std::size_t>(offset + length);
            // Each packet yields at least one sample, so the work per row is at most its width.
            for (std::size_t x = 0; x < width;) {
                if (end - at < bytes) Throw(Error::invalid_run, "An SGI row ends before it is complete.");
                const std::uint32_t packet = sample(at) & 0xff;
                at += bytes;
                const std::size_t count = packet & 0x7f;
                if (count == 0) Throw(Error::invalid_run, "An SGI row ends before it is complete.");
                if (count > width - x) Throw(Error::invalid_run, "An SGI run crosses the end of its row.");
                const bool literal = packet & 0x80;
                if (end - at < (literal ? count * bytes : bytes)) Throw(Error::invalid_run, "An SGI run is cut short.");
                for (std::size_t i = 0; i < count; ++i) put(x + i, sample(literal ? at + i * bytes : at));
                at += literal ? count * bytes : bytes;
                x += count;
            }
        }
    }
    r.image.sourceBitsPerChannel = static_cast<std::uint8_t>(bytes * 8);
    r.note("source_channels", channels);
    r.report.emplace_back("rle", storage ? "true" : "false");
    r.noteIf("samples_rounded_to_8_bits", rounded);
    r.noteIf("trailing_bytes_ignored", size - used);
}

void WriteSgi(Writing& w) {
    const auto& rgba = w.image.rgba8;
    const std::size_t width = w.image.width, height = w.image.height;
    if (width > 65535 || height > 65535) Throw(Error::limit_exceeded, "SGI images are at most 65535 pixels wide and tall.");
    bool gray = true, opaque = true;
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        gray = gray && rgba[i] == rgba[i + 1] && rgba[i] == rgba[i + 2];
        opaque = opaque && rgba[i + 3] == 255;
    }
    // Gray with alpha is written as RGBA: few readers accept two-channel files.
    const std::size_t channels = !opaque ? 4 : gray ? 1 : 3, rows = height * channels;
    const bool rle = w.options.sgiRle;
    w.budget(headerBytes + (rle ? std::uint64_t(rows) * 8 : std::uint64_t(rows) * width));
    w.be16(0x01da);
    w.u8(rle ? 1 : 0);
    w.u8(1);
    w.be16(channels == 1 ? 2 : 3);
    w.be16(w.image.width);
    w.be16(w.image.height);
    w.be16(static_cast<std::uint32_t>(channels));
    w.be32(0);
    w.be32(255);
    w.out.resize(headerBytes + (rle ? rows * 8 : 0)); // name, normal colormap and padding are zero
    const auto table = [&](std::size_t at, std::size_t value) {
        for (std::size_t i = 0; i < 4; ++i) w.out[at + i] = std::byte((value >> (24 - 8 * i)) & 0xff);
    };
    std::vector<std::uint8_t> line(width);
    for (std::size_t row = 0; row < rows; ++row) {
        const auto* source = rgba.data() + (height - 1 - row % height) * width * 4 + row / height;
        for (std::size_t x = 0; x < width; ++x) line[x] = source[x * 4];
        if (!rle) {
            for (const auto value : line) w.u8(value);
            continue;
        }
        const std::size_t start = w.out.size();
        const auto repeats = [&](std::size_t x) { return x + 2 < width && line[x] == line[x + 1] && line[x] == line[x + 2]; };
        for (std::size_t x = 0; x < width;) {
            const std::size_t from = x;
            if (repeats(x)) {
                while (x < width && x - from < 127 && line[x] == line[from]) ++x;
                w.u8(static_cast<std::uint32_t>(x - from));
                w.u8(line[from]);
            } else {
                while (x < width && x - from < 127 && !repeats(x)) ++x;
                w.u8(static_cast<std::uint32_t>(0x80 | (x - from)));
                for (std::size_t i = from; i < x; ++i) w.u8(line[i]);
            }
        }
        w.u8(0);
        w.budget(w.out.size());
        if (w.out.size() > 0xffffffffu) Throw(Error::output_limit, "The SGI file would exceed its 32-bit offsets.");
        table(headerBytes + row * 4, start);
        table(headerBytes + (rows + row) * 4, w.out.size() - start);
    }
    w.note("channels_written", channels);
}
} // namespace arken::fmt::legacyimg::detail
