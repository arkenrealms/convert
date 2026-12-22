#pragma once
#include "arken_fmt_pdf_v1/object.hpp"
#include <array>

namespace arken::fmt::pdf::detail {
// ToUnicode and embedded encoding CMaps: codespace ranges, bfchar/bfrange, cidchar/cidrange.
class CMap {
public:
    void parse(std::string_view data);
    void finish(); // sorts; call once after parse
    [[nodiscard]] bool text(std::uint32_t code, std::string& out) const; // UTF-8; false when unmapped. An empty text is a mapping: another glyph of the cluster carries it
    [[nodiscard]] std::optional<std::uint32_t> cid(std::uint32_t code) const;
    // Length of the code at the start of `data` (1..4), 0 when no codespace range is declared.
    [[nodiscard]] unsigned codeLength(std::string_view data) const;
    [[nodiscard]] bool hasCodespace() const noexcept { return !spaces_.empty(); }
    [[nodiscard]] std::size_t codespaces() const noexcept { return spaces_.size(); }
    [[nodiscard]] bool hasText() const noexcept { return !text_.empty(); }
    [[nodiscard]] std::size_t weight() const noexcept { return text_.size() + cids_.size(); }
    bool identity = false; // code is the UTF-16 value (Identity-H given as a ToUnicode name)
    bool vertical = false;

private:
    struct Space { unsigned length; std::uint32_t low, high; };
    struct TextRange { std::uint32_t low, high, serial; std::u32string value; std::uint32_t parent = 0; }; // last value unit increments over the range
    struct CidRange { std::uint32_t low, high, serial, cid; std::uint32_t parent = 0; };
    std::vector<Space> spaces_;
    std::vector<TextRange> text_;
    std::vector<CidRange> cids_;
};

enum class Mapping : std::uint8_t { mapped, assumed, fontTable, unmapped, unmappedPredefined };
struct Code {
    std::uint32_t value = 0;
    unsigned length = 1;
    double width = 0;  // text-space units, horizontal advance (or the vertical one for vertical fonts)
    Mapping mapping = Mapping::unmapped;
    bool space = false; // single-byte code 32: word spacing applies
};
class Font {
public:
    static std::shared_ptr<const Font> load(const Object& dictionary, Document& document);
    // Reads the next code of `data` (not empty) and its text. Consumes at least one byte.
    [[nodiscard]] Code next(std::string_view data, std::string& text) const;
    // Relative cost of next(): long lists of codespace ranges are searched for every code.
    [[nodiscard]] std::uint64_t codeCost() const noexcept { return 1 + (encoding_ ? encoding_->codespaces() / 4 : 0); }
    [[nodiscard]] bool vertical() const noexcept { return vertical_; }
    bool bold = false, italic = false;
    double sizeFactor = 1; // visible height of one text-space unit (Type 3 only)
    [[nodiscard]] std::size_t weight() const noexcept { return 1 + (glyphText_.size() + cidToGlyph_.size() / 32 + (unicode_ ? unicode_->weight() : 0) + (encoding_ ? encoding_->weight() : 0)) / 256; }

private:
    enum class Coding : std::uint8_t { simple, two, embedded, shiftJis, euc, eucTw, gbk, utf8, utf16 };
    void loadSimple(const Object& dictionary, Document& document, std::string_view subtype);
    void loadComposite(const Object& dictionary, Document& document);
    void loadWidthRanges(const Object& array, Document& document, bool verticalMetrics);
    [[nodiscard]] double cidWidth(std::uint32_t cid) const;

    Coding coding_ = Coding::simple;
    bool vertical_ = false, predefined_ = false, cidIsCode_ = true;
    std::optional<CMap> unicode_;
    std::optional<CMap> encoding_;
    std::unordered_map<std::uint32_t, char32_t> glyphText_; // glyph index -> character, from the embedded font
    std::string cidToGlyph_;                                // CIDToGIDMap stream, two bytes per CID; empty for identity
    std::array<double, 256> widths_{};
    std::array<std::string, 256> texts_{};
    std::array<bool, 256> assumed_{};
    struct WidthRange { std::uint32_t low, high; std::vector<float> list; float width; std::uint32_t parent = 0; }; // list or constant
    std::vector<WidthRange> ranges_;
    double defaultWidth_ = 1.0;
};
void AppendUtf8(std::string& out, char32_t c);
// Adobe Glyph List names, "uniXXXX", "uXXXXXX", suffixes after a dot and "a_b" ligatures.
[[nodiscard]] bool GlyphText(std::string_view name, std::string& out);
} // namespace arken::fmt::pdf::detail
