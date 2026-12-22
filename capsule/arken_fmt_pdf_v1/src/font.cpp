#include "font.hpp"
#include <algorithm>
#include <cmath>

namespace arken::fmt::pdf::detail {
namespace {
#include "glyph_data.inc"
constexpr std::size_t kMaximumCMapEntries = 1'000'000;

std::uint32_t CodeValue(std::string_view bytes) {
    std::uint32_t v = 0;
    for (const char c : bytes.substr(0, 4)) v = v << 8 | static_cast<unsigned char>(c);
    return v;
}
// UTF-16BE; a single byte is taken as its own value. Unpaired surrogates become U+FFFD.
std::u32string FromUtf16(std::string_view b) {
    std::u32string out;
    if (b.size() == 1) { out.push_back(static_cast<unsigned char>(b[0])); return out; }
    for (std::size_t i = 0; i + 1 < b.size(); i += 2) {
        char32_t u = CodeValue(b.substr(i, 2));
        if (u >= 0xd800 && u < 0xdc00 && i + 3 < b.size()) {
            const char32_t low = CodeValue(b.substr(i + 2, 2));
            if (low >= 0xdc00 && low < 0xe000) { u = 0x10000 + ((u - 0xd800) << 10) + (low - 0xdc00); i += 2; }
        }
        out.push_back(u);
    }
    return out;
}
template <std::size_t N> std::string_view Find(std::string_view name, const GlyphName (&table)[N]) {
    const auto end = std::end(table);
    const auto it = std::lower_bound(std::begin(table), end, name, [](const GlyphName& g, std::string_view n) { return g.name < n; });
    return it != end && it->name == name ? it->text : std::string_view();
}
std::string_view Find(std::string_view name) { return Find(name, kGlyphNames); }
bool HexNumber(std::string_view digits, std::uint32_t& value) {
    value = 0;
    if (digits.empty() || digits.size() > 8) return false;
    for (const char c : digits) {
        std::uint32_t v = 0;
        if (c >= '0' && c <= '9') v = static_cast<std::uint32_t>(c - '0');
        else if (c >= 'A' && c <= 'F') v = static_cast<std::uint32_t>(c - 'A' + 10);
        else if (c >= 'a' && c <= 'f') v = static_cast<std::uint32_t>(c - 'a' + 10);
        else return false;
        value = value * 16 + v;
    }
    return true;
}
bool ContainsNoCase(std::string_view text, std::string_view lower) {
    const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    return std::search(text.begin(), text.end(), lower.begin(), lower.end(), [&](char a, char b) { return fold(a) == b; }) != text.end();
}
using Names = std::array<std::string, 256>;
bool IsLetterByte(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// Inverts the Unicode character table of an embedded TrueType or OpenType program.
std::unordered_map<std::uint32_t, char32_t> GlyphCharacters(std::string_view d, std::uint32_t& work) {
    std::unordered_map<std::uint32_t, char32_t> out;
    const auto u16 = [&](std::size_t i) { return i + 2 <= d.size() ? CodeValue(d.substr(i, 2)) : 0u; };
    const auto u32 = [&](std::size_t i) { return i + 4 <= d.size() ? CodeValue(d.substr(i, 4)) : 0u; };
    std::size_t cmap = 0;
    for (std::uint32_t i = 0; i < std::min(u16(4), 512u); ++i)
        if (d.substr(std::min(d.size(), std::size_t(12) + i * 16), 4) == "cmap") cmap = u32(12 + i * 16 + 8);
    if (cmap == 0) return out;
    std::size_t best = 0;
    int rank = 0;
    for (std::uint32_t i = 0; i < std::min(u16(cmap + 2), 64u); ++i) {
        const std::size_t record = cmap + 4 + i * 8;
        const auto platform = u16(record), encoding = u16(record + 2);
        const int score = platform == 3 && encoding == 10 ? 4 : platform == 3 && encoding == 1 ? 3 : platform == 0 && encoding != 5 ? 2 : 0;
        if (score > rank) { rank = score; best = cmap + u32(record + 4); }
    }
    if (!rank) return out;
    // Characters arrive in ascending order; the first wins unless it is a private-use one.
    const auto add = [&](std::uint32_t glyph, std::uint32_t character) {
        if (glyph == 0 || character < 0x20) return;
        const auto [it, inserted] = out.try_emplace(glyph, character);
        if (!inserted && it->second >= 0xe000 && it->second < 0xf900) it->second = character;
    };
    const auto format = u16(best);
    if (format == 4) {
        const std::size_t count = u16(best + 6) / 2, ends = best + 14, starts = ends + count * 2 + 2, deltas = starts + count * 2, offsets = deltas + count * 2;
        for (std::size_t s = 0; s < count; ++s) {
            const auto first = u16(starts + s * 2), last = u16(ends + s * 2), delta = u16(deltas + s * 2), offset = u16(offsets + s * 2);
            for (std::uint32_t c = first; c <= last && c != 0xffff && ++work < 200'000; ++c) {
                auto glyph = offset ? u16(offsets + s * 2 + offset + (c - first) * 2) : c;
                if (glyph || !offset) glyph = (glyph + delta) & 0xffff;
                add(glyph, c);
            }
        }
    } else if (format == 6) {
        const auto first = u16(best + 6), count = u16(best + 8);
        for (std::uint32_t i = 0; i < count; ++i) add(u16(best + 10 + i * 2), first + i);
    } else if (format == 12) {
        for (std::uint32_t g = 0; g < std::min(u32(best + 12), 100'000u); ++g) {
            const std::size_t group = best + 16 + std::size_t(g) * 12;
            const auto first = u32(group), last = std::min(u32(group + 4), 0x10ffffu), glyph = u32(group + 8);
            for (std::uint32_t c = first; c <= last && ++work < 400'000; ++c) add(glyph + (c - first), c);
        }
    }
    return out;
}

// Built-in encoding of a Type 1 program: the clear-text "dup <code> /<name> put" entries.
bool Type1Encoding(std::string_view program, Names& names) {
    const auto clear = program.substr(0, std::min(program.find("eexec"), std::size_t(1) << 20));
    auto at = clear.find("/Encoding");
    if (at == std::string_view::npos) return false;
    Lexer lexer(clear, at + 9);
    if (lexer.next(false).isKeyword("StandardEncoding")) {
        for (std::size_t i = 0; i < 256; ++i) names[i] = kStandardEncoding[i];
        return true;
    }
    bool any = false;
    for (int guard = 0; guard < 8192; ++guard) {
        const auto token = lexer.next(false);
        if (token.is(Type::end) || token.isKeyword("def") || token.isKeyword("readonly")) break;
        if (!token.isKeyword("dup")) continue;
        const auto code = lexer.next(false), name = lexer.next(false);
        if (code.is(Type::integer) && code.integer >= 0 && code.integer < 256 && name.is(Type::name)) {
            names[static_cast<std::size_t>(code.integer)] = name.text();
            any = true;
        }
    }
    return any;
}
// Built-in encoding of a bare CFF program (Type1C): header, Name/Top DICT/String INDEX, charset, encoding.
class Cff {
public:
    explicit Cff(std::string_view d) : d_(d) {}
    bool encoding(Names& names) {
        std::size_t at = byte(2);
        std::vector<std::string_view> tops;
        if (!index(at, nullptr) || !index(at, &tops) || !index(at, &strings_) || tops.empty()) return false;
        std::size_t charset = 0, encoding = 0, chars = 0;
        const auto top = tops[0];
        double operand = 0;
        for (std::size_t i = 0; i < top.size();) {
            const unsigned b = static_cast<unsigned char>(top[i++]);
            const auto more = [&] { return i < top.size() ? static_cast<unsigned char>(top[i++]) : 0u; };
            if (b == 12) { if (more() == 30) return false; } // ROS: a CID-keyed program has no encoding
            else if (b <= 21) {
                const auto value = operand >= 0 && operand < 4e9 ? static_cast<std::size_t>(operand) : 0;
                if (b == 15) charset = value;
                else if (b == 16) encoding = value;
                else if (b == 17) chars = value;
            } else if (b == 28) { const unsigned h = more(); operand = static_cast<std::int16_t>(h << 8 | more()); }
            else if (b == 29) { std::uint32_t v = 0; for (int k = 0; k < 4; ++k) v = v << 8 | more(); operand = static_cast<std::int32_t>(v); }
            else if (b == 30) { while (i < top.size() && (static_cast<unsigned char>(top[i]) & 15) != 15) ++i; ++i; }
            else if (b >= 32 && b <= 246) operand = static_cast<int>(b) - 139;
            else if (b >= 247 && b <= 250) operand = (static_cast<int>(b) - 247) * 256 + static_cast<int>(more()) + 108;
            else if (b >= 251 && b <= 254) operand = -(static_cast<int>(b) - 251) * 256 - static_cast<int>(more()) - 108;
        }
        if (encoding == 0) { for (std::size_t i = 0; i < 256; ++i) names[i] = kStandardEncoding[i]; return true; }
        if (encoding == 1) { for (std::size_t i = 0; i < 256; ++i) names[i] = kMacExpertEncoding[i]; return true; }
        const std::size_t glyphs = std::min<std::size_t>(word(chars), 65535);
        std::vector<unsigned> sids(1, 0); // glyph index -> string id
        if (charset > 2) {
            const unsigned format = byte(charset);
            std::size_t p = charset + 1;
            while (sids.size() < glyphs && p < d_.size()) {
                const unsigned first = word(p);
                p += 2;
                unsigned left = 0;
                if (format == 1) left = byte(p++);
                else if (format == 2) { left = word(p); p += 2; }
                for (unsigned k = 0; k <= left && sids.size() < glyphs; ++k) sids.push_back(first + k);
            }
        } else while (sids.size() < glyphs) sids.push_back(static_cast<unsigned>(sids.size())); // ISOAdobe
        const auto name = [&](unsigned sid) {
            if (sid < std::size(kCffStandardStrings)) return std::string(kCffStandardStrings[sid]);
            sid -= static_cast<unsigned>(std::size(kCffStandardStrings));
            return sid < strings_.size() ? std::string(strings_[sid]) : std::string();
        };
        const auto glyph = [&](unsigned code, std::size_t g) { if (g < sids.size()) names[code & 255] = name(sids[g]); };
        const unsigned format = byte(encoding), count = byte(encoding + 1);
        std::size_t p = encoding + 2, g = 1;
        for (unsigned i = 0; i < count; ++i) {
            const unsigned first = byte(p++);
            const unsigned left = (format & 127) == 1 ? byte(p++) : 0;
            for (unsigned k = 0; k <= left; ++k) glyph(first + k, g++);
        }
        if (format & 128)
            for (unsigned i = byte(p++); i > 0; --i, p += 3) names[byte(p)] = name(word(p + 1));
        return true;
    }

private:
    unsigned byte(std::size_t i) const { return i < d_.size() ? static_cast<unsigned char>(d_[i]) : 0u; }
    unsigned word(std::size_t i) const { return byte(i) << 8 | byte(i + 1); }
    bool index(std::size_t& at, std::vector<std::string_view>* out) const {
        const unsigned count = word(at), size = byte(at + 2);
        if (at + 2 > d_.size()) return false;
        if (count == 0) { at += 2; return true; }
        if (size < 1 || size > 4) return false;
        const std::size_t offsets = at + 3, base = offsets + std::size_t(count + 1) * size - 1;
        const auto offset = [&](std::size_t i) { std::size_t v = 0; for (unsigned k = 0; k < size; ++k) v = v << 8 | byte(offsets + i * size + k); return v; };
        std::size_t previous = offset(0);
        for (std::size_t i = 1; i <= count; ++i) {
            const std::size_t next = offset(i);
            if (previous < 1 || next < previous || base + next > d_.size()) return false;
            if (out) out->push_back(d_.substr(base + previous, next - previous));
            previous = next;
        }
        at = base + previous;
        return true;
    }
    std::string_view d_;
    std::vector<std::string_view> strings_;
};
enum class Core { none, courier, helvetica, helveticaBold, times, timesBold, timesItalic, timesBoldItalic, symbol, zapf };
Core CoreFont(std::string_view name, bool bold, bool italic) {
    if (name.size() > 7 && name[6] == '+') name.remove_prefix(7);
    if (ContainsNoCase(name, "zapfdingbats")) return Core::zapf;
    if (name.substr(0, 6) == "Symbol") return Core::symbol;
    if (ContainsNoCase(name, "courier")) return Core::courier;
    if (ContainsNoCase(name, "helvetica") || ContainsNoCase(name, "arial")) return bold ? Core::helveticaBold : Core::helvetica;
    if (ContainsNoCase(name, "times")) return bold ? (italic ? Core::timesBoldItalic : Core::timesBold) : (italic ? Core::timesItalic : Core::times);
    return Core::none;
}
double CoreWidth(Core core, std::string_view name) {
    if (core == Core::courier) return 0.6;
    if (core == Core::symbol || core == Core::zapf) {
        const auto find = [&](const auto& table) {
            for (const auto& g : table) if (g.name == name) return g.width / 1000.0;
            return 0.0;
        };
        return core == Core::symbol ? find(kSymbolWidths) : find(kZapfWidths);
    }
    const auto end = std::end(kGlyphWidths);
    const auto it = std::lower_bound(std::begin(kGlyphWidths), end, name, [](const GlyphWidth& g, std::string_view n) { return g.name < n; });
    if (it == end || it->name != name) return 0;
    switch (core) {
        case Core::helveticaBold: return it->helveticaBold / 1000.0;
        case Core::times: return it->times / 1000.0;
        case Core::timesBold: return it->timesBold / 1000.0;
        case Core::timesItalic: return it->timesItalic / 1000.0;
        case Core::timesBoldItalic: return it->timesBoldItalic / 1000.0;
        default: return it->helvetica / 1000.0;
    }
}
}

void AppendUtf8(std::string& out, char32_t c) {
    if (c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) c = 0xfffd;
    if (c < 0x80) out.push_back(static_cast<char>(c));
    else if (c < 0x800) { out.push_back(static_cast<char>(0xc0 | (c >> 6))); out.push_back(static_cast<char>(0x80 | (c & 63))); }
    else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xe0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 63)));
        out.push_back(static_cast<char>(0x80 | (c & 63)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (c >> 18)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12) & 63)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 63)));
        out.push_back(static_cast<char>(0x80 | (c & 63)));
    }
}
bool GlyphText(std::string_view name, std::string& out) {
    out.clear();
    if (const auto text = Find(name); !text.empty()) { out = text; return true; }
    if (const auto dot = name.find('.'); dot != std::string_view::npos) name = name.substr(0, dot);
    while (!name.empty()) {
        const auto split = name.find('_');
        const auto part = name.substr(0, split);
        name = split == std::string_view::npos ? std::string_view() : name.substr(split + 1);
        std::uint32_t value = 0;
        if (const auto text = Find(part); !text.empty()) out += text;
        else if (part.size() >= 7 && part.substr(0, 3) == "uni" && part.size() % 4 == 3 && part.size() < 64) {
            for (std::size_t i = 3; i < part.size(); i += 4) {
                if (!HexNumber(part.substr(i, 4), value)) { out.clear(); return false; }
                AppendUtf8(out, value);
            }
        } else if (part.size() >= 5 && part.size() <= 7 && part[0] == 'u' && HexNumber(part.substr(1), value)) AppendUtf8(out, value);
        else { out.clear(); return false; }
    }
    return !out.empty();
}

