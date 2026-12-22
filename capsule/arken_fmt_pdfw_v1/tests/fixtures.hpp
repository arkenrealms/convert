#pragma once
#include "arken_fmt_pdfw_v1/pdfw.hpp"
#include <cstdio>
#include <stdexcept>
#include <string>

// Shared by the in-process checks and the external-tool oracle.
namespace fixtures {
namespace pdfw = arken::fmt::pdfw;
namespace model = arken::document::v1;
using arken::image::v1::Image;
using model::Block;
using model::BlockKind;
using model::Document;
using model::Run;

inline unsigned checks = 0;
inline void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
struct Random {
    std::uint64_t state;
    std::uint32_t operator()(std::uint32_t bound) {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<std::uint32_t>((state >> 33) % bound);
    }
};
inline Block Make(BlockKind kind, std::string text, std::uint8_t level = 0, bool ordered = false) {
    Block block;
    block.kind = kind;
    block.level = level;
    block.ordered = ordered;
    if (!text.empty()) block.runs.push_back({std::move(text), "", false, false});
    return block;
}
inline Block Table(std::initializer_list<std::initializer_list<const char*>> rows) {
    Block block;
    block.kind = BlockKind::table;
    for (const auto& row : rows) {
        model::Row cells;
        for (const auto* text : row) cells.push_back({Run{text, "", false, false}});
        block.rows.push_back(cells);
    }
    return block;
}
inline std::string Words(int count, std::uint64_t seed) {
    static constexpr const char* vocabulary[] = {"the", "quick", "brown", "fox", "jumps", "over", "a", "lazy", "dog", "while", "measuring",
        "typographic", "widths", "of", "every", "single", "glyph", "carefully", "and", "without", "hurry", "(really)", "back\\slash", "50%"};
    Random random{seed};
    std::string out;
    for (int i = 0; i < count; ++i) out += (i ? " " : "") + std::string(vocabulary[random(24)]);
    return out;
}
inline Document Everything() {
    Document d;
    auto& b = d.blocks;
    b.push_back(Make(BlockKind::heading, "Annual report", 1));
    Block styled = Make(BlockKind::paragraph, "Plain text, then ");
    styled.runs.push_back({"bold", "", true, false});
    styled.runs.push_back({", ", "", false, false});
    styled.runs.push_back({"italic", "", false, true});
    styled.runs.push_back({" and ", "", false, false});
    styled.runs.push_back({"both", "", true, true});
    styled.runs.push_back({" with a ", "", false, false});
    styled.runs.push_back({"link to the site", "https://example.com/a(b)?q=caf\xC3\xA9 x", false, false});
    styled.runs.push_back({".", "", false, false});
    b.push_back(styled);
    b.push_back(Make(BlockKind::heading, "Findings", 2));
    b.push_back(Make(BlockKind::paragraph, Words(180, 7)));
    b.push_back(Make(BlockKind::list_item, "First bullet", 0));
    b.push_back(Make(BlockKind::list_item, "Nested bullet " + Words(30, 3), 1));
    b.push_back(Make(BlockKind::list_item, "Second bullet", 0));
    b.push_back(Make(BlockKind::list_item, "One", 0, true));
    b.push_back(Make(BlockKind::list_item, "Two", 0, true));
    b.push_back(Make(BlockKind::list_item, "Inner one", 1, true));
    b.push_back(Make(BlockKind::list_item, "Three", 0, true));
    b.push_back(Make(BlockKind::block_quote, "Quoted " + Words(40, 9)));
    b.push_back(Make(BlockKind::block_quote, "Second quoted paragraph"));
    b.push_back(Make(BlockKind::thematic_break, ""));
    auto code = Make(BlockKind::code_block, "int main() {\n    return 0; // (ok) \\n\n}\n");
    code.language = "cpp";
    b.push_back(code);
    b.push_back(Make(BlockKind::heading, "Numbers", 2));
    b.push_back(Table({{"Region", "Units", "Share"}, {"North", "1200", "40%"}, {"South", "1800", "60%"}}));
    b.push_back(Make(BlockKind::paragraph, "Closing words after the table."));
    return d;
}
inline Document International() {
    Document d;
    auto& b = d.blocks;
    b.push_back(Make(BlockKind::heading, "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 world", 1));                 // Привет
    b.push_back(Make(BlockKind::paragraph, "caf\xC3\xA9 na\xC3\xAFve \xE2\x82\xAC" "100 \xE2\x80\x9Cquoted\xE2\x80\x9D \xE2\x80\x94 dash")); // WinAnsi only
    b.push_back(Make(BlockKind::paragraph, "\xCE\x91\xCE\xB8\xCE\xAE\xCE\xBD\xCE\xB1 and Krak\xC3\xB3w \xC5\x81\xC3\xB3" "d\xC5\xBA \xE2\x86\x92 x \xE2\x89\xA4 y")); // Αθήνα, Łódź, arrows
    b.push_back(Make(BlockKind::paragraph, "astral \xF0\x9D\x94\xB8 letter"));  // U+1D538, outside the BMP
    b.push_back(Make(BlockKind::code_block, "\xE2\x94\x8C\xE2\x94\x80\xE2\x94\x90 box"));
    return d;
}
inline Image Picture(std::uint32_t width, std::uint32_t height, int kind, std::uint64_t seed = 5) { // 0 gray, 1 colour, 2 colour + alpha, 3 gray + alpha
    Image image;
    image.width = width;
    image.height = height;
    image.rgba8.reserve(std::size_t{width} * height * 4);
    Random random{seed};
    for (std::uint32_t y = 0; y < height; ++y)
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto base = static_cast<std::uint8_t>(x * 3 + y * 5 + (y > height / 2 ? random(256) : 0));
            const bool colour = kind == 1 || kind == 2;
            image.rgba8.push_back(base);
            image.rgba8.push_back(colour ? static_cast<std::uint8_t>(base * 3 + x) : base);
            image.rgba8.push_back(colour ? static_cast<std::uint8_t>(random(256)) : base);
            image.rgba8.push_back(kind >= 2 ? static_cast<std::uint8_t>(x * 7 + y) : std::uint8_t{255});
        }
    return image;
}
inline pdfw::Result WriteImage(const Image& image, const pdfw::ImageOptions& options = {}, const pdfw::Limits& limits = {}) {
    const Image* const list[] = {&image};
    return pdfw::WriteImages(list, options, limits);
}
inline std::string String(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
} // namespace fixtures
