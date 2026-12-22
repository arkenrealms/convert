#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

// A second GIF reader for the tests, written from the GIF89a specification and independent
// of both the encoder and the image capsule. It accepts only what the writer's profile
// allows, checks every reserved field, and has no dimension cap below the format's own.
namespace strict_gif {
struct Picture {
    std::uint32_t width = 0, height = 0, tableSize = 0;
    int transparentIndex = -1;
    std::uint32_t clears = 0, maximumWidth = 0;
    std::vector<std::uint8_t> indices, rgba;
};
inline void Need(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
inline Picture Read(std::span<const std::byte> bytes) {
    std::size_t at = 0;
    const auto u8 = [&] { Need(at < bytes.size(), "strict: truncated"); return std::to_integer<std::uint32_t>(bytes[at++]); };
    const auto u16 = [&] { const auto low = u8(); return low | (u8() << 8); };
    for (const char c : {'G', 'I', 'F', '8', '9', 'a'}) Need(u8() == static_cast<unsigned char>(c), "strict: signature");
    Picture p;
    p.width = u16(); p.height = u16();
    Need(p.width && p.height, "strict: empty screen");
    const auto flags = u8();
    Need((flags & 0xf8u) == 0xf0u, "strict: screen flags");
    p.tableSize = 2u << (flags & 7u);
    Need(u8() == 0 && u8() == 0, "strict: background or aspect");
    std::vector<std::uint8_t> table(p.tableSize * 3);
    for (auto& v : table) v = static_cast<std::uint8_t>(u8());
    auto block = u8();
    if (block == 0x21) {
        Need(u8() == 0xf9 && u8() == 4 && u8() == 1 && u16() == 0, "strict: graphic control");
        p.transparentIndex = static_cast<int>(u8());
        Need(u8() == 0, "strict: graphic control end");
        block = u8();
    }
    Need(block == 0x2c && u16() == 0 && u16() == 0 && u16() == p.width && u16() == p.height && u8() == 0, "strict: image descriptor");
    const auto minimum = u8();
    Need(minimum == ((flags & 7u) + 1 < 2 ? 2 : (flags & 7u) + 1), "strict: minimum code size");
    std::vector<std::uint8_t> data;
    for (auto n = u8(); n; n = u8()) {
        Need(n == 255 || (at + n < bytes.size() && bytes[at + n] == std::byte{0}), "strict: short sub-block before the last");
        for (; n; --n) data.push_back(static_cast<std::uint8_t>(u8()));
    }
    Need(u8() == 0x3b && at == bytes.size(), "strict: trailer");

    const std::size_t total = std::size_t(p.width) * p.height;
    p.indices.reserve(total);
    const std::uint32_t clear = 1u << minimum, end = clear + 1;
    std::vector<std::uint32_t> parent(4096), length(4096);
    std::vector<std::uint8_t> last(4096), first(4096);
    for (std::uint32_t i = 0; i < clear; ++i) { length[i] = 1; last[i] = first[i] = static_cast<std::uint8_t>(i); }
    std::uint32_t next = end + 1, width = minimum + 1, previous = 0xffffffffu;
    std::uint64_t bit = 0;
    bool started = false;
    for (;;) {
        Need(bit + width <= std::uint64_t(data.size()) * 8, "strict: code stream ends early");
        std::uint32_t code = 0;
        for (std::uint32_t i = 0; i < width; ++i, ++bit)
            code |= ((std::uint32_t(data[static_cast<std::size_t>(bit / 8)]) >> (bit % 8)) & 1u) << i;
        if (width > p.maximumWidth) p.maximumWidth = width;
        Need(started || code == clear, "strict: no leading clear");
        started = true;
        if (code == clear) { ++p.clears; next = end + 1; width = minimum + 1; previous = 0xffffffffu; continue; }
        if (code == end) break;
        Need(code < next || (code == next && previous != 0xffffffffu), "strict: code out of range");
        if (previous != 0xffffffffu) {
            Need(next < 4096, "strict: table overflow");
            parent[next] = previous; length[next] = length[previous] + 1; first[next] = first[previous];
            last[next] = code == next ? first[previous] : first[code];
            ++next;
            if (next == (1u << width) && width < 12) ++width;
        }
        const std::size_t base = p.indices.size();
        Need(length[code] <= total - base, "strict: too many pixels");
        p.indices.resize(base + length[code]);
        for (std::uint32_t c = code, i = length[code]; i; c = parent[c]) p.indices[base + --i] = last[c];
        previous = code;
    }
    Need(p.indices.size() == total, "strict: too few pixels");
    Need((bit + 7) / 8 == data.size(), "strict: bytes after the end code");
    p.rgba.reserve(total * 4);
    for (const auto index : p.indices) {
        Need(index < p.tableSize, "strict: index outside the table");
        const bool hidden = index == p.transparentIndex;
        for (std::size_t c = 0; c < 3; ++c) p.rgba.push_back(hidden ? std::uint8_t(0) : table[std::size_t(index) * 3 + c]);
        p.rgba.push_back(hidden ? 0 : 255);
    }
    return p;
}
}
