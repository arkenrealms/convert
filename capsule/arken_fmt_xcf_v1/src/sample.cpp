#include "detail.hpp"

// Tiny valid files for the registry's generic proof, written by a minimal single-tile writer.
namespace arken::fmt::xcf::detail {
namespace {
struct Writer {
    std::vector<std::byte> bytes;
    void u8(std::uint32_t v) { bytes.push_back(static_cast<std::byte>(v & 0xff)); }
    void u32(std::uint32_t v) {
        for (int shift = 24; shift >= 0; shift -= 8) u8(v >> shift);
    }
    void text(std::string_view s) {
        for (const char c : s) u8(static_cast<unsigned char>(c));
    }
    void name(std::string_view s) {
        u32(static_cast<std::uint32_t>(s.size() + 1));
        text(s);
        u8(0);
    }
    void property(std::uint32_t type, std::initializer_list<std::uint32_t> words) {
        u32(type);
        u32(static_cast<std::uint32_t>(words.size() * 4));
        for (const auto w : words) u32(w);
    }
    void patch(std::size_t at, std::size_t value) {
        for (std::size_t i = 0; i < 4; ++i) bytes[at + i] = static_cast<std::byte>((value >> (24 - 8 * i)) & 0xff);
    }
    void begin(std::string_view version, std::uint32_t width, std::uint32_t height, std::uint32_t base) {
        text("gimp xcf ");
        text(version);
        u8(0);
        u32(width);
        u32(height);
        u32(base);
    }
    // Everything after the layer header: properties are already written.
    void pixels(std::uint32_t width, std::uint32_t height, std::uint32_t bytesPerPixel, std::span<const std::uint8_t> tile) {
        const auto here = bytes.size();
        u32(static_cast<std::uint32_t>(here + 8)); // hierarchy
        u32(0);                                    // no mask
        u32(width);
        u32(height);
        u32(bytesPerPixel);
        u32(static_cast<std::uint32_t>(here + 28)); // level
        u32(0);
        u32(width);
        u32(height);
        u32(static_cast<std::uint32_t>(here + 44)); // tile
        u32(0);
        for (const auto b : tile) u8(b);
    }
};
}
// 4x3: an opaque blue background under a 2x2 red layer at (1, 1) with half opacity, RLE.
std::vector<std::byte> SampleRgb() {
    Writer w;
    w.begin("v001", 4, 3, 0);
    w.u32(17); // compression
    w.u32(1);
    w.u8(1);
    w.property(0, {});
    const auto offsets = w.bytes.size();
    for (int i = 0; i < 4; ++i) w.u32(0); // two layers, end, no channels
    w.patch(offsets, w.bytes.size());
    w.u32(2);
    w.u32(2);
    w.u32(1);
    w.name("dot");
    w.property(6, {128});
    w.property(8, {1});
    w.property(15, {1, 1});
    w.property(7, {0});
    w.property(0, {});
    const std::uint8_t red[] = {3, 220, 3, 20, 252, 0, 10, 20, 30, 3, 255};
    w.pixels(2, 2, 4, red);
    w.patch(offsets + 4, w.bytes.size());
    w.u32(4);
    w.u32(3);
    w.u32(0);
    w.name("background");
    w.property(8, {1});
    w.property(0, {});
    const std::uint8_t blue[] = {11, 0, 11, 40, 11, 200};
    w.pixels(4, 3, 3, blue);
    return std::move(w.bytes);
}
// 3x1 grayscale, 16-bit linear integer, uncompressed: black, 18% grey, white.
std::vector<std::byte> SampleGray() {
    Writer w;
    w.begin("v007", 3, 1, 1);
    w.u32(200);
    w.property(0, {});
    const auto offsets = w.bytes.size();
    for (int i = 0; i < 3; ++i) w.u32(0);
    w.patch(offsets, w.bytes.size());
    w.u32(3);
    w.u32(1);
    w.u32(2);
    w.name("grey");
    w.property(7, {28});
    w.property(0, {});
    const std::uint8_t tile[] = {0x00, 0x00, 0x14, 0x2e, 0xff, 0xff}; // little-endian before version 12
    w.pixels(3, 1, 2, tile);
    return std::move(w.bytes);
}
// 2x2 indexed with three colours and one transparent pixel.
std::vector<std::byte> SampleIndexed() {
    Writer w;
    w.begin("v001", 2, 2, 2);
    w.u32(1); // colormap
    w.u32(13);
    w.u32(3);
    for (const auto b : {255, 0, 0, 0, 255, 0, 0, 0, 255}) w.u8(static_cast<std::uint32_t>(b));
    w.property(0, {});
    const auto offsets = w.bytes.size();
    for (int i = 0; i < 3; ++i) w.u32(0);
    w.patch(offsets, w.bytes.size());
    w.u32(2);
    w.u32(2);
    w.u32(5);
    w.name("palette");
    w.property(0, {});
    const std::uint8_t tile[] = {0, 255, 1, 255, 2, 255, 0, 0};
    w.pixels(2, 2, 2, tile);
    return std::move(w.bytes);
}
} // namespace arken::fmt::xcf::detail
