#pragma once
#include "arken_fmt_pdf_v1/pdf.hpp"
#include <map>
#include <string>
#include <vector>

namespace arken::fmt::pdf::detail {
// One shown glyph in device space (origin top left, y down, unrotated reading position).
struct Glyph {
    double x = 0, y = 0;       // origin
    double dx = 0, dy = 0;     // advance to the next origin, with character but without word spacing
    float ux = 1, uy = 0;      // unit writing direction
    float size = 0;            // glyph height
    std::uint32_t textAt = 0, textSize = 0; // bytes in PageText::text
    bool bold = false, italic = false, vertical = false;
    bool spaceBefore = false, spaceAfter = false; // a visible space adjoins on that side, along the writing direction
};
struct Link { double x0, y0, x1, y1; std::string target; };
struct PageText {
    std::vector<Glyph> glyphs;
    std::string text;
    std::vector<Link> links;
};
class Layout {
public:
    Layout(const DecodeOptions& options, const Limits& limits, Statistics& statistics)
        : options_(options), limits_(limits), statistics_(statistics) {}
    void page(const PageText&);
    [[nodiscard]] arken::document::v1::Document finish();

private:
    struct Paragraph { std::vector<arken::document::v1::Run> runs; double size = 0; std::uint64_t characters = 0; unsigned lines = 0; bool breakBefore = false; };
    struct Unit; struct Fragment;
    void group(const PageText&, std::vector<std::uint32_t>& glyphs);
    void emit(std::vector<std::vector<Fragment*>>& rows, double left, double right);
    const DecodeOptions& options_;
    const Limits& limits_;
    Statistics& statistics_;
    std::vector<Paragraph> paragraphs_;
    std::map<int, std::uint64_t> sizes_; // half points -> characters
    std::uint64_t textBytes_ = 0;
    std::uint64_t breaks_ = 0;
    bool pendingBreak_ = false;
};
} // namespace arken::fmt::pdf::detail
