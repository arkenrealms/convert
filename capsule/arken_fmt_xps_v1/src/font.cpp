#include "detail.hpp"
#include <cstring>

namespace arken::fmt::xps::detail {
namespace {
std::uint32_t B16(std::string_view s, std::size_t p) {
    return p + 2 <= s.size() ? (std::uint32_t(static_cast<unsigned char>(s[p])) << 8) | static_cast<unsigned char>(s[p + 1]) : 0;
}
std::uint32_t B32(std::string_view s, std::size_t p) { return (B16(s, p) << 16) | B16(s, p + 2); }
bool Sfnt(std::string_view s) {
    const auto tag = B32(s, 0);
    return tag == 0x00010000 || tag == 0x4f54544f || tag == 0x74727565 || tag == 0x74746366;
}
}
bool Font::load(std::string bytes, std::string_view fileName, std::uint32_t face) {
    if (bytes.size() < 32) return false;
    if (!Sfnt(bytes)) {
        // Obfuscated font: the first 32 bytes are XORed with the GUID in the part name,
        // last textual byte first.
        std::string digits;
        fileName = fileName.substr(0, fileName.rfind('.'));
        for (const char c : fileName)
            if (HexDigit(c) >= 0) digits.push_back(c);
            else if (c != '-' && c != '{' && c != '}') return false;
        if (digits.size() != 32) return false;
        for (std::size_t i = 0; i < 32; ++i) {
            const auto k = (15 - i % 16) * 2;
            const auto key = HexDigit(digits[k]) * 16 + HexDigit(digits[k + 1]);
            bytes[i] = static_cast<char>(static_cast<unsigned char>(bytes[i]) ^ static_cast<unsigned>(key));
        }
        if (!Sfnt(bytes)) return false;
    }
    const std::string_view s = bytes;
    std::size_t directory = 0;
    if (B32(s, 0) == 0x74746366) {
        if (face >= B32(s, 8) || face > 65535) return false;
        directory = B32(s, 12 + std::size_t(face) * 4);
        if (directory >= s.size()) return false;
    }
    std::string_view head, hhea, hmtx, cmap;
    const auto tables = B16(s, directory + 4);
    for (std::uint32_t i = 0; i < tables; ++i) {
        const auto record = directory + 12 + std::size_t(i) * 16;
        if (record + 16 > s.size()) return false;
        const auto tag = B32(s, record);
        const std::size_t offset = B32(s, record + 8), length = B32(s, record + 12);
        if (offset > s.size()) continue;
        const auto table = s.substr(offset, length);
        if (tag == 0x68656164) head = table;
        else if (tag == 0x68686561) hhea = table;
        else if (tag == 0x686d7478) hmtx = table;
        else if (tag == 0x636d6170) cmap = table;
    }
    unitsPerEm_ = B16(head, 18);
    metrics_ = B16(hhea, 34);
    if (unitsPerEm_ < 16 || !metrics_ || std::size_t(metrics_) * 4 > hmtx.size()) return false;
    bold = (B16(head, 44) & 1) != 0;
    italic = (B16(head, 44) & 2) != 0;
    int best = 0;
    std::size_t chosen = 0;
    const auto subtables = B16(cmap, 2);
    for (std::uint32_t i = 0; i < subtables && 4 + (std::size_t(i) + 1) * 8 <= cmap.size(); ++i) {
        const auto platform = B16(cmap, 4 + i * 8), encoding = B16(cmap, 6 + i * 8);
        const std::size_t offset = B32(cmap, 8 + i * 8);
        const auto format = B16(cmap, offset);
        if (format != 4 && format != 12) continue;
        const int rank = platform == 3 && encoding == 10 ? 5 : platform == 0 && format == 12 ? 4 : platform == 3 && encoding == 1 ? 3
            : platform == 0 ? 2 : platform == 3 && encoding == 0 ? 1 : 0;
        if (rank <= best) continue;
        best = rank;
        chosen = offset;
        format_ = static_cast<int>(format);
        symbol_ = rank == 1;
    }
    if (best) {
        const auto length = format_ == 4 ? B16(cmap, chosen + 2) : B32(cmap, chosen + 4);
        // Some fonts declare a wrapped 16-bit length; keep what the table holds then.
        cmap_ = std::string(cmap.substr(chosen, format_ == 4 ? 65536 + 65536 : length));
    }
    hmtx_ = std::string(hmtx.substr(0, std::size_t(metrics_) * 4));
    return true;
}
std::uint32_t Font::glyph(char32_t c) const noexcept {
    const std::string_view t = cmap_;
    if (symbol_ && c < 0x100) c += 0xf000;
    if (format_ == 12) {
        std::size_t low = 0, high = B32(t, 12);
        while (low < high) {
            const auto middle = low + (high - low) / 2, at = 16 + middle * 12;
            if (B32(t, at + 4) < c || at + 12 > t.size()) {
                if (at + 12 > t.size()) high = middle;
                else low = middle + 1;
            } else high = middle;
        }
        const auto at = 16 + low * 12;
        if (at + 12 > t.size() || c < B32(t, at) || c > B32(t, at + 4)) return 0;
        return B32(t, at + 8) + (c - B32(t, at));
    }
    if (format_ != 4 || c > 0xffff) return 0;
    const std::size_t segments = B16(t, 6) / 2;
    std::size_t low = 0, high = segments;
    while (low < high) {
        const auto middle = low + (high - low) / 2;
        if (B16(t, 14 + middle * 2) < c) low = middle + 1;
        else high = middle;
    }
    if (low >= segments) return 0;
    const std::size_t starts = 16 + segments * 2;
    const auto start = B16(t, starts + low * 2);
    if (c < start) return 0;
    const auto delta = B16(t, starts + segments * 2 + low * 2);
    const auto rangeAt = starts + segments * 4 + low * 2;
    const auto range = B16(t, rangeAt);
    if (!range) return (c + delta) & 0xffff;
    const auto g = B16(t, rangeAt + range + (c - start) * 2);
    return g ? (g + delta) & 0xffff : 0;
}
double Font::advance(std::uint32_t glyph) const noexcept {
    const auto index = glyph < metrics_ ? glyph : metrics_ - 1;
    return double(B16(hmtx_, std::size_t(index) * 4)) / unitsPerEm_;
}
} // namespace arken::fmt::xps::detail
