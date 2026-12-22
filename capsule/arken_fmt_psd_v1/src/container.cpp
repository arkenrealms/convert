#include "container.hpp"
#include <algorithm>
#include <bit>

namespace arken::fmt::psd::detail {
namespace {
constexpr std::uint32_t Tag(const char (&text)[5]) {
    return (std::uint32_t(std::uint8_t(text[0])) << 24) | (std::uint32_t(std::uint8_t(text[1])) << 16)
         | (std::uint32_t(std::uint8_t(text[2])) << 8) | std::uint8_t(text[3]);
}
// Cursor over a range; every read is checked first.
struct Cursor {
    Bytes bytes;
    std::size_t at = 0;
    [[nodiscard]] std::size_t left() const { return bytes.size() - at; }
    // A section whose length is stored in `width` (4 or 8) bytes.
    [[nodiscard]] bool section(unsigned width, Bytes& out) {
        if (left() < width) return false;
        const std::uint64_t length = width == 8 ? Be64(bytes, at) : Be32(bytes, at);
        if (length > left() - width) return false;
        out = bytes.subspan(at + width, static_cast<std::size_t>(length));
        at += width + static_cast<std::size_t>(length);
        return true;
    }
};
bool AllZero(Bytes bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::byte b) { return b == std::byte{0}; });
}
// Alpha channel display records: colour space, four components, opacity, kind.
void ReadChannelKinds(Bytes data, std::size_t stride, Document& out) {
    out.spot.clear();
    for (std::size_t at = 0; data.size() - at >= 13 && out.spot.size() < 56; at += std::min(stride, data.size() - at))
        out.spot.push_back(U8(data, at + 12) == 2);
}
Error ReadResources(Bytes section, Document& out) {
    Cursor cursor{section};
    bool modernKinds = false;
    while (cursor.left()) {
        if (cursor.left() < 12) {
            if (AllZero(section.subspan(cursor.at))) break;
            return Error::invalid_resources;
        }
        const auto signature = Be32(section, cursor.at);
        if (signature != Tag("8BIM") && signature != Tag("MeSa") && signature != Tag("AgHg") && signature != Tag("PHUT")
            && signature != Tag("DCSR"))
            return Error::invalid_resources;
        const auto id = Be16(section, cursor.at + 4);
        const std::size_t name = (std::size_t(U8(section, cursor.at + 6)) + 2) & ~std::size_t{1}; // Pascal string, even
        cursor.at += 6;
        if (cursor.left() < name) return Error::invalid_resources;
        cursor.at += name;
        Bytes data;
        if (!cursor.section(4, data)) return Error::invalid_resources;
        if ((data.size() & 1) && cursor.left()) ++cursor.at;
        if (signature != Tag("8BIM")) continue;
        switch (id) {
            case 1039: out.profile = data; break;
            case 1047:
                if (data.size() >= 2) out.transparentIndex = Be16(data, 0);
                break;
            case 1057:
                if (data.size() >= 5) out.compositeDeclared = U8(data, 4) != 0;
                break;
            case 1007:
                if (!modernKinds) ReadChannelKinds(data, 14, out);
                break;
            case 1077:
                if (data.size() >= 4) {
                    modernKinds = true;
                    ReadChannelKinds(data.subspan(4), 13, out);
                }
                break;
            case 1028: case 1058: case 1059: case 1060:
                if (!data.empty()) ++out.metadataBlocks;
                break;
            case 1064: // version, then the ratio as a double
                if (data.size() >= 12) out.squarePixels = Be64(data, 4) == std::bit_cast<std::uint64_t>(1.0);
                break;
            default:
                if ((id == 1025 || (id >= 2000 && id <= 2997)) && !data.empty()) ++out.paths;
                break;
        }
    }
    return Error::none;
}
// Tagged blocks whose length is 8 bytes in a PSB.
bool WideLength(std::uint32_t key) {
    static constexpr std::uint32_t keys[] = {Tag("LMsk"), Tag("Lr16"), Tag("Lr32"), Tag("Layr"), Tag("Mt16"),
        Tag("Mt32"), Tag("Mtrn"), Tag("Alph"), Tag("FMsk"), Tag("lnk2"), Tag("lnkE"), Tag("lnkD"), Tag("lnk3"),
        Tag("FEid"), Tag("FXid"), Tag("PxSD"), Tag("extn"), Tag("cinf"), Tag("pths"), Tag("lnkF")};
    return std::find(std::begin(keys), std::end(keys), key) != std::end(keys);
}
void CountLayers(Bytes layerInfo, Document& out) {
    if (layerInfo.size() < 2) return;
    const auto stored = static_cast<std::int32_t>(Be16(layerInfo, 0));
    const std::int32_t count = stored >= 0x8000 ? stored - 0x10000 : stored;
    if (count < 0) out.mergedTransparency = true; // "the first alpha channel contains the transparency data"
    out.layers = std::max(out.layers, static_cast<std::uint32_t>(count < 0 ? -count : count));
}
// The section's contents are never needed for the pixels, so a part that cannot be followed
// ends the scan and is reported; it does not fail the document.
void ScanLayerSection(Bytes section, Document& out) {
    const unsigned width = out.version == 2 ? 8 : 4;
    if (section.empty()) return;
    Cursor cursor{section};
    Bytes part;
    if (!cursor.section(width, part)) { out.layerCountKnown = false; return; }
    CountLayers(part, out);
    if (!cursor.left()) return;
    if (!cursor.section(4, part)) { out.layerCountKnown = AllZero(section.subspan(cursor.at)); return; } // global mask
    while (cursor.left() >= 12) {
        // Blocks are padded to 4 bytes in most writers and to 2 or 1 in others.
        unsigned skipped = 0;
        const auto isBlock = [&] {
            const auto signature = Be32(section, cursor.at);
            return signature == Tag("8BIM") || signature == Tag("8B64");
        };
        while (skipped < 3 && cursor.left() > 12 && !isBlock()) {
            ++cursor.at;
            ++skipped;
        }
        if (!isBlock()) { out.layerCountKnown = out.layers != 0 || AllZero(section.subspan(cursor.at)); return; }
        const auto key = Be32(section, cursor.at + 4);
        cursor.at += 8;
        if (!cursor.section(out.version == 2 && WideLength(key) ? 8 : 4, part)) {
            out.layerCountKnown = out.layers != 0;
            return;
        }
        if (key == Tag("Lr16") || key == Tag("Lr32") || key == Tag("Layr")) CountLayers(part, out);
        if (key == Tag("Mtrn") || key == Tag("Mt16") || key == Tag("Mt32")) out.mergedTransparency = true;
    }
}
}

