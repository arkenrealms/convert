#include "internal.hpp"

namespace arken::fmt::jp2::detail {
namespace {
constexpr std::uint32_t Tag(const char (&text)[5]) {
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) value = (value << 8) | static_cast<unsigned char>(text[i]);
    return value;
}
struct Box {
    std::uint32_t type = 0;
    Bytes body;
    bool clamped = false; // declared longer than the enclosing data
};
enum class Next { box, end, malformed };
// Reads the box at `at` and advances past it.
Next ReadBox(Bytes bytes, std::size_t& at, Box& box) {
    if (at == bytes.size()) return Next::end;
    const std::size_t left = bytes.size() - at;
    if (left < 8) return Next::malformed;
    std::uint64_t length = Be32(bytes, at);
    box.type = Be32(bytes, at + 4);
    std::size_t header = 8;
    if (length == 1) {
        if (left < 16) return Next::malformed;
        length = (std::uint64_t(Be32(bytes, at + 8)) << 32) | Be32(bytes, at + 12);
        header = 16;
    } else if (length == 0) length = left;
    if (length < header) return Next::malformed;
    box.clamped = length > left;
    if (box.clamped) length = left;
    box.body = bytes.subspan(at + header, static_cast<std::size_t>(length) - header);
    at += static_cast<std::size_t>(length);
    return Next::box;
}
std::int32_t Extend(std::uint32_t value, std::uint32_t precision, bool isSigned) {
    const std::uint32_t mask = (1u << precision) - 1; // precision <= 16
    value &= mask;
    if (isSigned && (value >> (precision - 1))) return static_cast<std::int32_t>(value) - static_cast<std::int32_t>(mask) - 1;
    return static_cast<std::int32_t>(value);
}
Error ReadPalette(Bytes body, File& file) {
    if (file.palette) return Error::invalid_palette;
    if (body.size() < 3) return Error::invalid_palette;
    Palette palette;
    palette.entries = Be16(body, 0);
    const std::uint32_t columns = U8(body, 2);
    if (palette.entries == 0 || palette.entries > 1024 || columns == 0 || body.size() < 3 + std::size_t(columns)) return Error::invalid_palette;
    std::size_t rowBytes = 0;
    for (std::uint32_t c = 0; c < columns; ++c) {
        const std::uint32_t depth = U8(body, 3 + c), precision = (depth & 0x7f) + 1;
        if (precision > maximumPrecision) return precision > 38 ? Error::invalid_palette : Error::unsupported_bit_depth;
        palette.precision.push_back(static_cast<std::uint8_t>(precision));
        palette.isSigned.push_back((depth & 0x80) != 0);
        rowBytes += (precision + 7) / 8;
    }
    std::size_t at = 3 + columns;
    if ((body.size() - at) / rowBytes < palette.entries) return Error::invalid_palette;
    // Some writers declare the index depth for columns that hold full bytes. Entries beyond
    // the declared depth give that away; such a column is read at its stored width.
    std::size_t scan = at;
    for (std::uint32_t e = 0; e < palette.entries; ++e)
        for (std::uint32_t c = 0; c < columns; ++c) {
            const bool wide = palette.precision[c] > 8;
            const std::uint32_t value = wide ? Be16(body, scan) : U8(body, scan);
            scan += wide ? 2 : 1;
            if (palette.isSigned[c] || (value >> palette.precision[c]) == 0) continue;
            palette.precision[c] = wide ? 16 : 8;
            palette.depthCorrected = true;
        }
    palette.values.reserve(std::size_t(palette.entries) * columns);
    for (std::uint32_t e = 0; e < palette.entries; ++e)
        for (std::uint32_t c = 0; c < columns; ++c) {
            const bool wide = palette.precision[c] > 8;
            palette.values.push_back(Extend(wide ? Be16(body, at) : U8(body, at), palette.precision[c], palette.isSigned[c]));
            at += wide ? 2 : 1;
        }
    file.palette = std::move(palette);
    return Error::none;
}
// Children of jp2h, and of the JPX codestream (jpch), layer (jplh) and colour group (cgrp)
// superboxes, which hold the same boxes. The nesting is fixed, so the depth is at most two.
Error ReadHeader(Bytes bytes, File& file, bool top) {
    std::size_t at = 0;
    Box box;
    for (;;) {
        const auto next = ReadBox(bytes, at, box);
        if (next == Next::end) return Error::none;
        if (next == Next::malformed || box.clamped) return Error::invalid_container;
        const Bytes body = box.body;
        switch (box.type) {
        case Tag("ihdr"):
            if (body.size() != 14) return Error::invalid_container;
            if (file.hasHeader && (file.headerHeight != Be32(body, 0) || file.headerWidth != Be32(body, 4) || file.headerComponents != Be16(body, 8)))
                return Error::invalid_container;
            file.hasHeader = true;
            file.headerHeight = Be32(body, 0);
            file.headerWidth = Be32(body, 4);
            file.headerComponents = Be16(body, 8);
            if (U8(body, 11) != 7) return Error::unsupported_compression;
            break;
        case Tag("bpcc"): break; // the codestream states every precision itself
        case Tag("colr"): {
            if (body.size() < 3) return Error::invalid_container;
            ColourSpecification colour;
            colour.method = U8(body, 0);
            if (colour.method == 1) {
                if (body.size() < 7) return Error::invalid_container;
                colour.enumerated = Be32(body, 3);
            } else if (colour.method == 2 || colour.method == 3) colour.icc = body.subspan(3);
            file.colours.push_back(colour);
            break;
        }
        case Tag("pclr"): {
            const auto error = ReadPalette(body, file);
            if (error != Error::none) return error;
            break;
        }
        case Tag("cmap"):
            if (!file.mapping.empty() || body.empty() || body.size() % 4 || body.size() / 4 > 255) return Error::invalid_palette;
            for (std::size_t i = 0; i < body.size(); i += 4) {
                if (U8(body, i + 2) > 1) return Error::invalid_palette;
                file.mapping.push_back({Be16(body, i), U8(body, i + 2) == 1, U8(body, i + 3)});
            }
            break;
        case Tag("cdef"): {
            if (!file.definitions.empty() || body.size() < 8) return Error::invalid_channel_definition;
            const std::uint32_t count = Be16(body, 0);
            if (count == 0 || count > 255 || body.size() < 2 + std::size_t(count) * 6) return Error::invalid_channel_definition;
            for (std::uint32_t i = 0; i < count; ++i)
                file.definitions.push_back({Be16(body, 2 + i * 6), Be16(body, 4 + i * 6), Be16(body, 6 + i * 6)});
            break;
        }
        case Tag("cgrp"):
            if (top) {
                const auto error = ReadHeader(body, file, false);
                if (error != Error::none) return error;
                break;
            }
            return Error::invalid_container;
        default: ++file.metadataBoxes; break; // res, lbl, opct, creg, ...
        }
    }
}
constexpr std::uint32_t signature = 0x0d0a870a;
} // namespace

