#pragma once
#include "arken_fmt_exr_v1/exr.hpp"
#include <stdexcept>

namespace arken::fmt::exr::detail {
using Raw = std::span<const std::uint8_t>;

// Internal control flow only: every one is turned into a DecodeResult by Decode().
struct Rejection {
    Error error;
    std::string message;
};
[[noreturn]] void Reject(Error, std::string message);

enum class PixelType : std::uint32_t { uint = 0, half = 1, float32 = 2 };
[[nodiscard]] inline std::uint32_t SampleBytes(PixelType type) noexcept { return type == PixelType::half ? 2 : 4; }

enum class Compression : std::uint32_t { none = 0, rle = 1, zips = 2, zip = 3, piz = 4, pxr24 = 5, b44 = 6, b44a = 7 };
[[nodiscard]] std::string CompressionName(std::uint32_t);

struct Channel {
    std::string name;
    PixelType type = PixelType::half;
    bool perceptual = false; // pLinear
    std::int32_t xSampling = 1, ySampling = 1;
};
struct Window {
    std::int32_t xMin = 0, yMin = 0, xMax = -1, yMax = -1;
    [[nodiscard]] std::int64_t width() const noexcept { return std::int64_t(xMax) - xMin + 1; }
    [[nodiscard]] std::int64_t height() const noexcept { return std::int64_t(yMax) - yMin + 1; }
};
struct Part {
    std::string name;
    std::vector<Channel> channels;
    std::uint32_t compression = 0;
    Window data, display;
    float pixelAspectRatio = 1;
    float chromaticities[8] = {0.6400f, 0.3300f, 0.3000f, 0.6000f, 0.1500f, 0.0600f, 0.3127f, 0.3290f};
    bool deep = false, tiled = false;
    std::uint32_t tileWidth = 0, tileHeight = 0, levelMode = 0, roundingMode = 0;
    std::uint32_t attributesDropped = 0;
    std::uint32_t levels = 1;
    std::uint64_t offsetCount = 0;  // entries of this part's offset table
    std::uint64_t offsetTable = 0;  // file position of the table
};
struct File {
    bool multipart = false;
    std::vector<Part> parts;
    std::uint64_t dataStart = 0;    // first byte after the offset tables
};
// Validates everything up to and including the extent of the offset tables.
[[nodiscard]] File ParseFile(Raw, const Limits&);

[[nodiscard]] std::uint32_t LinesPerChunk(std::uint32_t compression) noexcept;
// Samples of a channel with sampling `s` inside [first, last].
[[nodiscard]] std::int64_t SampleCount(std::int32_t s, std::int64_t first, std::int64_t last) noexcept;

struct Rect {
    std::int64_t x = 0, y = 0;      // absolute data window coordinates
    std::uint32_t width = 0, height = 0;
};
// Decompressed size of a chunk: for each line, for each channel present on it, its samples.
[[nodiscard]] std::uint64_t ChunkBytes(const Part&, const Rect&) noexcept;
// Decompresses one chunk to exactly ChunkBytes() little-endian bytes in line order, or rejects.
void DecodeChunk(const Part&, const Rect&, Raw packed, std::vector<std::uint8_t>& raw);
[[nodiscard]] float HalfToFloat(std::uint16_t) noexcept;

// Inflates a complete zlib stream (header and Adler-32 checked) of exactly `expected` bytes.
[[nodiscard]] bool InflateZlib(Raw input, std::size_t expected, std::vector<std::uint8_t>& output);
} // namespace arken::fmt::exr::detail
