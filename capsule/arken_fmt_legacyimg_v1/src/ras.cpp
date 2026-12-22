#include "codec.hpp"
#include <array>

namespace arken::fmt::legacyimg::detail {
namespace {
constexpr std::size_t headerBytes = 32;
// Byte-encoded stream: 0x80 0x00 is a literal 0x80, 0x80 n v is n + 1 copies of v, any other
// byte is itself. `size` is bounded by the admitted dimensions; the caller has checked that
// the input can expand that far.
std::vector<std::byte> Expand(Bytes in, std::size_t size, std::size_t& used) {
    std::vector<std::byte> out;
    out.reserve(size);
    std::size_t at = 0;
    const auto next = [&] {
        if (at >= in.size()) Throw(Error::truncated, "The Sun raster run-length data is truncated.");
        return in[at++];
    };
    while (out.size() < size) {
        const auto byte = next();
        if (byte != std::byte{0x80}) { out.push_back(byte); continue; }
        const auto count = std::to_integer<std::size_t>(next());
        if (count == 0) { out.push_back(byte); continue; }
        const auto value = next();
        if (count + 1 > size - out.size()) Throw(Error::invalid_run, "A Sun raster run crosses the end of the image.");
        out.insert(out.end(), count + 1, value);
    }
    used = at;
    return out;
}
}
bool SniffRas(Bytes b) {
    return b.size() >= 4 && b[0] == std::byte{0x59} && b[1] == std::byte{0xa6} && b[2] == std::byte{0x6a} && b[3] == std::byte{0x95};
}

void ReadRas(Reading& r) {
    if (!SniffRas(r.source)) Throw(Error::wrong_magic, "The file is not a Sun raster image.");
    if (r.source.size() < headerBytes) Throw(Error::truncated, "The Sun raster header is truncated.");
    const std::uint32_t depth = r.be32(12), type = r.be32(20), mapType = r.be32(24), mapBytes = r.be32(28);
    if (type > 3) Throw(Error::unsupported_variant, "Only old, standard, byte-encoded and RGB Sun raster types (0 to 3) are supported.");
    if (depth != 1 && depth != 4 && depth != 8 && depth != 24 && depth != 32)
        Throw(Error::unsupported_variant, "Only Sun raster depths 1, 4, 8, 24 and 32 are supported.");
    if (mapType > 2 || (mapType == 0 && mapBytes != 0)) Throw(Error::invalid_header, "The Sun raster colour map type is invalid.");
    if (mapType == 1 && (mapBytes % 3 || mapBytes > 768)) Throw(Error::invalid_header, "The Sun raster colour map length is invalid.");
    const bool indexed = depth <= 8 && mapBytes != 0;
    if (indexed && mapType == 2) Throw(Error::unsupported_variant, "Raw Sun raster colour maps have no defined meaning and are not supported.");
    if (depth == 4 && !indexed) Throw(Error::unsupported_variant, "Four-bit Sun raster images need a colour map.");
    r.admit(r.be32(4), r.be32(8));
    if (r.source.size() - headerBytes < mapBytes) Throw(Error::truncated, "The Sun raster colour map is truncated.");
    const std::size_t width = r.image.width, height = r.image.height;
    const std::size_t stride = (width * depth + 15) / 16 * 2, need = stride * height;
    auto data = r.source.subspan(headerBytes + mapBytes);
    std::vector<std::byte> expanded;
    std::size_t used = need;
    if (type == 2) {
        // Three bytes expand to at most 256, so an implausibly short stream is refused before allocating.
        if (std::uint64_t(data.size() / 3 + 1) * 256 < need) Throw(Error::truncated, "The Sun raster run-length data is truncated.");
        expanded = Expand(data, need, used);
    } else if (data.size() < need) Throw(Error::truncated, "The Sun raster pixel data is truncated.");
    r.noteIf("trailing_bytes_ignored", data.size() - used);
    if (type == 2) data = expanded;
    const auto byte = [&](std::size_t p) { return std::to_integer<std::uint8_t>(data[p]); };

    bool alpha = false;
    if (depth == 32) {
        alpha = r.options.rasAlpha == RasAlpha::use;
        std::uint64_t nonzero = 0;
        for (std::size_t i = 0; i < need; i += 4) nonzero += byte(i) != 0;
        if (r.options.rasAlpha == RasAlpha::automatic) alpha = nonzero != 0;
        if (!alpha) r.noteIf("pad_bytes_ignored", nonzero);
        r.report.emplace_back("pad_byte_used_as_alpha", alpha ? "true" : "false");
    }
    std::array<std::array<std::uint8_t, 3>, 256> palette{};
    std::size_t colors = 256;
    if (indexed) {
        colors = mapBytes / 3;
        for (std::size_t i = 0; i < colors; ++i)
            for (std::size_t c = 0; c < 3; ++c) palette[i][c] = r.at(headerBytes + c * colors + i);
    } else if (depth == 1) {
        palette[0] = {255, 255, 255};
        colors = 2;
    } else {
        for (std::size_t i = 0; i < 256; ++i) palette[i].fill(static_cast<std::uint8_t>(i));
        r.noteIf("colormap_bytes_ignored", mapBytes);
    }
    r.allocate();
    auto* out = r.image.rgba8.data();
    const std::size_t red = type == 3 ? 0 : 2; // type RGB stores red first, every other type blue first
    for (std::size_t y = 0; y < height; ++y)
        for (std::size_t x = 0; x < width; ++x, out += 4) {
            const std::size_t row = y * stride;
            out[3] = 255;
            if (depth >= 24) {
                const std::size_t p = row + x * depth / 8 + (depth == 32);
                out[0] = byte(p + red);
                out[1] = byte(p + 1);
                out[2] = byte(p + 2 - red);
                if (alpha) out[3] = byte(p - 1);
                continue;
            }
            const std::size_t bit = x * depth;
            const std::size_t index = (byte(row + bit / 8) >> (8 - depth - bit % 8)) & ((1u << depth) - 1);
            if (index >= colors) Throw(Error::invalid_data, "A Sun raster pixel refers to a colour outside the colour map.");
            out[0] = palette[index][0];
            out[1] = palette[index][1];
            out[2] = palette[index][2];
        }
    if (depth == 1 && !indexed) r.image.sourceBitsPerChannel = 1;
    r.note("source_depth", depth);
    r.note("raster_type", type);
}

void WriteRas(Writing& w) {
    const auto& rgba = w.image.rgba8;
    const std::size_t width = w.image.width, height = w.image.height;
    bool opaque = true, anyAlpha = false;
    for (std::size_t i = 3; i < rgba.size(); i += 4) {
        opaque = opaque && rgba[i] == 255;
        anyAlpha = anyAlpha || rgba[i] != 0;
    }
    const std::size_t depth = opaque ? 24 : 32, stride = (width * depth + 15) / 16 * 2;
    const std::uint64_t data = std::uint64_t(stride) * height;
    if (data > 0xffffffffu) Throw(Error::output_limit, "The Sun raster data would exceed its 32-bit length.");
    w.budget(headerBytes + data);
    w.out.reserve(static_cast<std::size_t>(headerBytes + data));
    for (const std::size_t value : {std::size_t{0x59a66a95}, width, height, depth, static_cast<std::size_t>(data), std::size_t{1}, std::size_t{0}, std::size_t{0}})
        w.be32(static_cast<std::uint32_t>(value));
    for (std::size_t y = 0; y < height; ++y) {
        for (std::size_t x = 0; x < width; ++x) {
            const auto* p = rgba.data() + (y * width + x) * 4;
            if (!opaque) w.u8(p[3]);
            w.u8(p[2]);
            w.u8(p[1]);
            w.u8(p[0]);
        }
        if (opaque && width % 2) w.u8(0);
    }
    w.note("depth_written", depth);
    if (!opaque) w.report.emplace_back("alpha_stored_in_pad_byte", "true");
    // A reader sees only zero pad bytes and treats the pixels as opaque unless told otherwise.
    if (!anyAlpha) {
        w.report.emplace_back("alpha_channel_all_zero", "true");
        w.lossy();
    }
}
} // namespace arken::fmt::legacyimg::detail