void CMap::parse(std::string_view data) {
    Lexer lexer(data);
    std::vector<Object> operands;
    enum class Section { none, codespace, bfchar, bfrange, cidchar, cidrange } section = Section::none;
    Object previous;
    for (;;) {
        auto token = lexer.next(false);
        if (token.is(Type::end) || weight() > kMaximumCMapEntries) break;
        if (token.is(Type::keyword)) {
            const auto word = token.text();
            section = word == "begincodespacerange" ? Section::codespace : word == "beginbfchar" ? Section::bfchar
                    : word == "beginbfrange" ? Section::bfrange : word == "begincidchar" ? Section::cidchar
                    : word == "begincidrange" ? Section::cidrange : Section::none;
            operands.clear();
            if (word == "usecmap" && previous.is(Type::name) && previous.text().substr(0, 8) == "Identity" && cids_.empty())
                cids_.push_back({0, 0xffff, 0, 0});
            previous = {};
            continue;
        }
        if (previous.isName("WMode") && token.is(Type::integer)) vertical = token.integer == 1;
        previous = token;
        if (section == Section::none) continue;
        operands.push_back(std::move(token));
        const std::size_t need = section == Section::bfrange || section == Section::cidrange ? 3 : 2;
        if (operands.size() < need) continue;
        const auto& a = operands[0];
        const auto& b = operands[1];
        const auto serial = static_cast<std::uint32_t>(weight());
        if (a.is(Type::string) && !a.text().empty()) {
            const auto low = CodeValue(a.text());
            const auto value = [](const Object& o) {
                if (o.is(Type::string)) return FromUtf16(o.text());
                std::string utf8;
                std::u32string out;
                if (o.is(Type::name) && GlyphText(o.text(), utf8))
                    for (std::size_t i = 0; i < utf8.size();) { // names map to at most a few code points
                        const auto c = static_cast<unsigned char>(utf8[i]);
                        const unsigned n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
                        char32_t u = n == 1 ? c : c & (0xffu >> (n + 1));
                        for (unsigned k = 1; k < n && i + k < utf8.size(); ++k) u = u << 6 | (static_cast<unsigned char>(utf8[i + k]) & 63u);
                        out.push_back(u);
                        i += n;
                    }
                if (out.empty()) out.push_back(0xfffd); // no usable value: unmapped
                return out;
            };
            switch (section) {
                case Section::codespace:
                    if (b.is(Type::string) && a.text().size() <= 4 && spaces_.size() < 1000)
                        spaces_.push_back({static_cast<unsigned>(a.text().size()), low, CodeValue(b.text())});
                    break;
                case Section::bfchar: text_.push_back({low, low, serial, value(b)}); break;
                case Section::bfrange: {
                    if (!b.is(Type::string)) break;
                    const auto high = CodeValue(b.text());
                    if (high < low) break;
                    if (operands[2].is(Type::array)) {
                        std::uint32_t code = low;
                        for (const auto& item : operands[2].items()) {
                            if (code > high || code < low) break;
                            text_.push_back({code, code, serial, value(item)});
                            ++code;
                        }
                    } else text_.push_back({low, high, serial, value(operands[2])});
                    break;
                }
                case Section::cidchar:
                    if (b.is(Type::integer)) cids_.push_back({low, low, serial, static_cast<std::uint32_t>(b.integer)});
                    break;
                case Section::cidrange:
                    if (b.is(Type::string) && operands[2].is(Type::integer) && CodeValue(b.text()) >= low)
                        cids_.push_back({low, CodeValue(b.text()), serial, static_cast<std::uint32_t>(operands[2].integer)});
                    break;
                default: break;
            }
        }
        operands.clear();
    }
}
namespace {
// Ranges sorted by low may overlap; the last one that holds a code wins. parent is the index
// plus one of the nearest earlier range that ends later, so a lookup skips every short range.
template <class Range> void Nest(std::vector<Range>& ranges) {
    for (std::size_t i = 0; i < ranges.size(); ++i) {
        auto p = static_cast<std::uint32_t>(i);
        while (p && ranges[p - 1].high <= ranges[i].high) p = ranges[p - 1].parent;
        ranges[i].parent = p;
    }
}
template <class Range> const Range* Lookup(const std::vector<Range>& ranges, std::uint32_t code) {
    const auto it = std::upper_bound(ranges.begin(), ranges.end(), code, [](std::uint32_t c, const Range& r) { return c < r.low; });
    auto p = static_cast<std::uint32_t>(it - ranges.begin());
    for (int steps = 0; p && steps < 64; ++steps) {
        const auto& range = ranges[p - 1];
        if (range.high >= code) return &range;
        p = range.parent;
    }
    return nullptr;
}
}
void CMap::finish() {
    const auto order = [](const auto& a, const auto& b) { return a.low != b.low ? a.low < b.low : a.serial < b.serial; };
    std::stable_sort(text_.begin(), text_.end(), order);
    std::stable_sort(cids_.begin(), cids_.end(), order);
    Nest(text_);
    Nest(cids_);
}
bool CMap::text(std::uint32_t code, std::string& out) const {
    out.clear();
    if (identity) {
        if (code == 0 || (code >= 0xd800 && code < 0xe000)) return false;
        AppendUtf8(out, code);
        return true;
    }
    const auto* range = Lookup(text_, code);
    if (!range) return false;
    for (std::size_t i = 0; i < range->value.size(); ++i) {
        char32_t c = range->value[i];
        if (i + 1 == range->value.size()) c += code - range->low;
        if (c == 0 && range->value.size() == 1) return false;
        AppendUtf8(out, c);
    }
    return out != "\xef\xbf\xbd";
}
std::optional<std::uint32_t> CMap::cid(std::uint32_t code) const {
    const auto* range = Lookup(cids_, code);
    if (!range) return std::nullopt;
    return range->cid + (code - range->low);
}
unsigned CMap::codeLength(std::string_view data) const {
    if (spaces_.empty()) return 0;
    unsigned shortest = 4;
    for (unsigned length = 1; length <= 4 && length <= data.size(); ++length) {
        const auto code = CodeValue(data.substr(0, length));
        for (const auto& space : spaces_) {
            shortest = std::min(shortest, space.length);
            if (space.length != length) continue;
            bool inside = true; // every byte lies inside its own range
            for (unsigned i = 0; i < length; ++i) {
                const auto at = [&](std::uint32_t v) { return (v >> (8 * i)) & 0xff; };
                inside = inside && at(code) >= at(space.low) && at(code) <= at(space.high);
            }
            if (inside) return length;
        }
    }
    return shortest;
}