Error ReadDocument(Bytes source, const Limits& limits, Document& out) {
    if (source.size() > limits.maximumSourceBytes) return Error::source_limit;
    if (source.size() < 4) return Error::truncated;
    if (Be32(source, 0) != Tag("8BPS")) return Error::wrong_magic;
    if (source.size() < 26) return Error::truncated;
    out.version = Be16(source, 4);
    if (out.version != 1 && out.version != 2) return Error::unsupported_version;
    out.channels = Be16(source, 12);
    out.height = Be32(source, 14);
    out.width = Be32(source, 18);
    out.depth = Be16(source, 22);
    const auto mode = Be16(source, 24);
    // Bytes 6..11 are reserved. Old writers fill them with spaces, so they are not checked.
    if (out.channels < 1 || out.channels > 56 || !out.width || !out.height) return Error::invalid_header;
    if (out.depth != 1 && out.depth != 8 && out.depth != 16 && out.depth != 32) return Error::invalid_header;
    out.mode = static_cast<Mode>(mode);
    bool depthAdmitted = false;
    switch (out.mode) {
        case Mode::bitmap: out.colourChannels = 1; depthAdmitted = out.depth == 1; break;
        case Mode::indexed: out.colourChannels = 1; depthAdmitted = out.depth == 8; break;
        case Mode::gray: out.colourChannels = 1; depthAdmitted = out.depth >= 8; break;
        case Mode::duotone: out.colourChannels = 1; depthAdmitted = out.depth == 8 || out.depth == 16; break;
        case Mode::rgb: out.colourChannels = 3; depthAdmitted = out.depth >= 8; break;
        case Mode::cmyk: out.colourChannels = 4; depthAdmitted = out.depth == 8 || out.depth == 16; break;
        case Mode::lab: out.colourChannels = 3; depthAdmitted = out.depth == 8 || out.depth == 16; break;
        case Mode::multichannel: return Error::unsupported_mode;
        default: return Error::unsupported_mode;
    }
    if (!depthAdmitted) return Error::unsupported_depth;
    if (out.channels < out.colourChannels) return Error::invalid_header;
    const std::uint32_t formatLimit = out.version == 1 ? 30'000 : 300'000;
    const auto dimensionLimit = std::min(formatLimit, limits.maximumDimension);
    if (out.width > dimensionLimit || out.height > dimensionLimit) return Error::dimension_limit;
    if (std::uint64_t(out.width) * out.height > limits.maximumPixels) return Error::pixel_limit;

    Cursor cursor{source, 26};
    Bytes section;
    if (!cursor.section(4, section)) return Error::truncated;
    if (out.mode == Mode::indexed) {
        if (section.size() != 768) return Error::invalid_palette;
        out.palette = section;
    }
    if (!cursor.section(4, section)) return Error::truncated;
    if (const auto error = ReadResources(section, out); error != Error::none) return error;
    if (!cursor.section(out.version == 2 ? 8 : 4, section)) return Error::truncated;
    ScanLayerSection(section, out);
    out.composite = source.subspan(cursor.at);
    return Error::none;
}
} // namespace arken::fmt::psd::detail
