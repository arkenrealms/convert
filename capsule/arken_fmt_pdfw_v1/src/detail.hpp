#pragma once
#include "arken_fmt_pdfw_v1/pdfw.hpp"
#include <array>
#include <unordered_map>

namespace arken::fmt::pdfw::detail {
struct Abort { Error error; };
[[noreturn]] inline void Stop(Error error) { throw Abort{error}; }

// Lengths are integers in 1/100000 pt (advance in 1/1000 em times size in 1/100 pt), so the
// layout is exact and identical on every platform.
using Unit = std::int64_t;
inline constexpr Unit point = 100'000;
inline constexpr Unit Millimetres(std::int64_t mm) { return mm * 72 * point * 10 / 254; }

// ---- deflate.cpp ----
// zlib stream (stb_image_write). `data` must hold fewer than 2^30 bytes.
[[nodiscard]] std::string Deflate(std::string_view data);

// ---- writer.cpp ----
void AppendNumber(std::string& out, std::uint64_t value);
void AppendLength(std::string& out, Unit value); // points, at most three decimals
void AppendHex(std::string& out, std::uint32_t value, int digits);
// Decodes one scalar at `at` and advances; malformed input yields U+FFFD and sets `bad`.
char32_t NextScalar(std::string_view text, std::size_t& at, bool& bad);
void AppendUtf16Hex(std::string& out, char32_t scalar);
std::string TextString(std::string_view utf8); // PDF text string object (literal or UTF-16BE hex)
struct Size { Unit width, height; };
[[nodiscard]] Size Dimensions(PageSize);

// Incremental file writer: objects are appended as they are completed, so memory stays
// proportional to the output, which is checked against the budget at every append.
class File {
public:
    explicit File(std::uint64_t maximumBytes);
    [[nodiscard]] int reserve();
    void object(int id, std::string_view body);
    // `dictionary` holds the entries besides /Length and /Filter.
    void stream(int id, std::string_view dictionary, std::string_view raw);
    // Pages are collected here and written as a two-level tree by finish().
    [[nodiscard]] int beginPage();                         // reserves the page object
    void endPage(int id, Size size, std::string_view entries); // MediaBox and /Parent are added
    [[nodiscard]] std::uint64_t pages() const noexcept { return pages_.size(); }
    [[nodiscard]] std::vector<std::byte> finish(const Metadata&, std::string_view catalogEntries);
private:
    void put(std::string_view);
    std::string out_;
    std::uint64_t maximum_;
    std::vector<std::uint64_t> offsets_; // by object number; 0 = not written
    std::vector<int> pages_, nodes_;
};
void CheckMetadata(const Metadata&);

// ---- fonts.cpp ----
enum StandardFont : std::uint8_t { helvetica0 = 0, times0 = 4, courier0 = 8, standardFontCount = 12 };
[[nodiscard]] std::string_view StandardFontName(std::uint8_t);
[[nodiscard]] std::uint16_t StandardWidth(std::uint8_t font, std::uint8_t code);
// WinAnsiEncoding code of a scalar, or 0 when the encoding does not hold it.
[[nodiscard]] std::uint8_t WinAnsi(char32_t);

std::span<const unsigned char> DejaVuSans() noexcept;
std::span<const unsigned char> DejaVuSansBold() noexcept;
std::span<const unsigned char> DejaVuSansMono() noexcept;

// The plain letter or digit behind a mathematical alphanumeric or full-width ASCII
// character; the character itself when it is neither.
[[nodiscard]] char32_t PlainLetter(char32_t);

// TrueType face with bounds-checked table access.
class Face {
public:
    explicit Face(std::span<const unsigned char>);
    [[nodiscard]] std::uint16_t glyph(char32_t) const; // 0 when the face lacks the character
    [[nodiscard]] std::uint16_t advance(std::uint16_t glyph) const; // 1/1000 em
    // A font program holding `glyphs` (old glyph numbers) and the components they use.
    // `mapping` receives old -> new glyph numbers; glyph 0 stays 0.
    [[nodiscard]] std::string subset(const std::vector<std::uint16_t>& glyphs,
                                     std::unordered_map<std::uint16_t, std::uint16_t>& mapping) const;
    [[nodiscard]] int scaled(int fontUnits) const;
    int xMin = 0, yMin = 0, xMax = 0, yMax = 0, ascent = 0, descent = 0; // font units
private:
    using Table = std::span<const unsigned char>;
    [[nodiscard]] Table table(std::string_view tag, bool required = true) const;
    [[nodiscard]] Table outline(std::uint16_t glyph) const;
    std::span<const unsigned char> data_;
    Table head_, hhea_, hmtx_, loca_, glyf_, maxp_, cmap4_, cmap12_;
    std::uint32_t glyphs_ = 0, metrics_ = 0, unitsPerEm_ = 0;
    bool longOffsets_ = false;
};
// One embedded font of the output file: a CID per distinct character.
class Embedded {
public:
    Embedded(std::string_view name, std::span<const unsigned char> data, bool monospace, bool bold);
    [[nodiscard]] bool has(char32_t c) const { return face_.glyph(c) != 0; }
    // True when a styled variant (mathematical or full-width letter) can be drawn as its plain letter.
    [[nodiscard]] bool substitutes(char32_t c) const { return face_.glyph(PlainLetter(c)) != 0; }
    struct Code { std::uint16_t cid, width; };
    // A character the face lacks gets a CID of its own that draws the replacement glyph, so
    // the text can still be copied and searched.
    [[nodiscard]] Code code(char32_t);
    [[nodiscard]] bool used() const noexcept { return !entries_.empty(); }
    [[nodiscard]] std::uint64_t characters() const noexcept { return entries_.size(); }
    void write(File&, int id) const;
private:
    struct Entry { char32_t scalar; std::uint16_t glyph, width; };
    std::string name_;
    Face face_;
    bool monospace_, bold_;
    std::vector<Entry> entries_; // CID = index + 1
    std::unordered_map<char32_t, std::uint16_t> cids_;
    std::uint16_t replacement_ = 0, shared_ = 0;
};
} // namespace arken::fmt::pdfw::detail
