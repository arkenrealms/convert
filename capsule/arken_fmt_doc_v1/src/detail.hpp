#pragma once
#include "arken_fmt_cfb_v1/cfb.hpp"
#include "arken_fmt_doc_v1/doc.hpp"
#include <map>
#include <optional>
#include <vector>

// Internal to the capsule: byte access, property records (SPRMs) and the formatting tables.
namespace arken::fmt::doc::detail {
struct Failed { Error error; };
[[noreturn]] inline void Fail(Error error) { throw Failed{error}; }

inline std::uint32_t U8(Bytes b, std::size_t p) { return std::to_integer<std::uint8_t>(b[p]); }
inline std::uint32_t U16(Bytes b, std::size_t p) { return U8(b, p) | (U8(b, p + 1) << 8); }
inline std::uint32_t U32(Bytes b, std::size_t p) { return U16(b, p) | (U16(b, p + 2) << 16); }
inline bool Inside(Bytes b, std::uint64_t offset, std::uint64_t size) {
    return offset <= b.size() && size <= b.size() - offset;
}

// Direct property changes; -1 (or `unset`) means "not specified".
inline constexpr std::int32_t unset = INT32_MIN;
struct ParagraphChange {
    std::int32_t istd = unset, ilfo = unset, itap = unset;
    std::int16_t ilvl = -1, outline = -1, oldNumbering = -1; // oldNumbering: nfc of a Word 6 style list record
    std::int8_t inTable = -1, rowEnd = -1, innerCell = -1, innerRowEnd = -1;
    void apply(const ParagraphChange&);
};
struct CharacterChange {
    std::int32_t istd = -1, font = -1, symbolFont = -1, symbol = -1;
    std::int16_t bold = -1, italic = -1, hidden = -1, deleted = -1, special = -1; // 0, 1, 0x80 (as style), 0x81 (opposite)
    void apply(const CharacterChange&);
};
struct Change {
    ParagraphChange paragraph;
    CharacterChange character;
};
template <class T> struct FormattedRun {
    std::uint32_t begin = 0, end = 0; // byte range of the WordDocument stream
    T change;
};
struct Style {
    bool used = false;
    std::uint32_t sti = 0, kind = 0, base = 0x0fff; // kind: 1 paragraph, 2 character, 3 table, 4 list
    ParagraphChange paragraph;
    CharacterChange character;
    // Resolved through the base chain.
    std::uint32_t heading = 0; // 1..9, 0 = none
    ParagraphChange fullParagraph;
    bool bold = false, italic = false;
    std::int32_t font = -1;
};

struct Streams {
    Bytes word, table;
    const cfb::File* file = nullptr;
    std::vector<std::byte> data; // "Data", read on first use
    bool dataRead = false;
};
struct Region { std::uint32_t offset = 0, size = 0; };

class Formatting {
public:
    Formatting(Streams& streams, const Limits& limits, Stats& stats) : streams_(streams), limits_(limits), stats_(stats) {}
    // Interprets one property list. `depth` guards the one permitted indirection into Data.
    void interpret(Bytes grpprl, Change& change, unsigned depth = 0);
    // Property change encoded in the 16-bit Prm of a piece; `lists` are the interpreted RgPrc entries.
    [[nodiscard]] Change pieceChange(std::uint32_t prm, const std::vector<Change>& lists);
    void loadStyles(Region);
    void loadParagraphPages(Region);
    void loadCharacterPages(Region);
    void loadLists(Region lists, Region overrides);
    void loadFonts(Region);
    void loadSections(Region, std::uint32_t characters);

    [[nodiscard]] const FormattedRun<ParagraphChange>* paragraphAt(std::uint32_t offset) const;
    [[nodiscard]] const FormattedRun<CharacterChange>* characterAt(std::uint32_t offset) const;
    [[nodiscard]] const Style& style(std::int32_t istd) const;
    // Number format of a list level: 23 = bullet, 255 = none; nullopt when the list is unknown.
    [[nodiscard]] std::optional<std::uint32_t> numberFormat(std::int32_t ilfo, std::uint32_t level) const;
    [[nodiscard]] std::string_view font(std::int32_t index) const;
    // True when `cp` is a section mark whose following section starts on the same page.
    [[nodiscard]] bool continuousBreak(std::uint32_t cp) const;
    void charge(std::uint64_t bytes);

private:
    template <class T, class F> void loadPages(Region, std::vector<FormattedRun<T>>&, F&&);
    [[nodiscard]] Bytes tableRegion(Region, Error) const;
    std::size_t level(Bytes, std::size_t at, std::uint8_t& format) const; // returns the end, 0 when malformed

    Streams& streams_;
    const Limits& limits_;
    Stats& stats_;
    std::uint64_t work_ = 0;
    std::vector<FormattedRun<ParagraphChange>> paragraphs_;
    std::vector<FormattedRun<CharacterChange>> characters_;
    std::vector<Style> styles_;
    struct List { std::vector<std::uint8_t> formats; };
    std::map<std::int32_t, List> lists_;
    struct Override { std::int32_t list = 0; std::map<std::uint32_t, std::uint8_t> formats; };
    std::vector<Override> overrides_;
    std::vector<std::string> fonts_;
    std::vector<std::uint32_t> continuous_; // sorted section mark positions
};

void AppendUtf8(std::string&, char32_t);
[[nodiscard]] char32_t FromWindows1252(std::uint8_t) noexcept;
// Unicode for a character of a symbol font (0x20..0xff or 0xf020..0xf0ff); 0 when unknown.
[[nodiscard]] char32_t FromSymbolFont(std::string_view font, std::uint32_t character) noexcept;
} // namespace arken::fmt::doc::detail
