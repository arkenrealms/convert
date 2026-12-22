#include "detail.hpp"
#include <algorithm>
#include <set>

namespace arken::fmt::pdfw::detail {
namespace {
constexpr std::uint16_t standardWidths[standardFontCount][256] = {
#include "afm_widths.inc"
};
constexpr std::string_view standardNames[standardFontCount] = {
    "Helvetica", "Helvetica-Bold", "Helvetica-Oblique", "Helvetica-BoldOblique",
    "Times-Roman", "Times-Bold", "Times-Italic", "Times-BoldItalic",
    "Courier", "Courier-Bold", "Courier-Oblique", "Courier-BoldOblique"};
// Codes 0x80..0x9F of Windows-1252; 0 = undefined.
constexpr char16_t upperControls[32] = {0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0, 0x017D, 0, 0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A,
    0x0153, 0, 0x017E, 0x0178};

std::uint32_t U16(std::span<const unsigned char> t, std::size_t at) {
    if (at + 2 > t.size()) Stop(Error::font_invalid);
    return (std::uint32_t{t[at]} << 8) | t[at + 1];
}
std::uint32_t U32(std::span<const unsigned char> t, std::size_t at) { return (U16(t, at) << 16) | U16(t, at + 2); }
int S16(std::span<const unsigned char> t, std::size_t at) {
    const auto value = static_cast<int>(U16(t, at));
    return value >= 0x8000 ? value - 0x10000 : value;
}
void Put16(std::string& out, std::uint32_t value) {
    out += static_cast<char>((value >> 8) & 0xff);
    out += static_cast<char>(value & 0xff);
}
void Put32(std::string& out, std::uint32_t value) { Put16(out, value >> 16); Put16(out, value & 0xffff); }
void Patch16(std::string& out, std::size_t at, std::uint32_t value) {
    if (at + 2 > out.size()) Stop(Error::font_invalid);
    out[at] = static_cast<char>((value >> 8) & 0xff);
    out[at + 1] = static_cast<char>(value & 0xff);
}
std::uint32_t Checksum(std::string_view data) {
    std::uint32_t sum = 0;
    for (std::size_t i = 0; i < data.size(); ++i) sum += std::uint32_t{static_cast<unsigned char>(data[i])} << (24 - 8 * (i & 3));
    return sum;
}
std::string Copy(std::span<const unsigned char> table) {
    return std::string(reinterpret_cast<const char*>(table.data()), table.size());
}
// Calls visit(offset of the component's glyph index) for each component of a composite glyph.
template <class Visit> void Components(std::span<const unsigned char> glyph, Visit&& visit) {
    if (glyph.size() < 10 || S16(glyph, 0) >= 0) return;
    for (std::size_t at = 10;;) {
        const auto flags = U16(glyph, at);
        visit(at + 2);
        at += 4 + (flags & 1 ? 4 : 2);
        if (flags & 0x0008) at += 2;
        else if (flags & 0x0040) at += 4;
        else if (flags & 0x0080) at += 8;
        if (!(flags & 0x0020)) return;
    }
}
}

std::string_view StandardFontName(std::uint8_t font) { return standardNames[font % standardFontCount]; }
std::uint16_t StandardWidth(std::uint8_t font, std::uint8_t code) { return standardWidths[font % standardFontCount][code]; }
std::uint8_t WinAnsi(char32_t c) {
    if ((c >= 0x20 && c <= 0x7E) || (c >= 0xA0 && c <= 0xFF)) return static_cast<std::uint8_t>(c);
    for (std::size_t i = 0; i < 32 && c > 0xFF; ++i)
        if (static_cast<char32_t>(upperControls[i]) == c) return static_cast<std::uint8_t>(0x80 + i);
    return 0;
}
char32_t PlainLetter(char32_t c) {
    if (c >= 0xFF01 && c <= 0xFF5E) return c - 0xFF01 + '!';
    if (c >= 0x1D400 && c <= 0x1D6A3) {
        const auto letter = (c - 0x1D400) % 52;
        return letter < 26 ? 'A' + letter : 'a' + letter - 26;
    }
    if (c >= 0x1D6A8 && c <= 0x1D7CB) {
        const auto letter = (c - 0x1D6A8) % 58;
        constexpr char16_t variants[] = {0x2202, 0x03F5, 0x03D1, 0x03F0, 0x03D5, 0x03F1, 0x03D6};
        if (letter == 17) return 0x03F4;
        if (letter < 25) return 0x0391 + letter;
        if (letter == 25) return 0x2207;
        return letter < 51 ? 0x03B1 + letter - 26 : variants[letter - 51];
    }
    if (c >= 0x1D7CE && c <= 0x1D7FF) return '0' + (c - 0x1D7CE) % 10;
    return c;
}

Face::Face(std::span<const unsigned char> data) : data_(data) {
    head_ = table("head");
    hhea_ = table("hhea");
    maxp_ = table("maxp");
    hmtx_ = table("hmtx");
    loca_ = table("loca");
    glyf_ = table("glyf");
    unitsPerEm_ = U16(head_, 18);
    xMin = S16(head_, 36);
    yMin = S16(head_, 38);
    xMax = S16(head_, 40);
    yMax = S16(head_, 42);
    longOffsets_ = U16(head_, 50) != 0;
    ascent = S16(hhea_, 4);
    descent = S16(hhea_, 6);
    metrics_ = U16(hhea_, 34);
    glyphs_ = U16(maxp_, 4);
    if (!unitsPerEm_ || !glyphs_ || !metrics_ || metrics_ > glyphs_ || hmtx_.size() < metrics_ * 4u + (glyphs_ - metrics_) * 2u)
        Stop(Error::font_invalid);
    const auto cmap = table("cmap");
    const auto count = U16(cmap, 2);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto platform = U16(cmap, 4 + i * 8), encoding = U16(cmap, 6 + i * 8);
        const auto offset = U32(cmap, 8 + i * 8);
        if (platform != 3 || offset >= cmap.size()) continue;
        const auto format = U16(cmap, offset);
        if (encoding == 1 && format == 4) cmap4_ = cmap.subspan(offset);
        if (encoding == 10 && format == 12) cmap12_ = cmap.subspan(offset);
    }
    if (cmap4_.empty()) Stop(Error::font_invalid);
}
Face::Table Face::table(std::string_view tag, bool required) const {
    const auto count = U16(data_, 4);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::size_t at = 12 + i * std::size_t{16};
        if (at + 16 > data_.size()) break;
        if (!std::equal(tag.begin(), tag.end(), data_.begin() + static_cast<std::ptrdiff_t>(at),
                [](char a, unsigned char b) { return static_cast<unsigned char>(a) == b; })) continue;
        const std::size_t offset = U32(data_, at + 8), length = U32(data_, at + 12);
        if (offset > data_.size() || length > data_.size() - offset) break;
        return data_.subspan(offset, length);
    }
    if (required) Stop(Error::font_invalid);
    return {};
}
std::uint16_t Face::glyph(char32_t c) const {
    std::uint32_t found = 0;
    if (c <= 0xFFFF) {
        const std::size_t segments = U16(cmap4_, 6) / 2;
        std::size_t low = 0, high = segments;
        while (low < high) { // first segment whose end code is >= c
            const auto middle = (low + high) / 2;
            if (U16(cmap4_, 14 + middle * 2) < c) low = middle + 1;
            else high = middle;
        }
        if (low < segments) {
            const auto starts = 16 + segments * 2, deltas = starts + segments * 2, ranges = deltas + segments * 2;
            const auto start = U16(cmap4_, starts + low * 2), delta = U16(cmap4_, deltas + low * 2), range = U16(cmap4_, ranges + low * 2);
            if (start <= c) {
                if (!range) found = (c + delta) & 0xFFFF;
                else {
                    found = U16(cmap4_, ranges + low * 2 + range + (c - start) * 2);
                    if (found) found = (found + delta) & 0xFFFF;
                }
            }
        }
    } else if (!cmap12_.empty()) {
        std::size_t low = 0, high = U32(cmap12_, 12);
        while (low < high) { // first group whose end code is >= c
            const auto middle = (low + high) / 2;
            if (U32(cmap12_, 16 + middle * 12 + 4) < c) low = middle + 1;
            else high = middle;
        }
        if (low < U32(cmap12_, 12) && U32(cmap12_, 16 + low * 12) <= c)
            found = U32(cmap12_, 16 + low * 12 + 8) + static_cast<std::uint32_t>(c) - U32(cmap12_, 16 + low * 12);
    }
    return found < glyphs_ ? static_cast<std::uint16_t>(found) : std::uint16_t{0};
}
int Face::scaled(int fontUnits) const {
    const int em = static_cast<int>(unitsPerEm_);
    return fontUnits >= 0 ? (fontUnits * 1000 + em / 2) / em : -((-fontUnits * 1000 + em / 2) / em);
}
std::uint16_t Face::advance(std::uint16_t glyph) const {
    const auto index = std::min<std::uint32_t>(glyph, metrics_ - 1);
    return static_cast<std::uint16_t>(std::min(scaled(static_cast<int>(U16(hmtx_, index * std::size_t{4}))), 0xFFFF));
}
Face::Table Face::outline(std::uint16_t glyph) const {
    if (glyph >= glyphs_) Stop(Error::font_invalid);
    const std::size_t begin = longOffsets_ ? U32(loca_, glyph * std::size_t{4}) : U16(loca_, glyph * std::size_t{2}) * std::size_t{2};
    const std::size_t end = longOffsets_ ? U32(loca_, glyph * std::size_t{4} + 4) : U16(loca_, glyph * std::size_t{2} + 2) * std::size_t{2};
    if (begin > end || end > glyf_.size()) Stop(Error::font_invalid);
    return glyf_.subspan(begin, end - begin);
}
std::string Face::subset(const std::vector<std::uint16_t>& glyphs, std::unordered_map<std::uint16_t, std::uint16_t>& mapping) const {
    std::set<std::uint16_t> kept{0};
    std::vector<std::uint16_t> pending(glyphs.begin(), glyphs.end());
    pending.push_back(0);
    kept.insert(glyphs.begin(), glyphs.end());
    while (!pending.empty()) {
        const auto outlineBytes = outline(pending.back());
        pending.pop_back();
        Components(outlineBytes, [&](std::size_t at) {
            const auto component = static_cast<std::uint16_t>(U16(outlineBytes, at));
            if (kept.insert(component).second) pending.push_back(component);
        });
    }
    mapping.clear();
    for (const auto old : kept) mapping.emplace(old, static_cast<std::uint16_t>(mapping.size()));
    std::string glyf, loca, hmtx;
    for (const auto old : kept) {
        Put32(loca, static_cast<std::uint32_t>(glyf.size()));
        const auto source = outline(old);
        auto copy = Copy(source);
        Components(source, [&](std::size_t at) { Patch16(copy, at, mapping.at(static_cast<std::uint16_t>(U16(source, at)))); });
        glyf += copy;
        glyf.append((4 - glyf.size() % 4) % 4, '\0');
        const auto metric = std::min<std::uint32_t>(old, metrics_ - 1);
        Put16(hmtx, U16(hmtx_, metric * std::size_t{4}));
        Put16(hmtx, old < metrics_ ? U16(hmtx_, old * std::size_t{4} + 2) : U16(hmtx_, metrics_ * std::size_t{4} + (old - metrics_) * std::size_t{2}));
    }
    Put32(loca, static_cast<std::uint32_t>(glyf.size()));
    auto head = Copy(head_), hhea = Copy(hhea_), maxp = Copy(maxp_);
    Patch16(head, 8, 0);
    Patch16(head, 10, 0);
    Patch16(head, 50, 1);
    Patch16(hhea, 34, static_cast<std::uint32_t>(kept.size()));
    Patch16(maxp, 4, static_cast<std::uint32_t>(kept.size()));
    // Table directory in tag order.
    std::vector<std::pair<std::string_view, std::string>> tables;
    tables.emplace_back("cvt ", Copy(table("cvt ", false)));
    tables.emplace_back("fpgm", Copy(table("fpgm", false)));
    tables.emplace_back("glyf", std::move(glyf));
    tables.emplace_back("head", std::move(head));
    tables.emplace_back("hhea", std::move(hhea));
    tables.emplace_back("hmtx", std::move(hmtx));
    tables.emplace_back("loca", std::move(loca));
    tables.emplace_back("maxp", std::move(maxp));
    tables.emplace_back("prep", Copy(table("prep", false)));
    std::erase_if(tables, [](const auto& entry) { return entry.second.empty() && entry.first != "glyf"; });
    std::string out;
    const auto count = static_cast<std::uint32_t>(tables.size());
    std::uint32_t power = 1, exponent = 0;
    while (power * 2 <= count) { power *= 2; ++exponent; }
    Put32(out, 0x00010000);
    Put16(out, count);
    Put16(out, power * 16);
    Put16(out, exponent);
    Put16(out, (count - power) * 16);
    std::size_t offset = 12 + tables.size() * 16, headAt = 0;
    for (auto& [tag, body] : tables) {
        const auto length = body.size();
        body.append((4 - length % 4) % 4, '\0');
        out += tag;
        Put32(out, Checksum(body));
        Put32(out, static_cast<std::uint32_t>(offset));
        Put32(out, static_cast<std::uint32_t>(length));
        if (tag == "head") headAt = offset;
        offset += body.size();
    }
    for (const auto& entry : tables) out += entry.second;
    const std::uint32_t adjustment = 0xB1B0AFBAu - Checksum(out);
    Patch16(out, headAt + 8, adjustment >> 16);
    Patch16(out, headAt + 10, adjustment & 0xffff);
    return out;
}

