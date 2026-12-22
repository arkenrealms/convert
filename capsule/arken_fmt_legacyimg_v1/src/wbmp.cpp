#include "codec.hpp"

namespace arken::fmt::legacyimg::detail {
namespace {
struct Header { std::uint64_t width = 0, height = 0; std::size_t data = 0, extension = 0; };
// WAP multi-byte integer: seven bits per byte, most significant first, bit 7 continues.
std::uint32_t Mbi(Bytes b, std::size_t& at) {
    std::uint64_t value = 0;
    for (int i = 0; i < 5; ++i) {
        if (at >= b.size()) Throw(Error::truncated, "The WBMP header is truncated.");
        const auto byte = std::to_integer<std::uint32_t>(b[at++]);
        value = (value << 7) | (byte & 0x7f);
        if (value > 0xffffffffu) break;
        if (!(byte & 0x80)) return static_cast<std::uint32_t>(value);
    }
    Throw(Error::invalid_header, "A WBMP header number does not fit 32 bits.");
}
Header ReadHeader(Bytes b) {
    Header h;
    std::size_t at = 0;
    if (Mbi(b, at) != 0) Throw(Error::unsupported_variant, "Only WBMP type 0 (uncompressed black and white) is supported.");
    if (at >= b.size()) Throw(Error::truncated, "The WBMP header is truncated.");
    const auto fixed = std::to_integer<std::uint32_t>(b[at++]);
    if (fixed & 0x1f) Throw(Error::invalid_header, "The WBMP fixed header has reserved bits set.");
    if (fixed & 0x80) {
        if (fixed & 0x60) Throw(Error::unsupported_variant, "Only the WBMP bit-field extension header (type 00) is supported.");
        bool more = true;
        while (more) {
            if (at >= b.size()) Throw(Error::truncated, "The WBMP extension header is truncated.");
            more = (b[at++] & std::byte{0x80}) != std::byte{0};
            ++h.extension;
        }
    }
    h.width = Mbi(b, at);
    h.height = Mbi(b, at);
    h.data = at;
    return h;
}
void PutMbi(Writing& w, std::uint32_t value) {
    for (int shift = 28; shift > 0; shift -= 7)
        if (value >> shift) w.u8(0x80 | ((value >> shift) & 0x7f));
    w.u8(value & 0x7f);
}
}
// There is no magic number, so the pixel data must fill the rest of the file exactly.
bool SniffWbmp(Bytes b) {
    if (b.size() < 5 || b[0] != std::byte{0}) return false;
    const auto h = ReadHeader(b);
    return h.width && h.height && h.width <= 65535 && h.height <= 65535 && (h.width + 7) / 8 * h.height == b.size() - h.data;
}
void ReadWbmp(Reading& r) {
    const auto h = ReadHeader(r.source);
    r.admit(h.width, h.height);
    const std::uint64_t stride = (h.width + 7) / 8;
    if (r.source.size() - h.data < stride * h.height) Throw(Error::truncated, "The WBMP pixel data is truncated.");
    r.allocate();
    auto* out = r.image.rgba8.data();
    for (std::size_t y = 0; y < h.height; ++y)
        for (std::size_t x = 0; x < h.width; ++x) {
            const bool white = (r.at(h.data + y * stride + x / 8) >> (7 - x % 8)) & 1;
            out[0] = out[1] = out[2] = white ? 255 : 0;
            out[3] = 255;
            out += 4;
        }
    r.image.sourceBitsPerChannel = 1;
    r.noteIf("extension_header_bytes_dropped", h.extension);
    r.noteIf("trailing_bytes_ignored", r.source.size() - h.data - stride * h.height);
}
void WriteWbmp(Writing& w) {
    const std::size_t width = w.image.width, height = w.image.height;
    w.budget(4 + std::uint64_t((width + 7) / 8) * height);
    const auto black = Bilevel(w);
    w.u8(0);
    w.u8(0);
    PutMbi(w, w.image.width);
    PutMbi(w, w.image.height);
    for (std::size_t y = 0; y < height; ++y)
        for (std::size_t x = 0; x < width; x += 8) {
            std::uint32_t byte = 0;
            for (std::size_t i = x; i < x + 8 && i < width; ++i)
                if (!black[y * width + i]) byte |= 0x80u >> (i - x);
            w.u8(byte);
        }
}
} // namespace arken::fmt::legacyimg::detail
