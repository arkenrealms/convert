#include "detail.hpp"
#include <algorithm>
#include <cstring>

namespace arken::fmt::xcf::detail {
std::uint32_t Read32(const Container& file, std::uint64_t at) {
    if (at > file.source.size() || file.source.size() - at < 4) Raise(Error::truncated);
    const auto* p = file.source.data() + at;
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) value = (value << 8) | std::to_integer<std::uint32_t>(p[i]);
    return value;
}
std::uint64_t ReadOffset(const Container& file, std::uint64_t at) {
    std::uint64_t value = Read32(file, at);
    if (file.wideOffsets) value = (value << 32) | Read32(file, at + 4);
    if (value >= file.source.size()) Raise(Error::truncated);
    return value;
}
Level OpenHierarchy(const Container& file, std::uint64_t at, std::uint32_t width, std::uint32_t height,
                    std::uint32_t bytesPerPixel, Budget& budget) {
    if (Read32(file, at) != width || Read32(file, at + 4) != height || Read32(file, at + 8) != bytesPerPixel)
        Raise(Error::invalid_layout);
    const auto levelAt = ReadOffset(file, at + 12);
    if (levelAt == 0) Raise(Error::invalid_layout);
    Level level;
    level.width = width;
    level.height = height;
    level.bytesPerPixel = bytesPerPixel;
    if (Read32(file, levelAt) != width || Read32(file, levelAt + 4) != height) Raise(Error::invalid_layout);
    level.columns = (width - 1) / tileSide + 1;
    level.rows = (height - 1) / tileSide + 1;
    level.table = levelAt + 8;
    level.empty = ReadOffset(file, level.table) == 0;
    const auto tiles = std::uint64_t(level.columns) * level.rows;
    if (tiles > budget.tiles) Raise(Error::tile_limit);
    budget.tiles -= tiles;
    if (level.empty) return level;
    if ((tiles + 1) > (file.source.size() - level.table) / file.offsetBytes()) Raise(Error::truncated);
    for (std::uint64_t i = 0; i < tiles; ++i)
        if (ReadOffset(file, level.table + i * file.offsetBytes()) == 0) Raise(Error::invalid_layout);
    if (ReadOffset(file, level.table + tiles * file.offsetBytes()) != 0) Raise(Error::invalid_layout);
    return level;
}
TileExtent ExtentOf(const Level& level, std::uint32_t column, std::uint32_t row) {
    return {std::min(tileSide, level.width - column * tileSide), std::min(tileSide, level.height - row * tileSide)};
}
namespace {
// GIMP's run-length coding: each byte plane of the interleaved pixel is coded on its own.
//   0..126 n: next byte repeated n+1 times       127: 16-bit length, then one byte to repeat
//   129..255 n: 256-n literal bytes              128: 16-bit length, then that many literal bytes
void Unpack(Bytes source, std::uint32_t planes, std::size_t pixels, std::uint8_t* out) {
    std::size_t at = 0;
    const auto next = [&]() -> std::size_t {
        if (at >= source.size()) Raise(Error::truncated);
        return std::to_integer<std::size_t>(source[at++]);
    };
    for (std::uint32_t plane = 0; plane < planes; ++plane) {
        std::size_t done = 0;
        while (done < pixels) {
            const auto code = next();
            const bool literal = code >= 128;
            std::size_t length = literal ? 256 - code : code + 1;
            if (length == 128) {
                length = next() << 8;
                length |= next();
            }
            if (length > pixels - done) Raise(Error::invalid_tile);
            if (literal) {
                if (length > source.size() - at) Raise(Error::truncated);
                for (std::size_t i = 0; i < length; ++i) out[(done + i) * planes + plane] = std::to_integer<std::uint8_t>(source[at + i]);
                at += length;
            } else {
                const auto value = static_cast<std::uint8_t>(next());
                for (std::size_t i = 0; i < length; ++i) out[(done + i) * planes + plane] = value;
            }
            done += length;
        }
    }
}
}
void LoadTile(const Container& file, const Level& level, std::uint32_t column, std::uint32_t row, Budget& budget,
              std::vector<std::uint8_t>& out) {
    const auto extent = ExtentOf(level, column, row);
    const std::size_t pixels = std::size_t(extent.width) * extent.height;
    const std::size_t bytes = pixels * level.bytesPerPixel; // at most 64 * 64 * 32
    if (bytes > budget.decodedBytes) Raise(Error::decoded_limit);
    budget.decodedBytes -= bytes;
    out.assign(bytes, 0);
    if (level.empty) return;
    const auto at = ReadOffset(file, level.table + (std::uint64_t(row) * level.columns + column) * file.offsetBytes());
    // An encoded tile never exceeds one and a half times its size (GIMP enforces the same bound).
    const auto available = std::min<std::uint64_t>(file.source.size() - at, bytes + bytes / 2 + 64);
    const auto source = file.source.subspan(static_cast<std::size_t>(at), static_cast<std::size_t>(available));
    if (file.compression == 0) {
        if (source.size() < bytes) Raise(Error::truncated);
        std::memcpy(out.data(), source.data(), bytes);
    } else if (file.compression == 1) {
        Unpack(source, level.bytesPerPixel, pixels, out.data());
    } else if (!InflateExact(source, out)) {
        Raise(Error::invalid_tile);
    }
}
void VerifyTiles(const Container& file, const Level& level, Budget& budget, std::vector<std::uint8_t>& scratch) {
    if (level.empty) return;
    for (std::uint32_t row = 0; row < level.rows; ++row)
        for (std::uint32_t column = 0; column < level.columns; ++column) LoadTile(file, level, column, row, budget, scratch);
}
} // namespace arken::fmt::xcf::detail
