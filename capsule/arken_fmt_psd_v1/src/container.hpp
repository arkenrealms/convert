#pragma once
#include "arken_fmt_psd_v1/psd.hpp"

// The parts of the file before the pixels: header, colour mode data, image resources and
// the layer section, which is read only for its layer count and merged-transparency marks.
namespace arken::fmt::psd::detail {
using Bytes = std::span<const std::byte>;
inline std::uint8_t U8(Bytes b, std::size_t p) { return std::to_integer<std::uint8_t>(b[p]); }
inline std::uint32_t Be16(Bytes b, std::size_t p) { return (std::uint32_t(U8(b, p)) << 8) | U8(b, p + 1); }
inline std::uint32_t Be32(Bytes b, std::size_t p) { return (Be16(b, p) << 16) | Be16(b, p + 2); }
inline std::uint64_t Be64(Bytes b, std::size_t p) { return (std::uint64_t(Be32(b, p)) << 32) | Be32(b, p + 4); }

struct Document {
    std::uint32_t version = 0, channels = 0, width = 0, height = 0, depth = 0;
    Mode mode = Mode::rgb;
    std::uint32_t colourChannels = 0;       // channels the mode itself needs
    Bytes palette;                          // indexed: 768 bytes, planar
    Bytes profile;                          // resource 1039
    std::optional<std::uint32_t> transparentIndex; // resource 1047, indexed only
    bool compositeDeclared = true;          // resource 1057
    std::uint32_t metadataBlocks = 0;       // resources 1028, 1058, 1059 and 1060
    std::uint32_t paths = 0;                // resources 2000 to 2997 and 1025
    bool squarePixels = true;               // resource 1064
    std::vector<bool> spot;                 // resources 1077/1007, one per extra channel described
    std::uint32_t layers = 0;
    bool layerCountKnown = true;
    bool mergedTransparency = false;        // the first extra channel is the composite's own alpha
    Bytes composite;                        // compression word onwards; may be empty
};
[[nodiscard]] Error ReadDocument(Bytes, const Limits&, Document&);
} // namespace arken::fmt::psd::detail
