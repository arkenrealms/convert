#pragma once
#include "arken_fmt_xps_v1/xps.hpp"
#include <array>
#include <map>

namespace arken::fmt::xps::detail {
using Bytes = std::span<const std::byte>;
struct Failed { Error error; };
[[noreturn]] inline void Fail(Error error) { throw Failed{error}; }

inline char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
inline std::string Lowered(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = Lower(c);
    return out;
}
inline int HexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
// Strict UTF-8 decode at `at`; returns the byte length or 0.
std::size_t DecodeUtf8(std::string_view, std::size_t at, char32_t& out) noexcept;
void AppendUtf8(std::string&, char32_t);

// Raw deflate into exactly `expected` bytes; false when the stream is not exactly that.
[[nodiscard]] bool InflateRaw(Bytes input, std::size_t expected, std::string& output);

// ZIP container viewed as Open Packaging parts.
class Container {
public:
    Container(Bytes, const Limits&);
    // Normalized lookup key of a part name: no leading slash, ASCII lower case, %XX decoded.
    [[nodiscard]] static std::string Key(std::string_view name);
    // Key of `target` relative to the part `base` (a key); empty when it cannot name a part.
    [[nodiscard]] static std::string Resolve(std::string_view base, std::string_view target);
    [[nodiscard]] bool Has(const std::string& key) const { return parts_.find(key) != parts_.end(); }
    // Expanded part, pieces joined. Charges `budget` before inflating.
    [[nodiscard]] std::string Read(const std::string& key, std::uint64_t maximum, std::uint64_t& budget) const;

private:
    struct Entry {
        std::uint64_t localOffset = 0, compressed = 0, expanded = 0;
        std::uint32_t crc = 0;
        std::uint16_t flags = 0, method = 0;
        std::uint64_t nameOffset = 0; // of the central record's name
        std::uint16_t nameLength = 0;
    };
    struct Part {
        std::vector<std::uint32_t> whole;                        // entries carrying the plain name
        std::vector<std::pair<std::uint32_t, std::uint32_t>> pieces; // (piece number, entry)
        std::uint32_t lastPiece = 0;
        std::uint32_t lastCount = 0;
    };
    void Append(const Entry&, std::string& out) const;
    Bytes bytes_;
    std::vector<Entry> entries_;
    std::map<std::string, Part> parts_;
};

// Namespaces the reader knows; others are interned from Ns::firstUnknown up.
namespace Ns { inline constexpr std::uint32_t none = 0, xps = 1, compatibility = 2, key = 3, xml = 4, relationships = 5, xmlns = 6, firstUnknown = 16; }
struct Attribute {
    std::uint32_t ns = 0;
    std::string_view name;
    std::string value;
};
struct Event {
    bool start = false; // otherwise an end tag
    std::uint32_t ns = 0;
    std::string_view name;
    std::vector<Attribute> attributes;
    [[nodiscard]] const std::string* find(std::string_view name, std::uint32_t ns = 0) const {
        for (const auto& a : attributes)
            if (a.ns == ns && a.name == name) return &a.value;
        return nullptr;
    }
};
// Pull reader: XML 1.0 in UTF-8 or UTF-16, no DTD, character data checked and skipped.
class XmlReader {
public:
    XmlReader(std::string bytes, const Limits&);
    XmlReader(const XmlReader&) = delete;
    XmlReader& operator=(const XmlReader&) = delete;
    [[nodiscard]] bool next(Event&); // false after the root element and trailing miscellany
    [[nodiscard]] std::uint32_t resolve(std::string_view prefix) const;

private:
    struct Binding { std::string_view prefix; std::uint32_t ns; };
    struct Open { std::string_view name; std::size_t bindings; std::uint32_t ns; std::string_view local; };
    void startTag(Event&);
    void endTag(Event&);
    void characters(std::string_view raw);
    void skipSpace() { while (at_ < text_.size() && space(text_[at_])) ++at_; }
    static bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
    bool starts(std::string_view t) const { return std::string_view(text_).substr(at_, t.size()) == t; }
    std::string_view name();
    std::uint32_t intern(std::string uri);
    static std::string decode(std::string_view raw);
    std::string text_;
    std::size_t at_ = 0;
    std::uint32_t maximumDepth_, maximumAttributes_;
    std::map<std::string, std::uint32_t> interned_;
    std::vector<Binding> bindings_;
    std::vector<Open> open_;
    bool rootSeen_ = false, pendingEnd_ = false;
};
// Markup compatibility preprocessing over XmlReader: AlternateContent, Ignorable,
// ProcessContent and MustUnderstand. Yields only the effective elements.
class MarkupReader {
public:
    MarkupReader(std::string bytes, const Limits& limits) : xml_(std::move(bytes), limits) {}
    [[nodiscard]] bool next(Event&);
    std::uint64_t unknownElements = 0;

private:
    struct Frame { bool transparent = false, alternate = false, chosen = false; std::size_t ignorable = 0, process = 0; };
    void skip();
    bool understood(std::uint32_t ns) const { return ns < Ns::firstUnknown; }
    std::vector<std::uint32_t> prefixes(std::string_view list) const;
    XmlReader xml_;
    std::vector<Frame> frames_;
    std::vector<std::uint32_t> ignorable_;
    std::vector<std::pair<std::uint32_t, std::string>> process_;
};

// Affine transform, row vectors: x' = x*a + y*c + e, y' = x*b + y*d + f.
struct Matrix {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
};
[[nodiscard]] Matrix Compose(const Matrix& inner, const Matrix& outer); // apply inner, then outer

// Advance widths of one embedded font, enough to know where a glyph run ends.
class Font {
public:
    // `fileName` supplies the obfuscation key of an .odttf part. False when unusable.
    [[nodiscard]] bool load(std::string bytes, std::string_view fileName, std::uint32_t face);
    [[nodiscard]] std::uint32_t glyph(char32_t) const noexcept; // 0 when unmapped
    [[nodiscard]] double advance(std::uint32_t glyph) const noexcept; // in em
    bool bold = false, italic = false;

private:
    std::string hmtx_, cmap_;
    std::uint32_t unitsPerEm_ = 0, metrics_ = 0;
    int format_ = 0;
    bool symbol_ = false;
};

struct GlyphRun {
    std::string text;
    double x = 0, y = 0;       // origin in page units
    double dx = 1, dy = 0;     // advance direction (unit vector)
    double size = 0, width = 0;
    std::int32_t link = -1;
    bool rightToLeft = false, bold = false, italic = false;
};
struct LinkArea { double x0, y0, x1, y1; std::int32_t link; };
struct Page {
    std::vector<GlyphRun> runs;
    std::vector<LinkArea> areas;
    std::vector<std::string> links;
};
// A keyed entry of a resource dictionary: a matrix, or the recorded markup of a brush or visual.
struct Resource {
    std::string key;
    Matrix matrix;
    std::shared_ptr<const std::vector<Event>> markup;
    std::uint64_t glyphs = 0;
};
struct Dictionary {
    std::unique_ptr<MarkupReader> reader; // owns the text the recorded events view
    std::vector<Resource> entries;
};
// Shared state of one decode.
struct Session {
    const Container& container;
    const Limits& limits;
    Counts& counts;
    std::uint64_t expandedLeft, fontLeft, workLeft, runsLeft, textLeft, recordLeft, replayLeft;
    std::map<std::string, std::shared_ptr<const Font>> fonts; // null: unusable
    std::map<std::string, Dictionary> dictionaries;
    void work(std::uint64_t n) { if (n > workLeft) Fail(Error::work_limit); workLeft -= n; }
};
[[nodiscard]] Page ReadPage(Session&, const std::string& part);

struct LaidParagraph {
    std::vector<arken::document::v1::Run> runs;
    double size = 0;         // dominant font size
    std::uint64_t lines = 0, characters = 0;
};
[[nodiscard]] std::vector<LaidParagraph> LayOut(Session&, Page&&);
} // namespace arken::fmt::xps::detail