std::shared_ptr<const Font> Font::load(const Object& dictionary, Document& document) {
    auto font = std::make_shared<Font>();
    const auto subtype = document.get(dictionary, "Subtype");
    const auto unicode = document.get(dictionary, "ToUnicode");
    if (unicode.is(Type::stream)) {
        std::string data;
        if (document.stream(unicode, data) == Document::StreamStatus::ok) {
            CMap map;
            map.parse(data);
            map.finish();
            if (map.hasText()) font->unicode_ = std::move(map);
        } else ++document.statistics().fontProblems;
    } else if (unicode.is(Type::name) && unicode.text().substr(0, 8) == "Identity") {
        CMap map;
        map.identity = true;
        font->unicode_ = std::move(map);
    }
    if (subtype.isName("Type0")) font->loadComposite(dictionary, document);
    else font->loadSimple(dictionary, document, subtype.text());
    return font;
}
void Font::loadSimple(const Object& dictionary, Document& document, std::string_view subtype) {
    const auto base = document.get(dictionary, "BaseFont");
    const auto descriptor = document.get(dictionary, "FontDescriptor");
    const auto flags = document.get(descriptor, "Flags").whole(0);
    const auto name = base.text();
    bold = ContainsNoCase(name, "bold") || ContainsNoCase(name, "black") || (flags & (1 << 18)) || document.get(descriptor, "FontWeight").number() >= 600;
    italic = ContainsNoCase(name, "italic") || ContainsNoCase(name, "oblique") || (flags & (1 << 6));
    const auto core = CoreFont(name, bold, italic);
    const bool embedded = document.get(descriptor, "FontFile").is(Type::stream) || document.get(descriptor, "FontFile3").is(Type::stream);

    Names names;
    bool assumed = false;
    const auto use = [&](const std::string_view (&table)[256]) { for (std::size_t i = 0; i < 256; ++i) names[i] = table[i]; };
    const auto named = [&](const Object& o) {
        if (o.isName("WinAnsiEncoding")) use(kWinAnsiEncoding);
        else if (o.isName("MacRomanEncoding")) use(kMacRomanEncoding);
        else if (o.isName("StandardEncoding")) use(kStandardEncoding);
        else if (o.isName("MacExpertEncoding")) use(kMacExpertEncoding);
        else return false;
        return true;
    };
    const auto encoding = document.get(dictionary, "Encoding");
    // Symbol and ZapfDingbats keep their own encoding whatever the dictionary names.
    if (core == Core::symbol && !embedded) use(kSymbolEncoding);
    else if (core == Core::zapf && !embedded) use(kZapfDingbatsEncoding);
    else if (!named(encoding) && !(encoding.isDict() && named(document.get(encoding, "BaseEncoding")))) {
        bool builtIn = false;
        std::string program;
        if (subtype == "Type3") builtIn = true; // only Differences name its glyphs
        else if (const auto file = document.get(descriptor, "FontFile"); file.is(Type::stream)) {
            if (document.stream(file, program) == Document::StreamStatus::ok) builtIn = Type1Encoding(program, names);
            else ++document.statistics().fontProblems;
        } else if (const auto file3 = document.get(descriptor, "FontFile3"); file3.is(Type::stream) && document.get(file3, "Subtype").isName("Type1C")) {
            if (document.stream(file3, program) == Document::StreamStatus::ok) builtIn = Cff(program).encoding(names);
            else ++document.statistics().fontProblems;
        }
        if (!builtIn) {
            if (core == Core::symbol) use(kSymbolEncoding);
            else if (core == Core::zapf) use(kZapfDingbatsEncoding);
            else if (subtype == "TrueType") use(kWinAnsiEncoding);
            else use(kStandardEncoding);
            // The Standard encoding is the documented default only for nonsymbolic fonts.
            assumed = core == Core::none && (subtype == "TrueType" || embedded || (flags & 4));
        }
    }
    std::array<bool, 256> stated{};
    if (encoding.isDict()) {
        const auto differences = document.get(encoding, "Differences");
        std::int64_t code = 0;
        document.spend(differences.items().size() * 16);
        for (const auto& raw : differences.items()) {
            const auto item = document.resolve(raw);
            if (item.isNumber()) code = item.whole();
            else if (item.is(Type::name)) {
                if (code >= 0 && code < 256) {
                    names[static_cast<std::size_t>(code)] = item.text().substr(0, 256); // no real glyph name is longer
                    stated[static_cast<std::size_t>(code)] = true;
                }
                if (code < 256) ++code;
            }
        }
    }
    for (std::size_t i = 0; i < 256; ++i) {
        // ZapfDingbats names ("a65") mean something else in every other font.
        if (core == Core::zapf) texts_[i] = Find(names[i], kZapfNames);
        if (texts_[i].empty() && !names[i].empty() && !GlyphText(names[i], texts_[i])) texts_[i].clear();
        assumed_[i] = assumed && !stated[i];
        // Bitmap-font writers name glyphs after their code ("a65", "g65"); printable ASCII only.
        const std::string_view glyph = names[i];
        if (texts_[i].empty() && i >= 32 && i < 127 && glyph.size() > 1 && IsLetterByte(glyph[0]) && glyph.substr(1) == std::to_string(i)) {
            texts_[i] = std::string(1, static_cast<char>(i));
            assumed_[i] = true;
        }
    }
    if (texts_[32].empty() && (names[32].empty() || names[32] == ".notdef")) { // blank by convention
        texts_[32] = " ";
        assumed_[32] = true;
    }

    double scale = 0.001;
    if (subtype == "Type3") {
        const auto matrix = document.get(dictionary, "FontMatrix");
        if (matrix.items().size() == 6) {
            const double a = document.resolve(matrix.items()[0]).number(), b = document.resolve(matrix.items()[1]).number();
            scale = std::sqrt(a * a + b * b);
            if (!(scale > 0 && scale < 1000)) scale = 0.001;
            // Type 3 glyph space is arbitrary; the font box gives the visible size.
            const auto box = document.get(dictionary, "FontBBox");
            const double d = document.resolve(matrix.items()[3]).number();
            if (box.items().size() == 4) {
                const double height = std::fabs((document.resolve(box.items()[3]).number() - document.resolve(box.items()[1]).number()) * d);
                if (height > 0.01 && height < 1000) sizeFactor = height;
            }
        }
    }
    const auto widths = document.get(dictionary, "Widths");
    const auto missing = document.get(descriptor, "MissingWidth").number(0) * scale;
    const auto first = document.get(dictionary, "FirstChar").whole(0);
    const bool haveWidths = !widths.items().empty();
    for (std::size_t i = 0; i < 256; ++i) {
        double w = missing;
        const auto at = static_cast<std::int64_t>(i) - first;
        if (haveWidths && first >= 0 && at >= 0 && static_cast<std::uint64_t>(at) < widths.items().size())
            w = document.resolve(widths.items()[static_cast<std::size_t>(at)]).number() * scale;
        else if (!haveWidths) {
            w = core == Core::none ? 0 : CoreWidth(core, names[i]);
            if (w == 0) w = missing > 0 ? missing : 0.5;
        }
        widths_[i] = std::clamp(w, -20.0, 20.0);
    }
}
void Font::loadWidthRanges(const Object& array, Document& document, bool verticalMetrics) {
    const auto& items = array.items();
    document.spend(items.size() * 16);
    // W: "c [w...]" or "first last w". W2: "c [w1 vx vy ...]" or "first last w1 vx vy".
    const std::size_t step = verticalMetrics ? 3 : 1;
    std::size_t total = 0; // shared arrays may be referenced repeatedly
    for (std::size_t i = 0; i + 1 < items.size();) {
        const auto first = document.resolve(items[i]), second = document.resolve(items[i + 1]);
        if (!first.isNumber() || first.whole() < 0 || first.whole() > 0xffffff) { ++i; continue; }
        WidthRange range{};
        range.low = static_cast<std::uint32_t>(first.whole());
        if (second.is(Type::array)) {
            for (std::size_t k = 0; k < second.items().size() && range.list.size() < 0x10000; k += step)
                range.list.push_back(static_cast<float>(document.resolve(second.items()[k]).number() / 1000));
            range.high = range.low + static_cast<std::uint32_t>(range.list.size()) - 1;
            document.spend(range.list.size() * 16);
            total += range.list.size();
            if (total > kMaximumCMapEntries) break;
            i += 2;
            if (range.list.empty()) continue;
        } else {
            if (i + 1 + step >= items.size()) break;
            if (second.whole(-1) < first.whole() || second.whole() > 0xffffff) { i += 2 + step; continue; }
            range.high = static_cast<std::uint32_t>(second.whole());
            range.width = static_cast<float>(document.resolve(items[i + 2]).number() / 1000);
            i += 2 + step;
        }
        ranges_.push_back(std::move(range));
    }
    std::stable_sort(ranges_.begin(), ranges_.end(), [](const auto& a, const auto& b) { return a.low < b.low; });
    Nest(ranges_);
}
double Font::cidWidth(std::uint32_t cid) const {
    const auto* range = Lookup(ranges_, cid);
    double w = !range ? defaultWidth_ : range->list.empty() ? range->width : range->list[cid - range->low];
    return std::isfinite(w) ? std::clamp(w, -20.0, 20.0) : 0.0;
}
void Font::loadComposite(const Object& dictionary, Document& document) {
    const auto descendants = document.get(dictionary, "DescendantFonts");
    const auto descendant = descendants.is(Type::array) ? (descendants.items().empty() ? Object{} : document.resolve(descendants.items()[0])) : descendants;
    if (!descendant.isDict()) ++document.statistics().fontProblems;
    const auto descriptor = document.get(descendant, "FontDescriptor");
    const auto base = document.get(dictionary, "BaseFont");
    const auto flags = document.get(descriptor, "Flags").whole(0);
    bold = ContainsNoCase(base.text(), "bold") || ContainsNoCase(base.text(), "black") || (flags & (1 << 18));
    italic = ContainsNoCase(base.text(), "italic") || ContainsNoCase(base.text(), "oblique") || (flags & (1 << 6));
    const auto encoding = document.get(dictionary, "Encoding");
    coding_ = Coding::two;
    if (encoding.is(Type::stream)) {
        std::string data;
        if (document.stream(encoding, data) == Document::StreamStatus::ok) {
            CMap map;
            const auto parent = document.get(encoding, "UseCMap");
            map.parse(data);
            map.finish();
            vertical_ = map.vertical || document.get(encoding, "WMode").whole(0) == 1;
            if (map.hasCodespace()) coding_ = Coding::embedded;
            encoding_ = std::move(map);
            cidIsCode_ = false;
            if (parent.is(Type::name) && parent.text().substr(0, 8) == "Identity") cidIsCode_ = true;
        } else ++document.statistics().fontProblems;
    } else if (encoding.is(Type::name)) {
        const auto name = encoding.text();
        vertical_ = name.size() >= 2 && name.substr(name.size() - 2) == "-V";
        if (name == "V") vertical_ = true;
        if (name != "Identity-H" && name != "Identity-V") {
            predefined_ = true;
            cidIsCode_ = false;
            const auto has = [&](std::string_view part) { return name.find(part) != std::string_view::npos; };
            if (has("RKSJ")) coding_ = Coding::shiftJis;
            else if (has("UTF16") || has("UCS2")) coding_ = Coding::utf16;
            else if (has("UTF8")) coding_ = Coding::utf8;
            else if (has("CNS-EUC")) coding_ = Coding::eucTw;
            else if (has("EUC")) coding_ = Coding::euc;
            else if (has("GBK") || has("B5") || has("ETen") || has("HKscs") || has("KSCms") || has("CP950") || has("KSC-Johab")) coding_ = Coding::gbk;
        }
    } else ++document.statistics().fontProblems;
    if (!unicode_) {
        // Without ToUnicode the embedded program's own character table names its glyphs.
        auto file = document.get(descriptor, "FontFile2");
        if (!file.is(Type::stream)) file = document.get(descriptor, "FontFile3");
        std::string program;
        const auto map = document.get(descendant, "CIDToGIDMap");
        if ((cidIsCode_ || encoding_) && document.get(descendant, "Subtype").isName("CIDFontType2") && file.is(Type::stream)
            && document.stream(file, program) == Document::StreamStatus::ok) {
            std::uint32_t work = 0;
            glyphText_ = GlyphCharacters(program, work);
            document.spend(std::uint64_t(work) * 16);
            if (map.is(Type::stream) && document.stream(map, cidToGlyph_) != Document::StreamStatus::ok) glyphText_.clear();
        }
    }
    if (vertical_) {
        const auto metrics = document.get(descendant, "DW2");
        defaultWidth_ = metrics.items().size() == 2 ? document.resolve(metrics.items()[1]).number(-1000) / 1000 : -1.0;
        loadWidthRanges(document.get(descendant, "W2"), document, true);
    } else {
        defaultWidth_ = document.get(descendant, "DW").number(1000) / 1000;
        loadWidthRanges(document.get(descendant, "W"), document, false);
    }
}
Code Font::next(std::string_view data, std::string& text) const {
    Code code;
    const auto lead = static_cast<unsigned char>(data[0]);
    switch (coding_) {
        case Coding::simple: code.length = 1; break;
        case Coding::two: code.length = 2; break;
        case Coding::embedded: code.length = std::max(1u, encoding_->codeLength(data)); break;
        case Coding::shiftJis: code.length = lead <= 0x80 || (lead >= 0xa0 && lead <= 0xdf) || lead >= 0xfd ? 1 : 2; break;
        case Coding::euc: code.length = lead <= 0x80 ? 1 : 2; break;
        case Coding::eucTw: code.length = lead <= 0x80 ? 1 : lead == 0x8e ? 4 : 2; break;
        case Coding::gbk: code.length = lead <= 0x80 || lead == 0xff ? 1 : 2; break;
        case Coding::utf8: code.length = lead < 0xc0 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4; break;
        case Coding::utf16: code.length = lead >= 0xd8 && lead <= 0xdb ? 4 : 2; break;
    }
    code.length = static_cast<unsigned>(std::min<std::size_t>(code.length, data.size()));
    code.value = CodeValue(data.substr(0, code.length));
    code.space = code.length == 1 && code.value == 32;
    text.clear();
    const bool mapped = unicode_ && unicode_->text(code.value, text);
    if (coding_ == Coding::simple) {
        code.width = widths_[code.value];
        if (mapped && (!text.empty() || texts_[code.value].empty())) code.mapping = Mapping::mapped;
        else if (!texts_[code.value].empty()) {
            text = texts_[code.value];
            code.mapping = assumed_[code.value] ? Mapping::assumed : Mapping::mapped;
        }
        return code;
    }
    std::optional<std::uint32_t> cid;
    if (encoding_) cid = encoding_->cid(code.value);
    if (!cid && cidIsCode_) cid = code.value;
    code.width = cid ? cidWidth(*cid) : defaultWidth_;
    code.mapping = mapped ? Mapping::mapped : predefined_ ? Mapping::unmappedPredefined : Mapping::unmapped;
    if (!mapped && cid && !glyphText_.empty()) {
        auto glyph = *cid;
        if (!cidToGlyph_.empty()) glyph = std::size_t(glyph) * 2 + 2 <= cidToGlyph_.size() ? CodeValue(std::string_view(cidToGlyph_).substr(std::size_t(glyph) * 2, 2)) : 0;
        if (const auto it = glyphText_.find(glyph); it != glyphText_.end()) {
            AppendUtf8(text, it->second);
            code.mapping = Mapping::fontTable;
        }
    }
    return code;
}
} // namespace arken::fmt::pdf::detail
