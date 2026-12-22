#pragma once
#include <cstddef>
#include <vector>

// "font" model: one or more sfnt faces (TrueType or OpenType/CFF font files as raw
// sfnt bytes). TTF/OTF hold one face; TTC/OTC, and WOFF2 collections, hold several.
namespace arken::file_conversion::v1::models {
struct FontFace {
    std::vector<std::byte> sfnt; // complete, structurally validated sfnt: table directory + tables, 4-byte aligned
};
struct FontCollection {
    std::vector<FontFace> faces; // at least one
};
} // namespace arken::file_conversion::v1::models