Embedded::Embedded(std::string_view name, std::span<const unsigned char> data, bool monospace, bool bold)
    : name_(name), face_(data), monospace_(monospace), bold_(bold) {
    replacement_ = face_.glyph(0xFFFD);
}
Embedded::Code Embedded::code(char32_t c) {
    if (const auto it = cids_.find(c); it != cids_.end()) return {it->second, entries_[it->second - 1u].width};
    auto glyph = face_.glyph(c);
    if (!glyph) glyph = face_.glyph(PlainLetter(c));
    if (!glyph && entries_.size() >= 50'000) {
        // Far more distinct missing characters than any script: let the rest share one code.
        if (!shared_) {
            entries_.push_back({0xFFFD, replacement_, face_.advance(replacement_)});
            shared_ = static_cast<std::uint16_t>(entries_.size());
        }
        return {shared_, entries_[shared_ - 1u].width};
    }
    const auto drawn = glyph ? glyph : replacement_;
    entries_.push_back({c, drawn, face_.advance(drawn)});
    const auto cid = static_cast<std::uint16_t>(entries_.size());
    cids_.emplace(c, cid);
    return {cid, entries_.back().width};
}
void Embedded::write(File& file, int id) const {
    std::vector<std::uint16_t> glyphs;
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (const auto& entry : entries_) {
        glyphs.push_back(entry.glyph);
        hash = (hash ^ entry.scalar) * 0x100000001b3ull;
    }
    std::sort(glyphs.begin(), glyphs.end());
    glyphs.erase(std::unique(glyphs.begin(), glyphs.end()), glyphs.end());
    std::unordered_map<std::uint16_t, std::uint16_t> mapping;
    const auto program = face_.subset(glyphs, mapping);
    std::string name = "/";
    for (int i = 0; i < 6; ++i) {
        name += static_cast<char>('A' + (hash >> 20) % 26);
        hash = (hash ^ (hash >> 31)) * 0x100000001b3ull;
    }
    name += "+" + name_;
    const int descendant = file.reserve(), descriptor = file.reserve(), fontFile = file.reserve(), gids = file.reserve(), unicode = file.reserve();
    const auto reference = [](int object) { return std::to_string(object) + " 0 R"; };
    file.object(id, "<< /Type /Font /Subtype /Type0 /BaseFont " + name + " /Encoding /Identity-H /DescendantFonts [" + reference(descendant)
        + "] /ToUnicode " + reference(unicode) + " >>");
    std::string widths, map(2, '\0');
    for (const auto& entry : entries_) {
        widths += (widths.empty() ? "" : " ") + std::to_string(entry.width);
        Put16(map, mapping.at(entry.glyph));
    }
    file.object(descendant, "<< /Type /Font /Subtype /CIDFontType2 /BaseFont " + name
        + " /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> /FontDescriptor " + reference(descriptor)
        + " /DW " + std::to_string(face_.advance(0)) + " /W [1 [" + widths + "]] /CIDToGIDMap " + reference(gids) + " >>");
    const auto number = [&](int units) { return std::to_string(face_.scaled(units)); };
    file.object(descriptor, "<< /Type /FontDescriptor /FontName " + name + " /Flags " + (monospace_ ? "5" : "4") + " /FontBBox ["
        + number(face_.xMin) + " " + number(face_.yMin) + " " + number(face_.xMax) + " " + number(face_.yMax) + "] /ItalicAngle 0 /Ascent "
        + number(face_.ascent) + " /Descent " + number(face_.descent) + " /CapHeight 729 /StemV " + (bold_ ? "140" : "80")
        + " /FontFile2 " + reference(fontFile) + " >>");
    file.stream(fontFile, "/Length1 " + std::to_string(program.size()), program);
    file.stream(gids, "", map);
    std::string cmap = "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n"
        "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n"
        "1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n";
    for (std::size_t i = 0; i < entries_.size(); i += 100) {
        const auto last = std::min(i + 100, entries_.size());
        cmap += std::to_string(last - i) + " beginbfchar\n";
        for (auto e = i; e < last; ++e) {
            cmap += '<';
            AppendHex(cmap, static_cast<std::uint32_t>(e + 1), 4);
            cmap += "> <";
            AppendUtf16Hex(cmap, entries_[e].scalar);
            cmap += ">\n";
        }
        cmap += "endbfchar\n";
    }
    cmap += "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n";
    file.stream(unicode, "", cmap);
}
} // namespace arken::fmt::pdfw::detail
