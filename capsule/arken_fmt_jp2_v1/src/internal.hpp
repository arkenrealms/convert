#pragma once
#include "arken_fmt_jp2_v1/jp2.hpp"
#include <array>
#include <memory>
#include <optional>

namespace arken::fmt::jp2::detail {
using Bytes = std::span<const std::byte>;
inline constexpr std::uint32_t maximumComponents = 4, maximumPrecision = 16;

inline std::uint32_t U8(Bytes b, std::size_t p) { return std::to_integer<std::uint32_t>(b[p]); }
inline std::uint32_t Be16(Bytes b, std::size_t p) { return (U8(b, p) << 8) | U8(b, p + 1); }
inline std::uint32_t Be32(Bytes b, std::size_t p) { return (Be16(b, p) << 16) | Be16(b, p + 2); }

// --- Codestream (codestream.cpp) ---------------------------------------------------------
struct Component {
    std::uint32_t precision = 0, dx = 0, dy = 0;
    bool isSigned = false;
    std::uint32_t x0 = 0, y0 = 0, width = 0, height = 0; // on the component's own grid
};
struct Codestream {
    std::uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0; // image area on the reference grid
    std::uint32_t tileWidth = 0, tileHeight = 0, tileX0 = 0, tileY0 = 0, tilesX = 0, tilesY = 0;
    std::vector<Component> components;
    std::uint32_t baseX = 1, baseY = 1; // output grid step: the smallest subsampling factors
    std::uint32_t width = 0, height = 0; // output size
    std::uint32_t tileParts = 0, layers = 0, resolutions = 0;
    bool reversible = false, highThroughput = false, missingEndMarker = false;
    bool offByOneTilePartCount = false; // TNsot written one too low (tolerated)
    bool openTilePartCount = false; // some tile never states how many tile-parts it has
    std::size_t length = 0; // bytes up to and including EOC
};
// Validates the main header against the limits, then walks every tile-part header so that
// truncation, missing tiles and excessive packet structures are found before decoding.
[[nodiscard]] Error Inspect(Bytes, const Limits&, Codestream&);

// --- Container (container.cpp) -----------------------------------------------------------
struct ColourSpecification {
    std::uint32_t method = 0, enumerated = 0;
    Bytes icc;
};
struct Palette {
    std::uint32_t entries = 0;
    bool depthCorrected = false; // a column was read at its full stored width
    std::vector<std::uint8_t> precision; // per column
    std::vector<bool> isSigned;
    std::vector<std::int32_t> values;    // entries * columns, sign-extended
};
struct Mapping { std::uint32_t component = 0; bool palette = false; std::uint32_t column = 0; };
struct Definition { std::uint32_t channel = 0, type = 0, association = 0; };
struct File {
    Container container = Container::codestream;
    Bytes codestream;
    bool lengthClamped = false; // the jp2c box claims more bytes than the file holds
    bool lengthStated = false;  // the jp2c box states its length and the file holds all of it
    bool hasHeader = false;
    std::uint32_t headerWidth = 0, headerHeight = 0, headerComponents = 0;
    std::vector<ColourSpecification> colours;
    std::optional<Palette> palette;
    std::vector<Mapping> mapping;
    std::vector<Definition> definitions;
    std::uint32_t metadataBoxes = 0, extraCodestreams = 0, compositingLayers = 0;
    std::uint64_t trailingBytes = 0;
};
[[nodiscard]] Error ParseFile(Bytes, File&);
[[nodiscard]] bool IsContainer(Bytes) noexcept;
[[nodiscard]] bool IsCodestream(Bytes) noexcept;
// Brand of the file type box, or 0.
[[nodiscard]] std::uint32_t Brand(Bytes) noexcept;

// --- Colour (colour.cpp) ----------------------------------------------------------------
// An ICC input profile for one gray or three RGB channels, converted to sRGB with skcms.
class IccTransform {
public:
    IccTransform();
    ~IccTransform();
    IccTransform(const IccTransform&) = delete;
    IccTransform& operator=(const IccTransform&) = delete;
    // colourChannels becomes 1 for a gray profile, 3 for an RGB one.
    [[nodiscard]] Error load(Bytes profile, const Limits&, std::uint32_t& colourChannels);
    // The profile describes sRGB itself: samples are left untouched.
    [[nodiscard]] bool identity() const noexcept;
    // RGBA with straight alpha (gray replicated), in place to 8 bits.
    [[nodiscard]] bool run(const std::uint8_t* rgba, std::uint8_t* out, std::size_t pixels) const;
    [[nodiscard]] bool run(const std::uint16_t* rgba, std::uint8_t* out, std::size_t pixels) const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace arken::fmt::jp2::detail
