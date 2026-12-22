#pragma once
#include "arken_fmt_xcf_v1/xcf.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace arken::fmt::xcf::detail {
using Bytes = std::span<const std::byte>;
inline constexpr std::uint32_t tileSide = 64;

struct Stop { // internal control flow only; Decode turns it into a typed failure
    Error error;
    std::string detail;
};
[[noreturn]] inline void Raise(Error error, std::string detail = {}) { throw Stop{error, std::move(detail)}; }

// ---- Samples ----
enum class Sample : std::uint8_t { u8, u16, u32, half, f32, f64 };
struct Precision {
    Sample sample = Sample::u8;
    bool linear = false; // otherwise the sRGB curve ("non-linear" and "perceptual")
    std::uint32_t bytes = 1;
    bool integer = true;
};
// ---- Tiles ----
struct Budget { // what is left of the per-file limits
    std::uint64_t tiles, properties, decodedBytes;
};
struct Level { // the full-resolution level of one hierarchy
    std::uint32_t width = 0, height = 0, bytesPerPixel = 0;
    std::uint32_t columns = 0, rows = 0;
    std::uint64_t table = 0; // file position of the tile offset table
    bool empty = false;      // GIMP's "no tiles": every byte is zero
};
struct Container {
    Bytes source;
    std::uint32_t version = 0;
    std::uint8_t compression = 0; // 0 none, 1 RLE, 2 zlib
    bool wideOffsets = false;
    [[nodiscard]] std::uint32_t offsetBytes() const { return wideOffsets ? 8 : 4; }
};
[[nodiscard]] std::uint32_t Read32(const Container&, std::uint64_t at);
[[nodiscard]] std::uint64_t ReadOffset(const Container&, std::uint64_t at); // checked against the file size
[[nodiscard]] Level OpenHierarchy(const Container&, std::uint64_t at, std::uint32_t width, std::uint32_t height,
                                  std::uint32_t bytesPerPixel, Budget&);
struct TileExtent { std::uint32_t width, height; };
[[nodiscard]] TileExtent ExtentOf(const Level&, std::uint32_t column, std::uint32_t row);
// Interleaved bytes of one tile, exactly extent * bytesPerPixel.
void LoadTile(const Container&, const Level&, std::uint32_t column, std::uint32_t row, Budget&, std::vector<std::uint8_t>& out);
// Decodes every tile and discards the result, so damage in content that is not composited is still found.
void VerifyTiles(const Container&, const Level&, Budget&, std::vector<std::uint8_t>& scratch);

// One zlib stream at the start of `input` that expands to exactly output.size() bytes (Adler-32 checked).
[[nodiscard]] bool InflateExact(Bytes input, std::span<std::uint8_t> output);

// ---- Blending ----
enum class Space : std::uint8_t { linear, perceptual };
enum class Region : std::uint8_t { unite, clipToBackdrop, clipToLayer, intersection };
enum class Operation : std::uint8_t {
    normal, multiply, screen, overlay, difference, addition, subtract, darken, lighten, divide, dodge, burn,
    hardLight, softLight, grainExtract, grainMerge, vividLight, pinLight, linearLight, hardMix, exclusion, linearBurn,
    hsvHue, hsvSaturation, hsvValue, hslColor, lumaDarken, lumaLighten, luminance, // mix the channels
    unsupported
};
struct Mode {
    std::string_view name;
    Operation operation;
    bool legacy; // GIMP 2.8 and older: fixed spaces, clamped, alpha min(backdrop, layer)
    Space blend, composite;
    Region region;
    bool blendFollowsComposite;
};
inline constexpr std::uint32_t modeDissolve = 1, modePassThrough = 61;
[[nodiscard]] const Mode* FindMode(std::uint32_t id) noexcept;
struct Pixel { float r, g, b, a; };
[[nodiscard]] float ToLinear(float) noexcept;
[[nodiscard]] float ToPerceptual(float) noexcept;
[[nodiscard]] Pixel Convert(Pixel, Space from, Space to) noexcept;
// `layer` in mode.composite space; `coverage` = opacity * mask.
[[nodiscard]] Pixel Composite(const Mode& mode, Pixel backdrop, Pixel layer, float coverage) noexcept;

[[nodiscard]] std::vector<std::byte> SampleRgb();
[[nodiscard]] std::vector<std::byte> SampleGray();
[[nodiscard]] std::vector<std::byte> SampleIndexed();
} // namespace arken::fmt::xcf::detail