bool IsContainer(Bytes b) noexcept {
    return b.size() >= 12 && Be32(b, 0) == 12 && Be32(b, 4) == Tag("jP  ") && Be32(b, 8) == signature;
}
std::uint32_t Brand(Bytes b) noexcept {
    return IsContainer(b) && b.size() >= 24 && Be32(b, 16) == Tag("ftyp") ? Be32(b, 20) : 0;
}

Error ParseFile(Bytes bytes, File& file) {
    if (IsCodestream(bytes)) {
        file.codestream = bytes;
        return Error::none;
    }
    if (!IsContainer(bytes)) {
        // A prefix of either signature is a cut file, not another format.
        constexpr std::uint8_t box[12] = {0, 0, 0, 12, 'j', 'P', ' ', ' ', 0x0d, 0x0a, 0x87, 0x0a}, raw[4] = {0xff, 0x4f, 0xff, 0x51};
        const auto prefix = [&](std::span<const std::uint8_t> magic) {
            if (bytes.size() >= magic.size()) return false;
            for (std::size_t i = 0; i < bytes.size(); ++i)
                if (U8(bytes, i) != magic[i]) return false;
            return true;
        };
        return prefix(box) || prefix(raw) ? Error::truncated : Error::wrong_magic;
    }
    std::size_t at = 12;
    Box box;
    auto next = ReadBox(bytes, at, box);
    if (next != Next::box || box.clamped) return Error::truncated;
    if (box.type != Tag("ftyp") || box.body.size() < 8) return Error::invalid_container;
    const std::uint32_t brand = Be32(box.body, 0);
    file.container = brand == Tag("jpx ") ? Container::jpx : brand == Tag("jph ") ? Container::jph : Container::jp2;
    bool found = false, fragments = false;
    for (;;) {
        const std::size_t start = at;
        next = ReadBox(bytes, at, box);
        if (next == Next::end) break;
        if (next == Next::malformed) {
            if (!found) return bytes.size() - start < 16 ? Error::truncated : Error::invalid_container;
            file.trailingBytes = bytes.size() - start;
            break;
        }
        if (box.clamped && box.type != Tag("jp2c")) {
            if (!found) return Error::truncated;
            // Bytes after the codestream that are not a complete box.
            file.trailingBytes = bytes.size() - start;
            break;
        }
        switch (box.type) {
        case Tag("jp2c"):
            if (found) {
                ++file.extraCodestreams;
                break;
            }
            found = true;
            file.codestream = box.body;
            file.lengthClamped = box.clamped;
            file.lengthStated = !box.clamped && Be32(bytes, start) != 0;
            break;
        case Tag("jp2h"): case Tag("jpch"): case Tag("jplh"): {
            if (box.type == Tag("jplh")) ++file.compositingLayers;
            const auto error = ReadHeader(box.body, file, true);
            if (error != Error::none) return error;
            break;
        }
        case Tag("comp"): return Error::unsupported_composition;
        case Tag("ftbl"): case Tag("flst"): fragments = true; break;
        case Tag("rreq"): break; // reader requirements: judged by what the file holds
        default: ++file.metadataBoxes; break;
        }
    }
    if (!found) return fragments ? Error::fragmented_codestream : Error::missing_codestream;
    if (file.container == Container::jpx) {
        if (file.extraCodestreams || fragments) return Error::multiple_codestreams;
        if (file.compositingLayers > 1) return Error::unsupported_composition;
    }
    return Error::none;
}
} // namespace arken::fmt::jp2::detail
