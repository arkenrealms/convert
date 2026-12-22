#include "internal.hpp"
#include <algorithm>
#include <map>

namespace arken::fmt::jp2::detail {
namespace {
constexpr std::uint32_t SOC = 0xff4f, CAP = 0xff50, SIZ = 0xff51, COD = 0xff52, COC = 0xff53,
    POC = 0xff5f, SOT = 0xff90, SOD = 0xff93, EOC = 0xffd9;

// Coding style of one component: what determines precinct and code-block counts.
struct Coding {
    std::uint32_t levels = 0, blockWidth = 6, blockHeight = 6, style = 0, transform = 0; // exponents
    std::array<std::uint8_t, 33> precincts{};                                          // PPy << 4 | PPx
};
struct Style {
    bool seen = false;
    std::uint32_t layers = 0, progressions = 1; // progressions: 1 plus the entries of POC markers
    std::vector<Coding> components;
};
struct Rectangle { std::uint64_t x0, y0, x1, y1; };
struct Tile { std::uint32_t parts = 0, declared = 0; };

std::uint64_t CeilDivide(std::uint64_t value, std::uint64_t divisor) { return (value + divisor - 1) / divisor; }
std::uint64_t CeilShift(std::uint64_t value, std::uint32_t shift) { return (value + ((std::uint64_t(1) << shift) - 1)) >> shift; }

// SPcod/SPcoc parameters starting at `at` of a marker segment.
Error ReadCoding(Bytes segment, std::size_t at, bool explicitPrecincts, Coding& coding) {
    if (segment.size() < at + 5) return Error::invalid_codestream;
    coding.levels = U8(segment, at);
    coding.blockWidth = U8(segment, at + 1) + 2;
    coding.blockHeight = U8(segment, at + 2) + 2;
    coding.style = U8(segment, at + 3);
    coding.transform = U8(segment, at + 4);
    if (coding.levels > 32 || coding.blockWidth > 10 || coding.blockHeight > 10 || coding.blockWidth + coding.blockHeight > 12)
        return Error::invalid_codestream;
    coding.precincts.fill(0xff);
    if (explicitPrecincts) {
        if (segment.size() < at + 5 + coding.levels + 1) return Error::invalid_codestream;
        for (std::uint32_t r = 0; r <= coding.levels; ++r) {
            const std::uint32_t value = U8(segment, at + 5 + r);
            if (r > 0 && ((value & 15) == 0 || (value >> 4) == 0)) return Error::invalid_codestream;
            coding.precincts[r] = static_cast<std::uint8_t>(value);
        }
    }
    return Error::none;
}
// segment: the marker segment body after its length field.
Error ReadStyle(std::uint32_t marker, Bytes segment, Style& style) {
    const std::size_t components = style.components.size();
    if (marker == COD) {
        if (segment.size() < 10) return Error::invalid_codestream;
        style.layers = Be16(segment, 2);
        if (style.layers == 0) return Error::invalid_codestream;
        Coding coding;
        const auto error = ReadCoding(segment, 5, (U8(segment, 0) & 1) != 0, coding);
        if (error != Error::none) return error;
        std::fill(style.components.begin(), style.components.end(), coding);
        style.seen = true;
        return Error::none;
    }
    if (marker == POC) { // seven bytes per entry, as Csiz is always below 257 here
        if (segment.empty() || segment.size() % 7) return Error::invalid_codestream;
        style.progressions += static_cast<std::uint32_t>(segment.size() / 7);
        // The library holds 32 progressions; more would be an error there.
        return style.progressions > 33 ? Error::invalid_codestream : Error::none;
    }
    // COC: one-byte component index, as Csiz is always below 257 here.
    if (segment.size() < 7) return Error::invalid_codestream;
    const std::uint32_t component = U8(segment, 0);
    if (component >= components) return Error::invalid_codestream;
    return ReadCoding(segment, 2, (U8(segment, 1) & 1) != 0, style.components[component]);
}

Rectangle TileArea(const Codestream& stream, std::uint32_t index) {
    const std::uint64_t p = index % stream.tilesX, q = index / stream.tilesX;
    return {std::max<std::uint64_t>(stream.tileX0 + p * stream.tileWidth, stream.x0), std::max<std::uint64_t>(stream.tileY0 + q * stream.tileHeight, stream.y0),
        std::min<std::uint64_t>(stream.tileX0 + (p + 1) * stream.tileWidth, stream.x1), std::min<std::uint64_t>(stream.tileY0 + (q + 1) * stream.tileHeight, stream.y1)};
}
bool HoldsSamples(const Codestream& stream, const Rectangle& tile) {
    for (const auto& component : stream.components)
        if (CeilDivide(tile.x1, component.dx) > CeilDivide(tile.x0, component.dx) && CeilDivide(tile.y1, component.dy) > CeilDivide(tile.y0, component.dy)) return true;
    return false;
}
struct Work { std::uint64_t blocks = 0, packets = 0, visits = 0; };
// Upper bound of what the codec allocates and visits for one tile.
Work TileWork(const Codestream& stream, const Style& style, const Rectangle& tile) {
    Work work;
    std::uint64_t mostPrecincts = 0, mostResolutions = 0;
    std::uint64_t stepX = ~std::uint64_t(0), stepY = stepX; // position-based progressions advance by the smallest precinct
    for (std::size_t c = 0; c < stream.components.size(); ++c) {
        const auto& component = stream.components[c];
        const auto& coding = style.components[c];
        const std::uint64_t x0 = CeilDivide(tile.x0, component.dx), y0 = CeilDivide(tile.y0, component.dy);
        const std::uint64_t x1 = CeilDivide(tile.x1, component.dx), y1 = CeilDivide(tile.y1, component.dy);
        mostResolutions = std::max<std::uint64_t>(mostResolutions, coding.levels + 1);
        for (std::uint32_t r = 0; r <= coding.levels; ++r) {
            const std::uint32_t shift = coding.levels - r;
            stepX = std::min(stepX, std::uint64_t(component.dx) << (shift + (coding.precincts[r] & 15)));
            stepY = std::min(stepY, std::uint64_t(component.dy) << (shift + (coding.precincts[r] >> 4)));
            const std::uint64_t rx0 = CeilShift(x0, shift), ry0 = CeilShift(y0, shift);
            const std::uint64_t rx1 = CeilShift(x1, shift), ry1 = CeilShift(y1, shift);
            if (rx1 <= rx0 || ry1 <= ry0) continue;
            const std::uint32_t px = coding.precincts[r] & 15, py = coding.precincts[r] >> 4;
            const std::uint64_t wide = CeilShift(rx1, px) - (rx0 >> px), high = CeilShift(ry1, py) - (ry0 >> py);
            const std::uint64_t precincts = wide * high; // each below 2^32
            mostPrecincts = std::max(mostPrecincts, precincts);
            const std::uint32_t band = r ? 1 : 0;
            const std::uint32_t bx = std::min(coding.blockWidth, px - (px ? band : 0)), by = std::min(coding.blockHeight, py - (py ? band : 0));
            const std::uint64_t columns = CeilShift(CeilShift(rx1 - rx0, band), bx) + 1, rows = CeilShift(CeilShift(ry1 - ry0, band), by) + 1;
            work.blocks += precincts * (band ? 3 : 1) + columns * rows * (band ? 3 : 1);
        }
    }
    work.packets = mostPrecincts * mostResolutions * stream.components.size() * style.layers;
    const std::uint64_t positions = ((tile.x1 - tile.x0) / stepX + 2) * ((tile.y1 - tile.y0) / stepY + 2);
    // Each position looks at every component and resolution, and each progression starts over.
    work.visits = positions * mostResolutions * stream.components.size() * style.progressions
        + std::min<std::uint64_t>(work.packets, 0xffffffffu) * style.progressions;
    return work;
}
Error ReadSize(Bytes segment, const Limits& limits, Codestream& out) {
    if (segment.size() < 36) return Error::invalid_codestream;
    out.x1 = Be32(segment, 2);
    out.y1 = Be32(segment, 6);
    out.x0 = Be32(segment, 10);
    out.y0 = Be32(segment, 14);
    out.tileWidth = Be32(segment, 18);
    out.tileHeight = Be32(segment, 22);
    out.tileX0 = Be32(segment, 26);
    out.tileY0 = Be32(segment, 30);
    const std::uint32_t count = Be16(segment, 34);
    if (count == 0 || segment.size() != 36 + std::size_t(count) * 3) return Error::invalid_codestream;
    if (out.x1 <= out.x0 || out.y1 <= out.y0 || out.tileWidth == 0 || out.tileHeight == 0) return Error::invalid_codestream;
    // The first tile must hold part of the image (15444-1, B.3).
    if (out.tileX0 > out.x0 || out.tileY0 > out.y0 || std::uint64_t(out.tileX0) + out.tileWidth <= out.x0
        || std::uint64_t(out.tileY0) + out.tileHeight <= out.y0) return Error::invalid_codestream;
    if (count > maximumComponents) return Error::component_limit;
    out.baseX = out.baseY = 255;
    for (std::uint32_t i = 0; i < count; ++i) {
        Component component;
        const std::uint32_t depth = U8(segment, 36 + i * 3);
        component.isSigned = (depth & 0x80) != 0;
        component.precision = (depth & 0x7f) + 1;
        component.dx = U8(segment, 37 + i * 3);
        component.dy = U8(segment, 38 + i * 3);
        if (component.precision > 38 || component.dx == 0 || component.dy == 0) return Error::invalid_codestream;
        if (component.precision > maximumPrecision) return Error::unsupported_bit_depth;
        out.baseX = std::min(out.baseX, component.dx);
        out.baseY = std::min(out.baseY, component.dy);
        out.components.push_back(component);
    }
    const auto extent = [](std::uint32_t from, std::uint32_t to, std::uint32_t step) {
        return static_cast<std::uint32_t>(CeilDivide(to, step) - CeilDivide(from, step));
    };
    out.width = extent(out.x0, out.x1, out.baseX);
    out.height = extent(out.y0, out.y1, out.baseY);
    if (out.width == 0 || out.height == 0) return Error::invalid_codestream;
    if (out.width > limits.maximumDimension || out.height > limits.maximumDimension) return Error::dimension_limit;
    if (std::uint64_t(out.width) * out.height > limits.maximumPixels) return Error::pixel_limit;
    for (auto& component : out.components) {
        component.x0 = static_cast<std::uint32_t>(CeilDivide(out.x0, component.dx));
        component.y0 = static_cast<std::uint32_t>(CeilDivide(out.y0, component.dy));
        component.width = extent(out.x0, out.x1, component.dx);
        component.height = extent(out.y0, out.y1, component.dy);
        if (component.width == 0 || component.height == 0) return Error::invalid_codestream;
    }
    const std::uint64_t tilesX = CeilDivide(std::uint64_t(out.x1) - out.tileX0, out.tileWidth);
    const std::uint64_t tilesY = CeilDivide(std::uint64_t(out.y1) - out.tileY0, out.tileHeight);
    if (tilesX > 65535 || tilesY > 65535 || tilesX * tilesY > 65535) return Error::invalid_codestream;
    if (tilesX * tilesY > limits.maximumTiles) return Error::complexity_limit;
    out.tilesX = static_cast<std::uint32_t>(tilesX);
    out.tilesY = static_cast<std::uint32_t>(tilesY);
    return Error::none;
}
} // namespace

bool IsCodestream(Bytes b) noexcept { return b.size() >= 4 && Be32(b, 0) == ((SOC << 16) | SIZ); }

Error Inspect(Bytes bytes, const Limits& limits, Codestream& out) {
    if (bytes.size() < 2) return Error::truncated;
    if (Be16(bytes, 0) != SOC) return Error::invalid_codestream;
    // Reads the marker at `at`; `body` is its segment after the length field.
    std::size_t at = 2;
    const auto segment = [&](std::size_t end, std::uint32_t& marker, Bytes& body) {
        if (end - at < 2) return Error::truncated;
        marker = Be16(bytes, at);
        at += 2;
        body = {};
        if (marker < 0xff01) return Error::invalid_codestream;
        if ((marker >= 0xff30 && marker <= 0xff3f) || marker == SOD || marker == EOC || marker == SOC) return Error::none;
        if (end - at < 2) return Error::truncated;
        const std::size_t length = Be16(bytes, at);
        if (length < 2) return Error::invalid_codestream;
        if (end - at < length) return Error::truncated;
        body = bytes.subspan(at + 2, length - 2);
        at += length;
        return Error::none;
    };
    std::uint32_t marker = 0;
    Bytes body;
    auto error = segment(bytes.size(), marker, body);
    if (error != Error::none) return error;
    if (marker != SIZ) return Error::invalid_codestream;
    error = ReadSize(body, limits, out);
    if (error != Error::none) return error;

    Style main;
    main.components.resize(out.components.size());
    for (;;) {
        error = segment(bytes.size(), marker, body);
        if (error != Error::none) return error;
        if (marker == SOT) break;
        if (marker == EOC) return Error::missing_tiles;
        if (marker == SOD || marker == SOC || marker == SIZ) return Error::invalid_codestream;
        if (marker == CAP && body.size() >= 4 && (Be32(body, 0) & 0x00020000u)) out.highThroughput = true;
        if (marker == COD || marker == COC || marker == POC) {
            if (marker != COD && !main.seen) return Error::invalid_codestream;
            error = ReadStyle(marker, body, main);
            if (error != Error::none) return error;
        }
    }
    if (!main.seen) return Error::invalid_codestream;
    out.layers = main.layers;
    out.resolutions = main.components[0].levels + 1;
    out.reversible = main.components[0].transform == 1;

    std::vector<Tile> tiles(std::size_t(out.tilesX) * out.tilesY);
    std::map<std::uint32_t, Style> styles; // tiles whose headers override the main header
    std::uint64_t packets = 0, visits = 0;
    for (;;) {
        // `at` is just past an SOT segment held in `body`.
        if (body.size() != 8) return Error::invalid_codestream;
        const std::size_t start = at - 12;
        const std::uint32_t index = Be16(body, 0), length = Be32(body, 2), part = U8(body, 6), declared = U8(body, 7);
        if (index >= tiles.size()) return Error::invalid_codestream;
        std::size_t end = 0;
        if (length == 0) { // last tile-part: it runs to the end-of-codestream marker
            end = bytes.size();
            while (end >= at + 2 && Be16(bytes, end - 2) != EOC) --end;
            if (end < at + 2) return Error::truncated;
            end -= 2;
        } else {
            if (length < 14) return Error::invalid_codestream;
            if (length > bytes.size() - start) return Error::truncated;
            end = start + length;
        }
        auto& tile = tiles[index];
        const bool first = tile.parts == 0;
        if (part != tile.parts) return Error::invalid_codestream;
        ++tile.parts;
        ++out.tileParts;
        if (declared) {
            if (tile.declared && tile.declared != declared) return Error::invalid_codestream;
            tile.declared = declared;
            if (part >= declared) out.offByOneTilePartCount = true;
        }
        Style* style = &main;
        if (const auto it = styles.find(index); it != styles.end()) style = &it->second;
        bool changed = false;
        for (;;) {
            error = segment(end, marker, body);
            if (error != Error::none) return error == Error::truncated ? Error::invalid_codestream : error;
            if (marker == SOD) break;
            if (marker == SOT || marker == EOC || marker == SOC || marker == SIZ) return Error::invalid_codestream;
            if (marker == COD || marker == COC || marker == POC) {
                // Only the first tile-part should carry these, but writers repeat them.
                if (style == &main) style = &styles.emplace(index, main).first->second;
                changed = true;
                error = ReadStyle(marker, body, *style);
                if (error != Error::none) return error;
            }
        }
        if (first || changed) {
            const auto work = TileWork(out, *style, TileArea(out, index));
            packets += work.packets;
            visits += work.visits;
            if (work.blocks > limits.maximumBlocksPerTile || packets > limits.maximumPackets || visits > limits.maximumPacketVisits) return Error::complexity_limit;
        }
        at = end;
        if (at == bytes.size()) { out.missingEndMarker = true; break; }
        error = segment(bytes.size(), marker, body);
        if (error != Error::none) return error;
        if (marker == EOC) break;
        if (marker != SOT) return Error::invalid_codestream;
    }
    for (std::uint32_t index = 0; index < tiles.size(); ++index) {
        const auto& tile = tiles[index];
        if (tile.parts < tile.declared) return Error::truncated;
        out.openTilePartCount = out.openTilePartCount || (tile.parts && !tile.declared);
        // A tile that covers no sample of any component may be left out.
        if (tile.parts == 0 && HoldsSamples(out, TileArea(out, index))) return Error::missing_tiles;
    }
    out.length = at;
    return Error::none;
}
} // namespace arken::fmt::jp2::detail
