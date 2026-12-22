#include "ctext.hpp"
#include "x11_colors.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <optional>

namespace arken::fmt::legacyimg::detail {
namespace {
constexpr std::uint64_t maximumCharactersPerPixel = 1024;
struct Color {
    std::array<std::uint8_t, 4> rgba{};
    bool deep = false; // more than 8 bits per channel in the source, rounded
};
struct Entry { std::string_view key; Color color; };

// The strings of the file in order: the C literals of the first braced list (XPM3; raw text
// between quotes, as libXpm reads them, commas optional), or the lines of an XPM2 file.
class Strings {
public:
    explicit Strings(std::string_view text) : s_{text} {
        s_.skip();
        if (s_.starts("! XPM2")) {
            lines_ = true;
            s_.line();
            return;
        }
        open();
    }
    [[nodiscard]] bool lines() const noexcept { return lines_; }
    [[nodiscard]] std::size_t remaining() const noexcept { return s_.text.size() - s_.at; }
    // nullopt at the end of the list.
    std::optional<std::string_view> next(bool header = false) {
        if (lines_) return nextLine(header);
        for (;;) {
            s_.skip();
            if (s_.done()) Throw(Error::truncated, "The XPM string list is not terminated.");
            const char c = s_.peek();
            if (c == '}') return std::nullopt;
            if (c == '#') { s_.line(); continue; }
            ++s_.at;
            if (c == ',') continue;
            if (c != '"') Throw(Error::invalid_data, "The XPM string list contains something other than strings.");
            const auto from = s_.at, end = s_.text.find('"', from);
            if (end == std::string_view::npos) Throw(Error::truncated, "The XPM file ends inside a string.");
            const auto value = s_.text.substr(from, end - from);
            if (value.find('\n') != std::string_view::npos) Throw(Error::invalid_data, "An XPM string is not closed on its line.");
            s_.at = end + 1;
            return value;
        }
    }
    // After the list: bytes that are neither the closing "};", white space nor comments.
    std::uint64_t trailing() {
        if (!lines_) ++s_.at;
        s_.skip();
        if (!lines_ && s_.peek() == ';') ++s_.at;
        s_.skip();
        return s_.text.size() - s_.at;
    }

private:
    void open() {
        bool character = false, array = false, first = true;
        for (;; first = false) {
            s_.skip();
            if (s_.done()) {
                if (first || !character) Throw(Error::wrong_magic, "The file is not an X PixMap: it has no array of strings.");
                Throw(Error::truncated, "The XPM file ends before its string list.");
            }
            const char c = s_.peek();
            if (c == '#') {
                const auto line = s_.line();
                if (line.starts_with("#define") && line.find("_format") != std::string_view::npos)
                    Throw(Error::unsupported_variant, "XPM version 1 files (built from #define lines) are not supported.");
                continue;
            }
            if (c == '{') {
                if (!character || !array) Throw(Error::wrong_magic, "The file is not an X PixMap: it has no array of strings.");
                ++s_.at;
                return;
            }
            if (IsWord(c)) {
                character = s_.word() == "char" || character;
                continue;
            }
            if (c == '"') Throw(Error::wrong_magic, "The file is not an X PixMap.");
            array = array || c == '[' || c == '*'; // libgd reads "char *x = {" too
            ++s_.at;
        }
    }
    std::optional<std::string_view> nextLine(bool header) {
        for (;;) {
            if (s_.starts("\r\n")) s_.at += 2;
            else if (!s_.done()) ++s_.at;
            if (s_.done()) return std::nullopt;
            const auto line = s_.line();
            // Only before the values line: later a '!' may be a pixel character.
            if (header && (line.empty() || line.front() == '!')) continue;
            return line;
        }
    }
    Scanner s_;
    bool lines_ = false;
};

struct Values { std::uint64_t width = 0, height = 0, colors = 0, characters = 0; bool hotspot = false, extensions = false; };
std::string_view Token(std::string_view text, std::size_t& at) {
    while (at < text.size() && IsSpace(text[at])) ++at;
    const auto from = at;
    while (at < text.size() && !IsSpace(text[at])) ++at;
    return text.substr(from, at - from);
}
Values ReadValues(std::string_view text) {
    Values v;
    std::array<std::uint64_t, 6> numbers{};
    std::size_t at = 0, count = 0;
    for (auto token = Token(text, at); !token.empty(); token = Token(text, at)) {
        if (token == "XPMEXT" && (count == 4 || count == 6)) {
            v.extensions = true;
            if (!Token(text, at).empty()) Throw(Error::invalid_header, "The XPM values string is malformed.");
            break;
        }
        std::uint64_t value = 0;
        if (count == 6 || v.extensions) Throw(Error::invalid_header, "The XPM values string is malformed.");
        if (count >= 4 && token.size() > 1 && token.front() == '-') token.remove_prefix(1); // a hotspot may be negative
        for (const char c : token) {
            if (!IsDigit(c)) Throw(Error::invalid_header, "The XPM values string is malformed.");
            value = value * 10 + static_cast<unsigned>(c - '0');
            if (value > 0xffffffffu) Throw(Error::invalid_header, "An XPM values number is out of range.");
        }
        numbers[count++] = value;
    }
    if (count != 4 && count != 6) Throw(Error::invalid_header, "The XPM values string needs four or six numbers.");
    v.width = numbers[0];
    v.height = numbers[1];
    v.colors = numbers[2];
    v.characters = numbers[3];
    v.hotspot = count == 6;
    if (v.colors == 0 || v.characters == 0) Throw(Error::invalid_header, "The XPM colour count or characters per pixel is zero.");
    if (v.characters > maximumCharactersPerPixel) Throw(Error::limit_exceeded, "The XPM file uses more characters per pixel than this conversion admits.");
    return v;
}

std::optional<Color> Channels(std::array<std::string_view, 3> digits) {
    Color color;
    color.rgba[3] = 255;
    for (std::size_t c = 0; c < 3; ++c) {
        if (digits[c].empty() || digits[c].size() > 4) return std::nullopt;
        std::uint32_t value = 0;
        for (const char d : digits[c]) {
            const int digit = HexDigit(d);
            if (digit < 0) return std::nullopt;
            value = value * 16 + static_cast<unsigned>(digit);
        }
        const std::uint32_t maximum = (1u << (4 * digits[c].size())) - 1;
        color.rgba[c] = ScaleTo8(value, maximum);
        // Exact when the source value is what the 8-bit value would scale back to.
        color.deep = color.deep || (maximum > 255 && std::uint64_t(color.rgba[c]) * maximum != std::uint64_t(value) * 255);
    }
    return color;
}
// "None", "#" with 3, 6, 9 or 12 hexadecimal digits, "rgb:r/g/b", or an X11 colour name.
std::optional<Color> ParseColor(std::string_view text) {
    if (text.starts_with('#')) {
        text.remove_prefix(1);
        const auto n = text.size() / 3;
        if (text.size() % 3) return std::nullopt;
        return Channels({text.substr(0, n), text.substr(n, n), text.substr(2 * n)});
    }
    std::array<char, 32> buffer{};
    std::size_t length = 0;
    for (const char c : text) {
        if (IsSpace(c)) continue;
        if (length == buffer.size()) return std::nullopt;
        buffer[length++] = Lower(c);
    }
    std::string_view name(buffer.data(), length);
    if (name == "none") return Color{};
    if (name.starts_with("rgb:")) {
        name.remove_prefix(4);
        const auto a = name.find('/'), b = name.find('/', a == std::string_view::npos ? a : a + 1);
        if (b == std::string_view::npos) return std::nullopt;
        return Channels({name.substr(0, a), name.substr(a + 1, b - a - 1), name.substr(b + 1)});
    }
    const auto* found = std::lower_bound(std::begin(namedColors), std::end(namedColors), name,
        [](const NamedColor& entry, std::string_view key) { return entry.name < key; });
    if (found == std::end(namedColors) || found->name != name) return std::nullopt;
    return Color{{static_cast<std::uint8_t>(found->rgb >> 16), static_cast<std::uint8_t>(found->rgb >> 8), static_cast<std::uint8_t>(found->rgb), 255}, false};
}
struct Counts { std::uint64_t symbols = 0, fallbacks = 0, ignoredRowBytes = 0, extensions = 0, extra = 0; };
// "key value" pairs where a value may be several words. Prefers colour, then gray, four-level
// gray and monochrome, like libXpm on a colour display.
Color ReadColor(std::string_view text, Counts& counts) {
    constexpr std::array<std::string_view, 5> keys{"c", "g", "g4", "m", "s"};
    std::array<std::string_view, 5> values{};
    std::size_t at = 0, key = keys.size(), from = 0, end = 0;
    const auto store = [&] { if (key < keys.size()) values[key] = text.substr(from, end - from); };
    for (auto token = Token(text, at); !token.empty(); token = Token(text, at)) {
        const auto position = static_cast<std::size_t>(token.data() - text.data());
        const auto named = static_cast<std::size_t>(std::find(keys.begin(), keys.end(), token) - keys.begin());
        // A key letter directly after a key is that key's value.
        if (named < keys.size() && (key == keys.size() || end > from)) {
            store();
            key = named;
            from = end = at;
            continue;
        }
        if (key == keys.size()) Throw(Error::invalid_data, "An XPM colour entry does not start with a colour key.");
        if (end == from) from = position;
        end = at;
    }
    store();
    counts.symbols += !values[4].empty();
    bool rejected = false;
    for (std::size_t i = 0; i < 4; ++i) {
        if (values[i].empty()) continue;
        if (const auto color = ParseColor(values[i])) {
            counts.fallbacks += rejected;
            return *color;
        }
        rejected = true;
    }
    Throw(Error::unknown_color, "An XPM palette entry has no colour this conversion recognises (hexadecimal, rgb: or an X11 name).");
}

// Characters that need no escaping in C and that libXpm itself uses.
constexpr std::string_view pixelCharacters =
    " .XoO+@#$%&*=-;:>,<1234567890qwertyuipasdfghjklzxcvbnmMNBVCZASDFGHJKLPIUYTREWQ!~^/()_`'][{}|";
}

bool SniffXpm(Bytes b) {
    const auto text = TextOf(b.first(std::min<std::size_t>(b.size(), 4096)));
    Scanner s{text};
    while (!s.done() && IsSpace(s.peek())) ++s.at;
    if (s.starts("! XPM2")) return true;
    if (!s.starts("/*")) return false;
    s.at += 2;
    while (!s.done() && IsSpace(s.peek())) ++s.at;
    return s.starts("XPM");
}

void ReadXpm(Reading& r) {
    Strings strings(TextOf(r.source));
    const auto head = strings.next(true);
    if (!head) Throw(Error::truncated, "The XPM string list is empty.");
    const auto v = ReadValues(*head);
    r.admit(v.width, v.height);
    const std::size_t characters = static_cast<std::size_t>(v.characters), width = r.image.width, height = r.image.height;
    if (v.colors > r.limits.maximumPaletteEntries) Throw(Error::limit_exceeded, "The XPM file declares more colours than this conversion admits.");
    // Everything declared must fit the bytes that are left: rows, and at least " c x" per colour.
    if (v.colors > strings.remaining() / (v.characters + 4)
        || v.width * v.characters * v.height > strings.remaining() - v.colors * (v.characters + 4))
        Throw(Error::truncated, "The XPM file is shorter than its declared size and colours need.");
    Counts counts;
    std::vector<Entry> palette;
    palette.reserve(static_cast<std::size_t>(v.colors));
    for (std::uint64_t i = 0; i < v.colors; ++i) {
        const auto line = strings.next();
        if (!line) Throw(Error::truncated, "The XPM file has fewer colours than it declares.");
        if (line->size() < characters) Throw(Error::invalid_data, "An XPM colour entry is shorter than its characters per pixel.");
        palette.push_back({line->substr(0, characters), ReadColor(line->substr(characters), counts)});
    }
    // The last definition of a repeated key wins.
    std::stable_sort(palette.begin(), palette.end(), [](const Entry& a, const Entry& b) { return a.key < b.key; });
    std::size_t kept = 0;
    bool deep = false;
    for (std::size_t i = 0; i < palette.size(); ++i) {
        deep = deep || palette[i].color.deep;
        if (kept && palette[kept - 1].key == palette[i].key) --kept;
        palette[kept++] = palette[i];
    }
    const std::uint64_t repeated = palette.size() - kept;
    palette.resize(kept);

    r.allocate();
    auto* out = r.image.rgba8.data();
    const Entry* last = &palette.front();
    std::uint64_t transparent = 0;
    for (std::size_t y = 0; y < height; ++y) {
        const auto line = strings.next();
        if (!line) Throw(Error::truncated, "The XPM file has fewer rows than it declares.");
        if (line->size() < width * characters) Throw(Error::invalid_data, "An XPM row is shorter than the image is wide.");
        counts.ignoredRowBytes += line->size() - width * characters;
        for (std::size_t x = 0; x < width; ++x, out += 4) {
            const auto key = line->substr(x * characters, characters);
            if (key != last->key) {
                const auto found = std::lower_bound(palette.begin(), palette.end(), key,
                    [](const Entry& entry, std::string_view k) { return entry.key < k; });
                if (found == palette.end() || found->key != key) Throw(Error::invalid_data, "An XPM pixel is not in the palette.");
                last = &*found;
            }
            std::copy(last->color.rgba.begin(), last->color.rgba.end(), out);
            transparent += out[3] == 0;
        }
    }
    bool extension = false;
    while (const auto line = strings.next()) {
        std::size_t at = 0;
        const auto token = Token(*line, at);
        if (v.extensions && token == "XPMEXT") { extension = true; ++counts.extensions; }
        else if (v.extensions && token == "XPMENDEXT") extension = false;
        else if (!extension && !(strings.lines() && token.empty())) ++counts.extra;
    }
    if (deep) r.image.sourceBitsPerChannel = 16;
    r.note("colors", v.colors);
    r.note("characters_per_pixel", v.characters);
    r.noteIf("transparent_pixels", transparent);
    if (deep) r.report.emplace_back("colors_rounded_to_8_bits", "true");
    if (v.hotspot) r.report.emplace_back("hotspot_dropped", "true");
    r.noteIf("symbolic_names_dropped", counts.symbols);
    r.noteIf("unrecognised_colors_replaced", counts.fallbacks);
    r.noteIf("repeated_palette_keys", repeated);
    r.noteIf("extensions_dropped", counts.extensions);
    r.noteIf("extra_strings_ignored", counts.extra);
    r.noteIf("extra_row_bytes_ignored", counts.ignoredRowBytes);
    r.noteIf("trailing_bytes_ignored", strings.trailing());
}

void WriteXpm(Writing& w) {
    const auto& rgba = w.image.rgba8;
    const std::size_t width = w.image.width, height = w.image.height;
    // One bit per possible 24-bit colour: exact, and its cost does not depend on the content.
    std::vector<std::uint64_t> seen(std::size_t{1} << 18);
    const auto rgb = [&](std::size_t i) { return (std::uint32_t(rgba[i]) << 16) | (std::uint32_t(rgba[i + 1]) << 8) | rgba[i + 2]; };
    bool none = false;
    std::uint64_t hidden = 0;
    std::size_t colors = 0;
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        const auto color = rgb(i);
        if (rgba[i + 3] == 0) {
            colors += !none;
            none = true;
            hidden += color != 0;
        } else {
            if (rgba[i + 3] != 255) Throw(Error::alpha_unrepresentable, "XPM stores only fully opaque or fully transparent pixels; the image has partial transparency.");
            auto& word = seen[color >> 6];
            const std::uint64_t bit = std::uint64_t{1} << (color & 63);
            colors += !(word & bit);
            word |= bit;
        }
        static_assert(maximumXpmColors == 65536);
        if (colors > maximumXpmColors) Throw(Error::color_limit, "XPM output is limited to 65536 distinct colours; the image has more.");
    }
    const std::size_t base = pixelCharacters.size();
    std::size_t characters = 1;
    for (std::size_t reach = base; reach < colors; reach *= base) ++characters;
    // A lower bound; the exact size is checked at the end.
    w.budget(30 + std::uint64_t(colors) * (characters + 11) + std::uint64_t(height) * (std::uint64_t(width) * characters + 3));
    const auto key = [&](std::size_t index) {
        for (std::size_t i = 0; i < characters; ++i, index /= base) w.text(pixelCharacters.substr(index % base, 1));
    };
    w.text("/* XPM */\nstatic char *image[] = {\n\"" + std::to_string(width) + " " + std::to_string(height) + " "
        + std::to_string(colors) + " " + std::to_string(characters) + "\",\n");
    std::size_t next = 0;
    if (none) {
        w.text("\"");
        key(next++);
        w.text(" c None\",\n");
    }
    std::vector<std::uint32_t> firstIndex(seen.size()); // palette index of each word's lowest colour
    constexpr std::string_view hex = "0123456789ABCDEF";
    for (std::size_t word = 0; word < seen.size(); ++word) {
        firstIndex[word] = static_cast<std::uint32_t>(next);
        for (auto bits = seen[word]; bits; bits &= bits - 1) {
            const auto color = static_cast<std::uint32_t>(word * 64 + static_cast<std::size_t>(std::countr_zero(bits)));
            w.text("\"");
            key(next++);
            w.text(" c #");
            for (int shift = 20; shift >= 0; shift -= 4) w.text(hex.substr((color >> shift) & 15, 1));
            w.text("\",\n");
        }
    }
    for (std::size_t y = 0; y < height; ++y) {
        w.text("\"");
        for (std::size_t x = 0; x < width; ++x) {
            const std::size_t i = (y * width + x) * 4;
            if (rgba[i + 3] == 0) { key(0); continue; }
            const auto color = rgb(i);
            const auto below = seen[color >> 6] & ((std::uint64_t{1} << (color & 63)) - 1);
            key(firstIndex[color >> 6] + static_cast<std::size_t>(std::popcount(below)));
        }
        w.text(y + 1 < height ? "\",\n" : "\"\n");
    }
    w.text("};\n");
    w.note("colors", colors);
    if (hidden) {
        w.note("transparent_colors_dropped", hidden);
        w.lossy();
    }
}
} // namespace arken::fmt::legacyimg::detail
