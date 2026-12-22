#include "ctext.hpp"
#include <algorithm>
#include <optional>

namespace arken::fmt::legacyimg::detail {
namespace {
struct Header {
    std::optional<std::uint64_t> width, height;
    bool hotspot = false, words = false; // words: X10 form, 16-bit array elements
    std::uint64_t otherDefines = 0;
};
bool Names(std::string_view name, std::string_view what) {
    return name == what || (name.size() > what.size() && name.ends_with(what) && name[name.size() - what.size() - 1] == '_');
}
// Handles one preprocessor line.
void Directive(Scanner& s, Header& h) {
    ++s.at; // '#'
    Scanner rest{s.line()};
    rest.skip();
    if (rest.word() != "define") return;
    rest.skip();
    // Up to white space: some writers derive the name from a file name that is no C identifier.
    const auto from = rest.at;
    while (!rest.done() && !IsSpace(rest.peek())) ++rest.at;
    const auto name = rest.text.substr(from, rest.at - from);
    rest.skip();
    std::uint64_t value = 0;
    const auto number = rest.word();
    const auto dimension = [&](std::optional<std::uint64_t>& out) {
        if (!ParseInteger(number, value)) Throw(Error::invalid_header, "An XBM width or height define is not a number.");
        // Several bitmaps whose defines all come first: the array's own size cannot be told.
        if (out && *out != value) Throw(Error::invalid_header, "The XBM file defines two different widths or heights before its array.");
        out = value;
    };
    if (Names(name, "width")) dimension(h.width);
    else if (Names(name, "height")) dimension(h.height);
    else if (Names(name, "x_hot") || Names(name, "y_hot")) h.hotspot = true;
    else ++h.otherDefines;
}
// Reads the defines and the declaration up to and including the opening brace.
Header ReadHeader(Scanner& s) {
    Header h;
    bool element = false, array = false, wide = false;
    for (;;) {
        s.skip();
        if (s.done()) {
            if (h.width && h.height) Throw(Error::truncated, "The XBM file ends before its pixel data.");
            Throw(Error::wrong_magic, "The file is not an X BitMap: it has no width and height defines.");
        }
        const char c = s.peek();
        if (c == '#') { Directive(s, h); continue; }
        if (c == '{') { ++s.at; break; }
        if (c == '[') array = element;
        if (IsWord(c)) {
            const auto word = s.word();
            if (array) continue; // array length, attributes
            if (word == "short" || word == "uint16_t" || word == "int16_t") h.words = element = true;
            else if (word == "char" || word == "uint8_t" || word == "int8_t" || word == "u_char" || word == "byte") element = true;
            else if (word == "int" || word == "long" || word == "uint32_t") wide = true;
            continue;
        }
        if (c == '"' || c == '\'') Throw(Error::wrong_magic, "The file is not an X BitMap.");
        ++s.at;
    }
    if (!h.width || !h.height) Throw(Error::wrong_magic, "The file is not an X BitMap: it has no width and height defines.");
    if (!array && wide) Throw(Error::unsupported_variant, "Only XBM arrays of char or short elements are supported.");
    if (!array) Throw(Error::invalid_header, "The XBM file has no array declaration.");
    return h;
}
// An array element: an integer, or a character literal such as '\x55' in some old X11 files.
bool Element(Scanner& s, std::uint64_t& value) {
    if (s.peek() != '\'') return ParseInteger(s.word(), value);
    ++s.at;
    if (!s.starts("\\x")) return false;
    s.at += 2;
    const auto digits = s.word();
    if (digits.empty() || digits.size() > 2 || s.peek() != '\'') return false;
    ++s.at;
    value = 0;
    for (const char c : digits) {
        if (HexDigit(c) < 0) return false;
        value = value * 16 + static_cast<unsigned>(HexDigit(c));
    }
    return true;
}
}
bool SniffXbm(Bytes b) {
    Scanner s{TextOf(b.first(std::min<std::size_t>(b.size(), 8192)))};
    s.skip();
    if (s.peek() != '#') return false;
    ReadHeader(s);
    return true;
}
void ReadXbm(Reading& r) {
    Scanner s{TextOf(r.source)};
    const auto h = ReadHeader(s);
    r.admit(*h.width, *h.height);
    const std::size_t width = r.image.width, height = r.image.height, unit = h.words ? 16 : 8;
    const std::size_t perRow = (width + unit - 1) / unit, count = perRow * height;
    // An element is at least one digit and a separator.
    if ((s.text.size() - s.at) / 2 < count) Throw(Error::truncated, "The XBM array has fewer elements than the image needs.");
    r.allocate();
    std::uint64_t elements = 0;
    auto* rgba = r.image.rgba8.data();
    for (;;) {
        s.skip();
        if (s.peek() == '}') { ++s.at; break; }
        bool negative = false;
        if (s.peek() == '-') { negative = true; ++s.at; }
        std::uint64_t value = 0;
        if (s.done()) Throw(Error::truncated, "The XBM array is not terminated.");
        if (!Element(s, value)) Throw(Error::invalid_data, "An XBM array element is not an integer.");
        if (value >> unit) Throw(Error::invalid_data, "An XBM array element does not fit its type.");
        if (negative) value = (~value + 1) & ((1u << unit) - 1);
        if (elements < count) {
            const std::size_t row = static_cast<std::size_t>(elements) / perRow, from = static_cast<std::size_t>(elements) % perRow * unit;
            for (std::size_t bit = 0; bit < unit && from + bit < width; ++bit) {
                auto* p = rgba + (row * width + from + bit) * 4;
                p[0] = p[1] = p[2] = (value >> bit) & 1 ? 0 : 255;
                p[3] = 255;
            }
        }
        ++elements;
        s.skip();
        if (s.peek() == ',') ++s.at;
        else if (s.done()) Throw(Error::truncated, "The XBM array is not terminated.");
        else if (s.peek() != '}') Throw(Error::invalid_data, "The XBM array is malformed.");
    }
    if (elements < count) Throw(Error::truncated, "The XBM array has fewer elements than the image needs.");
    s.skip();
    if (s.peek() == ';') ++s.at;
    s.skip();
    r.image.sourceBitsPerChannel = 1;
    if (h.words) r.report.emplace_back("x10_words", "true");
    if (h.hotspot) r.report.emplace_back("hotspot_dropped", "true");
    r.noteIf("other_defines_ignored", h.otherDefines);
    r.noteIf("extra_elements_ignored", elements - count);
    r.noteIf("trailing_bytes_ignored", s.text.size() - s.at);
}
void WriteXbm(Writing& w) {
    const std::size_t width = w.image.width, height = w.image.height, count = (width + 7) / 8 * height;
    w.budget(80 + std::uint64_t(count) * 6); // a lower bound; the exact size is checked at the end
    const auto black = Bilevel(w);
    w.text("#define image_width " + std::to_string(width) + "\n#define image_height " + std::to_string(height)
        + "\nstatic unsigned char image_bits[] = {");
    constexpr std::string_view hex = "0123456789abcdef";
    std::size_t written = 0;
    for (std::size_t y = 0; y < height; ++y)
        for (std::size_t x = 0; x < width; x += 8) {
            std::uint32_t byte = 0;
            for (std::size_t i = x; i < x + 8 && i < width; ++i)
                if (black[y * width + i]) byte |= 1u << (i - x);
            w.text(written ? "," : "");
            w.text(written++ % 12 ? " 0x" : "\n   0x");
            w.text(hex.substr(byte >> 4, 1));
            w.text(hex.substr(byte & 15, 1));
        }
    w.text("};\n");
}
} // namespace arken::fmt::legacyimg::detail
