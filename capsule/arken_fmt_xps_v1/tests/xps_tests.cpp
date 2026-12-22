#include "arken_fmt_xps_v1/xps.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <unistd.h>

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include <stb_image_write.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace {
namespace xps = arken::fmt::xps;
namespace doc = arken::document::v1;
namespace registry = arken::file_conversion::v1::registry;
using xps::Error;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
std::span<const std::byte> Raw(const std::string& s) { return std::as_bytes(std::span(s)); }

// ---- ZIP writer -------------------------------------------------------------
struct Member {
    std::string name, body;
    int method = 8;
    std::uint16_t flags = 0;
    std::int64_t declaredSize = -1; // lie about the expanded size
};
struct ZipShape { bool zip64 = false, descriptors = false; };
void Put(std::string& to, std::uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) to.push_back(static_cast<char>(static_cast<unsigned char>(value >> (8 * i))));
}
std::uint32_t Crc(const std::string& body) {
    std::uint32_t crc = 0xffffffffu;
    for (const char c : body) {
        crc ^= static_cast<unsigned char>(c);
        for (int k = 0; k < 8; ++k) crc = (crc & 1) ? 0xedb88320u ^ (crc >> 1) : crc >> 1;
    }
    return ~crc;
}
std::string Deflate(const std::string& body) {
    std::vector<unsigned char> in(body.begin(), body.end());
    in.push_back(0);
    int length = 0;
    auto* data = stbi_zlib_compress(in.data(), static_cast<int>(body.size()), &length, 8);
    if (!data) throw std::runtime_error("deflate");
    std::string out(reinterpret_cast<char*>(data) + 2, static_cast<std::size_t>(length) - 6); // no zlib header, no Adler-32
    std::free(data);
    return out;
}
std::string Zip(const std::vector<Member>& members, ZipShape shape = {}) {
    std::string out, directory;
    for (const auto& m : members) {
        const auto data = m.method == 8 ? Deflate(m.body) : m.body;
        const auto offset = out.size();
        const auto crc = Crc(m.body);
        const std::uint64_t size = m.declaredSize >= 0 ? static_cast<std::uint64_t>(m.declaredSize) : m.body.size();
        const auto flags = static_cast<std::uint16_t>(m.flags | (shape.descriptors ? 8 : 0));
        std::string head;
        Put(head, 45, 2); Put(head, flags, 2); Put(head, static_cast<std::uint64_t>(m.method), 2); Put(head, 0x210000, 4);
        Put(out, 0x04034b50, 4); out += head;
        Put(out, shape.descriptors ? 0 : crc, 4); Put(out, shape.descriptors ? 0 : data.size(), 4); Put(out, shape.descriptors ? 0 : size, 4);
        Put(out, m.name.size(), 2); Put(out, 0, 2); out += m.name; out += data;
        if (shape.descriptors) {
            Put(out, 0x08074b50, 4); Put(out, crc, 4);
            Put(out, data.size(), shape.zip64 ? 8 : 4); Put(out, size, shape.zip64 ? 8 : 4);
        }
        std::string extra;
        if (shape.zip64) { Put(extra, 1, 2); Put(extra, 24, 2); Put(extra, size, 8); Put(extra, data.size(), 8); Put(extra, offset, 8); }
        Put(directory, 0x02014b50, 4); Put(directory, 45, 2); directory += head; Put(directory, crc, 4);
        Put(directory, shape.zip64 ? 0xffffffffu : data.size(), 4); Put(directory, shape.zip64 ? 0xffffffffu : size, 4);
        Put(directory, m.name.size(), 2); Put(directory, extra.size(), 2); Put(directory, 0, 2); Put(directory, 0, 2); Put(directory, 0, 2); Put(directory, 0, 4);
        Put(directory, shape.zip64 ? 0xffffffffu : offset, 4); directory += m.name; directory += extra;
    }
    const auto offset = out.size(), size = directory.size(), count = members.size();
    out += directory;
    if (shape.zip64) {
        const auto record = out.size();
        Put(out, 0x06064b50, 4); Put(out, 44, 8); Put(out, 45, 2); Put(out, 45, 2); Put(out, 0, 4); Put(out, 0, 4);
        Put(out, count, 8); Put(out, count, 8); Put(out, size, 8); Put(out, offset, 8);
        Put(out, 0x07064b50, 4); Put(out, 0, 4); Put(out, record, 8); Put(out, 1, 4);
    }
    Put(out, 0x06054b50, 4); Put(out, 0, 4); Put(out, shape.zip64 ? 0xffff : count, 2); Put(out, shape.zip64 ? 0xffff : count, 2);
    Put(out, shape.zip64 ? 0xffffffffu : size, 4); Put(out, shape.zip64 ? 0xffffffffu : offset, 4); Put(out, 0, 2);
    return out;
}

// ---- XPS fixtures -----------------------------------------------------------
const std::string ms = "http://schemas.microsoft.com/xps/2005/06", open = "http://schemas.openxps.org/oxps/v1.0";
const std::string mc = "http://schemas.openxmlformats.org/markup-compatibility/2006";
std::string Page(const std::string& body, const std::string& ns = ms, const std::string& attributes = "") {
    return "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<FixedPage Width=\"816\" Height=\"1056\" xml:lang=\"en-US\" xmlns=\"" + ns + "\" xmlns:x=\"" + ns
        + "/resourcedictionary-key\" " + attributes + ">" + body + "</FixedPage>";
}
// Half-em glyphs: an explicit advance per character keeps widths exact without a font.
std::string Glyphs(double x, double y, double size, const std::string& text, const std::string& more = "", bool advances = true) {
    std::string indices;
    for (std::size_t i = 0; advances && i < text.size(); ++i) indices += i ? ";,50" : ",50";
    char numbers[160];
    std::snprintf(numbers, sizeof numbers, "<Glyphs OriginX=\"%g\" OriginY=\"%g\" FontRenderingEmSize=\"%g\" ", x, y, size);
    return numbers + ("FontUri=\"/r/f.odttf\" Fill=\"#ff000000\" UnicodeString=\"" + text + "\" ") + (advances ? "Indices=\"" + indices + "\" " : "") + more + "/>";
}
std::vector<Member> Package(const std::vector<std::string>& pages, const std::string& ns = ms) {
    std::vector<Member> out = {
        {"[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>"},
        {"_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
            "<Relationship Id=\"r0\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/thumbnail\" Target=\"/t.png\"/>"
            "<Relationship Id=\"r1\" Type=\"" + ns + "/fixedrepresentation\" Target=\"/FixedDocSeq.fdseq\"/></Relationships>"},
        {"FixedDocSeq.fdseq", "<FixedDocumentSequence xmlns=\"" + ns + "\"><DocumentReference Source=\"Documents/1/FixedDoc.fdoc\"/></FixedDocumentSequence>"}};
    std::string body = "<FixedDocument xmlns=\"" + ns + "\">";
    for (std::size_t i = 0; i < pages.size(); ++i) body += "<PageContent Source=\"Pages/" + std::to_string(i + 1) + ".fpage\" />";
    out.push_back({"Documents/1/FixedDoc.fdoc", body + "</FixedDocument>"});
    for (std::size_t i = 0; i < pages.size(); ++i) out.push_back({"Documents/1/Pages/" + std::to_string(i + 1) + ".fpage", pages[i]});
    return out;
}
std::string One(const std::string& body) { return Zip(Package({Page(body)})); }
std::string Flat(const doc::Document& document) {
    std::string out;
    for (const auto& block : document.blocks) {
        if (!out.empty()) out += '|';
        if (block.kind == doc::BlockKind::thematic_break) out += "---";
        if (block.kind == doc::BlockKind::heading) out += "#" + std::to_string(block.level) + " ";
        for (const auto& run : block.runs) {
            if (run.bold) out += "*";
            if (run.italic) out += "_";
            out += run.link.empty() ? run.text : "[" + run.text + "](" + run.link + ")";
        }
    }
    return out;
}
std::string Read(const std::string& file, const xps::Options& options = {}) {
    const auto result = xps::Decode(Raw(file), options);
    return result ? Flat(result.document) : "error:" + std::string(xps::ErrorCode(result.error));
}
void Expect(const std::string& file, const std::string& expected, const std::string& what, const xps::Options& options = {}) {
    const auto got = Read(file, options);
    Check(got == expected, what + ": got \"" + got + "\", expected \"" + expected + "\"");
}
std::string Utf16(const std::string& ascii, bool big, bool mark = true) {
    std::string out;
    const auto put = [&](char c) { if (big) out.push_back('\0'); out.push_back(c); if (!big) out.push_back('\0'); };
    if (mark) out = big ? "\xfe\xff" : "\xff\xfe";
    for (const char c : ascii) put(c);
    return out;
}
std::string Replace(std::string s, const std::string& from, const std::string& to) {
    const auto at = s.find(from);
    if (at == std::string::npos) throw std::runtime_error("fixture text not found: " + from);
    return s.replace(at, from.size(), to);
}
// Every letter a-z is half an em wide; everything else is glyph 0, one em. Bold per head.macStyle.
std::string Font(bool format12) {
    const auto big = [](std::string& to, std::uint64_t value, int bytes) {
        for (int i = bytes; i-- > 0;) to.push_back(static_cast<char>(static_cast<unsigned char>(value >> (8 * i))));
    };
    std::string head(54, '\0'), hhea(36, '\0'), hmtx, cmap;
    head[18] = 3; head[19] = static_cast<char>(0xe8); head[45] = 1;
    hhea[35] = 2;
    big(hmtx, 1000, 2); big(hmtx, 0, 2); big(hmtx, 500, 2); big(hmtx, 0, 2);
    for (int i = 0; i < 25; ++i) big(hmtx, 0, 2);
    big(cmap, 0, 2); big(cmap, 1, 2); big(cmap, 3, 2); big(cmap, format12 ? 10 : 1, 2); big(cmap, 12, 4);
    if (format12) { big(cmap, 12, 2); big(cmap, 0, 2); big(cmap, 28, 4); big(cmap, 0, 4); big(cmap, 1, 4); big(cmap, 'a', 4); big(cmap, 'z', 4); big(cmap, 1, 4); }
    else {
        for (const std::uint32_t v : {4u, 32u, 0u, 4u, 4u, 1u, 0u, std::uint32_t('z'), 0xffffu, 0u, std::uint32_t('a'), 0xffffu, 0x10000u - 'a' + 1, 1u, 0u, 0u}) big(cmap, v, 2);
    }
    std::string out, body;
    big(out, 0x00010000, 4); big(out, 4, 2); big(out, 0, 6);
    for (const auto& [tag, table] : {std::pair<const char*, const std::string&>{"cmap", cmap}, {"head", head}, {"hhea", hhea}, {"hmtx", hmtx}}) {
        out += tag; big(out, 0, 4); big(out, static_cast<std::uint32_t>(12 + 64 + body.size()), 4); big(out, static_cast<std::uint32_t>(table.size()), 4);
        body += table;
    }
    return out + body;
}
const std::string guid = "01234567-89AB-CDEF-0011-223344556677";
std::string Obfuscated(std::string font) {
    static constexpr unsigned char key[] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77};
    for (std::size_t i = 0; i < 32; ++i) font[i] = static_cast<char>(static_cast<unsigned char>(font[i]) ^ key[15 - i % 16]);
    return font;
}
// Word gaps that only font metrics reveal: inside a run and between runs without advances.
std::string WithFont(const std::string& font, const std::string& name) {
    const auto text = [&](double x, double y, const std::string& string, const std::string& more) {
        return "<Glyphs OriginX=\"" + std::to_string(x) + "\" OriginY=\"" + std::to_string(y) + "\" FontRenderingEmSize=\"10\" FontUri=\"/r/" + name + "\" UnicodeString=\"" + string + "\" " + more + "/>";
    };
    auto parts = Package({Page(text(10, 10, "onetwo", "Indices=\",50;;,80;;;\"") + text(10, 40, "spaced", "Indices=\",90;,90;,90;,90;,90;,90\"")
        + text(10, 70, "abcdefgh", "") + text(50, 70, "ij", "") + text(62, 70, "kl", ""))});
    parts.push_back({"r/" + name, font});
    return Zip(parts);
}
// Fixtures shared by the direct checks, the reference extractor and the sweeps.
std::vector<std::pair<std::string, std::string>> Fixtures() {
    std::vector<std::pair<std::string, std::string>> out;
    const auto simple = Page(Glyphs(96, 96, 16, "Hello world"));
    out.emplace_back("deflate", Zip(Package({simple})));
    out.emplace_back("zip64", Zip(Package({simple}), {true, false}));
    out.emplace_back("descriptors", Zip(Package({simple}), {false, true}));
    out.emplace_back("zip64-descriptors", Zip(Package({simple}), {true, true}));
    out.emplace_back("openxps", Zip(Package({Page(Glyphs(96, 96, 16, "Hello world"), open)}, open)));
    for (const bool big : {false, true}) {
        auto parts = Package({Utf16(Replace(simple, "utf-8", "utf-16"), big)});
        parts[3].body = Utf16(parts[3].body, big);
        out.emplace_back(big ? "utf16be" : "utf16le", Zip(parts));
    }
    { // interleaved pieces, out of order, one stored
        auto parts = Package({simple});
        const auto name = parts[4].name;
        parts.pop_back();
        parts.insert(parts.begin(), {name + "/[2].last.piece", simple.substr(200)});
        parts.push_back({name + "/[0].piece", simple.substr(0, 90), 0});
        parts.push_back({name + "/[1].piece", simple.substr(90, 110)});
        out.emplace_back("pieces", Zip(parts));
    }
    // Lines out of document order; two runs join, one is a word apart, one a column apart.
    out.emplace_back("order", One(Glyphs(100, 140, 10, "second line") + Glyphs(133, 128, 10, "ine") + Glyphs(100, 128, 10, "first")
        + Glyphs(128, 128.5, 10, "l", "", false) + Glyphs(300, 128, 10, "far") + Glyphs(100, 200, 10, "next paragraph")));
    out.emplace_back("superscript", One(Glyphs(100, 100, 12, "E = mc") + Glyphs(136, 95, 7, "2") + Glyphs(140, 100, 12, " holds")));
    out.emplace_back("transforms", One("<Canvas RenderTransform=\"2,0,0,2,10,10\"><Canvas><Canvas.RenderTransform><MatrixTransform Matrix=\"1 0 0 1 5 20\"/></Canvas.RenderTransform>"
        + Glyphs(0, 0, 8, "below") + "</Canvas>" + Glyphs(5, 5, 8, "above") + "</Canvas>"
        + Replace(Glyphs(20, 0, 16, "turned", "RenderTransform=\"0,1,-1,0,0,0\""), "/>", "></Glyphs>")));
    out.emplace_back("resources", Zip([&] {
        auto parts = Package({Page("<FixedPage.Resources><ResourceDictionary Source=\"/r/d.dict\"/></FixedPage.Resources><Canvas RenderTransform=\"{StaticResource down}\">"
            "<Canvas.Resources><ResourceDictionary><MatrixTransform x:Key=\"up\" Matrix=\"1,0,0,1,0,-400\"/></ResourceDictionary></Canvas.Resources>"
            + Glyphs(10, 10, 10, "last") + Glyphs(10, 10, 10, "first", "RenderTransform=\"{StaticResource up}\"") + "</Canvas>")});
        parts.push_back({"r/d.dict", "<ResourceDictionary xmlns=\"" + ms + "\" xmlns:x=\"" + ms + "/resourcedictionary-key\"><MatrixTransform x:Key=\"down\" Matrix=\"1,0,0,1,0,500\"/></ResourceDictionary>"});
        return parts;
    }()));
    // The same sheet drawn through two viewboxes; only the shown half is read.
    out.emplace_back("brush", One("<FixedPage.Resources><ResourceDictionary><VisualBrush x:Key=\"b\" Viewbox=\"0,100,200,100\" Viewport=\"50,50,400,200\" ViewboxUnits=\"Absolute\" ViewportUnits=\"Absolute\" TileMode=\"None\"><VisualBrush.Visual><Canvas>"
        + Glyphs(10, 50, 10, "hidden") + Glyphs(10, 150, 10, "shown") + "</Canvas></VisualBrush.Visual></VisualBrush></ResourceDictionary></FixedPage.Resources>"
        "<Path Data=\"M 50,50 L 450,50 450,250 50,250 Z\" Fill=\"{StaticResource b}\"/>" + Glyphs(60, 40, 10, "above")
        + "<Path Data=\"M 0,0 L 9,9\"><Path.Fill><VisualBrush Viewbox=\"0,0,100,100\" Viewport=\"50,400,100,100\"><VisualBrush.Visual>" + Glyphs(5, 20, 10, "inline") + "</VisualBrush.Visual></VisualBrush></Path.Fill></Path>"));
    out.emplace_back("compatibility", Zip(Package({Page("<mc:AlternateContent><mc:Choice Requires=\"v\">" + Glyphs(10, 10, 10, "new") + "</mc:Choice><mc:Choice Requires=\"m\">" + Glyphs(10, 10, 10, "chosen")
        + "</mc:Choice><mc:Fallback>" + Glyphs(10, 10, 10, "old") + "</mc:Fallback></mc:AlternateContent><v:Skip>" + Glyphs(10, 60, 10, "ignored") + "</v:Skip><v:Keep>" + Glyphs(10, 90, 10, "kept") + "</v:Keep>",
        ms, "xmlns:mc=\"" + mc + "\" xmlns:v=\"urn:v\" xmlns:m=\"" + ms + "\" mc:Ignorable=\"v\" mc:ProcessContent=\"v:Keep\"")})));
    // Hebrew at an odd bidi level: origin at the right end, words from right to left.
    out.emplace_back("bidi", One(Glyphs(200, 100, 10, "&#x5D0;&#x5D1;", "BidiLevel=\"1\"", false) + Glyphs(185, 100, 10, "&#x5D2;&#x5D3;", "BidiLevel=\"1\"", false)
        + Glyphs(200, 150, 10, "olleh", "BidiLevel=\"1\"", false)));
    out.emplace_back("cjk", One(Glyphs(10, 20, 10, "&#x4E2D;&#x6587;", "", false) + Glyphs(10, 34, 10, "&#x6587;&#x5B57; &#x1F600;", "", false)));
    out.emplace_back("list", One(Glyphs(10, 20, 10, "1. one") + Glyphs(10, 32, 10, "2. two") + Glyphs(10, 44, 10, "&#x2022; dot", "", false) + Glyphs(10, 56, 10, "tail")));
    out.emplace_back("font-obfuscated", WithFont(Obfuscated(Font(false)), guid + ".odttf"));
    out.emplace_back("font-plain", WithFont(Font(true), "f.ttf"));
    return out;
}
const std::map<std::string, std::string> expectations = {
    {"order", "first line\tfar\nsecond line|next paragraph"}, {"superscript", "E = mc2 holds"},
    {"transforms", "above|below|turned"}, {"resources", "first|last"}, {"brush", "above|shown|inline"}, {"compatibility", "chosen|kept"},
    {"bidi", "\xd7\x90\xd7\x91 \xd7\x92\xd7\x93|hello"}, {"cjk", "\xe4\xb8\xad\xe6\x96\x87\xe6\x96\x87\xe5\xad\x97 \xf0\x9f\x98\x80"},
    {"font-obfuscated", "*one two|*spaced|*abcdefghij kl"}, {"font-plain", "*one two|*spaced|*abcdefghij kl"},
    {"list", "1. one|2. two|\xe2\x80\xa2 dot tail"}};

void Variants() {
    for (const auto& [name, file] : Fixtures()) {
        const auto expected = expectations.find(name);
        Expect(file, expected == expectations.end() ? "Hello world" : expected->second, name);
    }
    Expect(One(Glyphs(10, 10, 10, "{}{braces}", "", false)), "{braces}", "escape");
    // Comments, instructions, CDATA, single quotes and references are read as XML.
    Expect(One("<!-- c --><?p i?>" + Replace(Glyphs(10, 10, 10, "a&#x26;b &lt;&gt;&quot;&apos;&amp;&#233;", "", false), "Fill=\"#ff000000\"", "Fill='#ff000000'")), "a&b <>\"'&\xc3\xa9", "references");
    // A word gap that exists only as an advance needs font metrics; without a font nothing is invented.
    Expect(One("<Glyphs OriginX=\"0\" OriginY=\"9\" FontRenderingEmSize=\"10\" UnicodeString=\"ab\" Indices=\",200;,50\"/>"), "ab", "no font, no invented space");
}
void Report() {
    const auto file = One(Glyphs(10, 10, 10, "text") + Glyphs(10.5, 10.5, 10, "text")
        + "<Glyphs OriginX=\"0\" OriginY=\"0\" FontRenderingEmSize=\"10\" Indices=\"5;6\"/><Glyphs OriginX=\"0\" OriginY=\"0\" FontRenderingEmSize=\"10\" UnicodeString=\"\"/>"
        "<Path Data=\"M0,0 L1,1\" AutomationProperties.Name=\"alt\"><Path.Fill><ImageBrush ImageSource=\"/i.png\"/></Path.Fill></Path>"
        "<Path Data=\"M0,0 L1,1\"><Path.OpacityMask><VisualBrush><VisualBrush.Visual>" + Glyphs(1, 1, 1, "mask") + "</VisualBrush.Visual></VisualBrush></Path.OpacityMask></Path>"
        "<u:odd xmlns:u=\"urn:u\"><u:odder/></u:odd><Path FixedPage.NavigateUri=\"http://nowhere/\" Data=\"M 500,500 L 501,501\"/>"
        "<Canvas RenderTransform=\"1,0,0,1,0,Infinity\">" + Glyphs(10, 100, 10, "tail") + "</Canvas>");
    const auto r = xps::Decode(Raw(file));
    const auto& c = r.counts;
    Check(bool(r) && Flat(r.document) == "text|tail", "report fixture text: " + Flat(r.document));
    Check(c.duplicateRuns == 1 && c.unrecoverableRuns == 1 && c.emptyRuns == 1 && c.images == 1 && c.paths == 3, "drop counts");
    Check(c.alternateTexts == 1 && c.skippedBrushRuns == 1 && c.unknownElements == 1 && c.unplacedLinks == 1 && c.links == 1 && c.nonFiniteValues == 1, "drop counts 2");
    Check(c.documents == 1 && c.pages == 1 && c.pagesRead == 1 && c.glyphRuns == 3 && !c.openXps && c.paragraphs == 2, "structure counts");
}
void LinksAndStyles() {
    Expect(One(Glyphs(10, 10, 10, "see ") + Glyphs(30, 10, 10, "here", "FixedPage.NavigateUri=\"http://a.b/?x=1&amp;y=2\"") + Glyphs(53, 10, 10, "now")),
        "see [here](http://a.b/?x=1&y=2) now", "glyph link");
    Expect(One("<Canvas FixedPage.NavigateUri=\"#p\">" + Glyphs(10, 10, 10, "in") + "</Canvas>"), "[in](#p)", "canvas link");
    for (const auto* data : {"Data=\"M 25,0 L 60,0 60,12 25,12 Z\"/>", "Data=\"m25,0h35v12h-35z\"/>", "Data=\"F1 M 25,0 A 1,1 0 0 1 60,0 C 60,5 60,5 60,12 S 30,12 25,12 Q 25,1 25,0\"/>",
             "><Path.Data><PathGeometry Figures=\"M 25,0 L 60,12\"/></Path.Data></Path>",
             "><Path.Data><PathGeometry><PathFigure StartPoint=\"25,0\"><PolyLineSegment Points=\"60,0 60,12\"/></PathFigure></PathGeometry></Path.Data></Path>"})
        Expect(One(Glyphs(10, 10, 10, "see") + Glyphs(30, 10, 10, "here") + "<Path FixedPage.NavigateUri=\"http://a/\" " + data), "see [here](http://a/)", std::string("overlay link ") + data);
    Expect(One(Glyphs(10, 10, 10, "b", "StyleSimulations=\"BoldSimulation\"") + Glyphs(20, 10, 10, "i", "StyleSimulations=\"ItalicSimulation\"") + Glyphs(30, 10, 10, "bi", "StyleSimulations=\"BoldItalicSimulation\"")),
        "*b _i *_bi", "style simulations");
}
void OptionsAndHeadings() {
    const auto file = Zip(Package({Page(Glyphs(10, 40, 30, "Title") + Glyphs(10, 80, 10, "body text of the document that is long") + Glyphs(10, 120, 16, "Section") + Glyphs(10, 140, 12, "Sub")), Page(""), Page(Glyphs(10, 10, 10, "end"))}));
    xps::Options options;
    options.detectHeadings = options.pageBreaks = true;
    Expect(file, "#1 Title|body text of the document that is long|#2 Section|#4 Sub|---|---|end", "headings and breaks", options);
    options = {};
    for (const auto& [pages, expected] : std::vector<std::pair<std::string, std::string>>{{"3", "end"}, {"2-3", "end"}, {"3-", "end"}, {"-1", "Title|body text of the document that is long|Section|Sub"},
             {"2,3", "end"}, {"2", "error:no_text"}, {"4", "error:page_out_of_range"}, {"4-9", "error:page_out_of_range"}, {"0", "error:invalid_options"}, {"3-2", "error:invalid_options"},
             {"-", "error:invalid_options"}, {"x", "error:invalid_options"}, {"1,", "error:invalid_options"}, {"1 ", "error:invalid_options"}, {"99999999999", "error:invalid_options"}}) {
        options.pages = pages;
        Expect(file, expected, "pages=" + pages, options);
    }
}
void Rejections() {
    const auto good = Package({Page(Glyphs(10, 10, 10, "text"))});
    const auto with = [&](const std::function<void(std::vector<Member>&)>& change, const std::string& code, const std::string& what) {
        auto parts = good;
        change(parts);
        Expect(Zip(parts), "error:" + code, what);
    };
    Expect("plain text, not a package at all", "error:not_xps", "text");
    Expect(std::string("\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8) + std::string(600, '\0'), "error:encrypted", "OLE rights management");
    with([](auto& p) { p[1].name = "x"; }, "not_xps", "no relationships");
    with([](auto& p) { p[1].body = Replace(p[1].body, "/fixedrepresentation", "/other"); }, "not_xps", "no fixed representation");
    with([](auto& p) { p[1].body = Replace(p[1].body, "Target=\"/FixedDocSeq.fdseq\"", "TargetMode=\"External\" Target=\"http://a/\""); }, "invalid_package", "external representation");
    with([](auto& p) { p[2].name = "gone"; }, "missing_part", "missing sequence");
    with([](auto& p) { p[3].name = "gone"; }, "missing_part", "missing document");
    with([](auto& p) { p[4].name = "gone"; }, "missing_part", "missing page");
    with([](auto& p) { p[4].name += "/[0].piece"; }, "missing_part", "no last piece");
    with([](auto& p) { p[4].name += "/[1].last.piece"; }, "missing_part", "first piece missing");
    with([](auto& p) { p.push_back(p[4]); }, "ambiguous_part", "duplicate part");
    with([](auto& p) { p.push_back(p[4]); p.back().name = "DOCUMENTS/1/pages/%31.fpage"; }, "ambiguous_part", "equivalent part names");
    with([](auto& p) { p[4].flags = 1; }, "encrypted", "encrypted member");
    with([](auto& p) { p[4].method = 12; }, "zip_unsupported", "bzip2 member");
    with([](auto& p) { p[4].declaredSize = 5; }, "corrupt_data", "expands past its size");
    with([](auto& p) { p[4].declaredSize = 20'000'000; }, "corrupt_data", "impossible ratio");
    with([](auto& p) { p[4].declaredSize = 40'000'000; }, "part_limit", "oversized part");
    with([](auto& p) { p[4].body = Replace(p[4].body, "<FixedPage", "<!DOCTYPE a><FixedPage"); }, "xml_doctype", "DTD");
    with([](auto& p) { p[4].body = Replace(p[4].body, "text", "&nbsp;"); }, "xml_malformed", "unknown entity");
    with([](auto& p) { p[4].body = Replace(p[4].body, "text", "te\xffxt"); }, "xml_encoding", "invalid UTF-8");
    with([](auto& p) { p[4].body = Replace(p[4].body, "utf-8", "iso-8859-1"); }, "xml_encoding", "other encoding");
    with([](auto& p) { p[4].body = Utf16(p[4].body, false).substr(0, 301); }, "xml_encoding", "odd UTF-16");
    with([](auto& p) { p[4].body = Replace(p[4].body, "</FixedPage>", ""); }, "xml_malformed", "unclosed root");
    with([](auto& p) { p[4].body = Replace(p[4].body, "</FixedPage>", "</FixedPage><a/>"); }, "xml_malformed", "two roots");
    with([](auto& p) { p[4].body = Replace(p[4].body, "/>", " Fill=\"x\"/>"); }, "xml_malformed", "duplicate attribute");
    with([](auto& p) { p[4].body = Replace(p[4].body, "OriginX=\"10\"", ""); }, "invalid_page", "no origin");
    with([](auto& p) { p[4].body = Replace(p[4].body, "OriginX=\"10\"", "OriginX=\"1,5\""); }, "invalid_page", "bad number");
    with([](auto& p) { p[4].body = Replace(p[4].body, "OriginX=\"10\"", "OriginX=\"1e300\""); }, "invalid_page", "huge number");
    with([](auto& p) { p[4].body = Replace(p[4].body, "Fill", "RenderTransform=\"{StaticResource no}\" Fill"); }, "invalid_page", "unknown resource");
    with([](auto& p) { p[4].body = Replace(p[4].body, "Fill", "RenderTransform=\"1,0,0,1\" Fill"); }, "invalid_page", "short matrix");
    with([](auto& p) { p[4].body = "<Other xmlns=\"" + ms + "\"/>"; }, "invalid_page", "other root");
    with([](auto& p) { p[3].body = "<FixedDocument xmlns=\"" + ms + "\"/>"; }, "invalid_document", "no pages");
    with([](auto& p) { p[2].body = "<FixedDocument xmlns=\"" + ms + "\"/>"; }, "invalid_document", "wrong sequence root");
    with([](auto& p) { p[4].body = Page("<mc:AlternateContent xmlns:mc=\"" + mc + "\"/>" + Glyphs(1, 1, 1, "a"), ms, "xmlns:q=\"urn:q\" xmlns:c=\"" + mc + "\" c:MustUnderstand=\"q\""); }, "unsupported_extension", "MustUnderstand");
    with([](auto& p) { p[4].body = Page("<Glyphs OriginX=\"0\" OriginY=\"0\" FontRenderingEmSize=\"10\" Indices=\"5;6\"/>"); }, "no_text", "indices only");
    // A brush that shows itself must end in a typed failure.
    with([](auto& p) { p[4].body = Page("<FixedPage.Resources><ResourceDictionary><VisualBrush x:Key=\"b\" Viewbox=\"0,0,1,1\" Viewport=\"0,0,1,1\"><VisualBrush.Visual><Canvas><Path Data=\"M0,0\" Fill=\"{StaticResource b}\"/><Path Data=\"M0,0\" Fill=\"{StaticResource b}\"/></Canvas></VisualBrush.Visual></VisualBrush></ResourceDictionary></FixedPage.Resources><Path Fill=\"{StaticResource b}\"/>"); }, "invalid_page", "recursive brush");
    std::string deep;
    for (int i = 0; i < 300; ++i) deep += "<Canvas>";
    with([&](auto& p) { p[4].body = Page(deep); }, "xml_limit", "nesting");
    auto damaged = Zip(good);
    const auto at = damaged.find("Documents/1/Pages/1.fpage") + 25 + 40;
    damaged[at] = static_cast<char>(damaged[at] ^ 0x55);
    const auto result = Read(damaged);
    Check(result == "error:corrupt_data" || result == "error:crc_mismatch", "damaged data: " + result);
}
void LimitBoundaries() {
    const auto file = Zip(Package({Page(Glyphs(10, 10, 10, "ab") + Glyphs(10, 50, 10, "cd")), Page(Glyphs(10, 10, 10, "ef"))}));
    const auto boundary = [&](auto member, std::uint64_t enough, Error error, const std::string& what) {
        xps::Limits limits;
        limits.*member = static_cast<std::remove_reference_t<decltype(limits.*member)>>(enough);
        Check(bool(xps::Decode(Raw(file), {}, limits)), what + " at its boundary");
        limits.*member = static_cast<std::remove_reference_t<decltype(limits.*member)>>(enough - 1);
        const auto r = xps::Decode(Raw(file), {}, limits);
        Check(r.error == error && r.document.blocks.empty(), what + " below its boundary: " + std::string(xps::ErrorCode(r.error)));
    };
    std::uint64_t total = 0, largest = 0;
    const auto parts = Package({Page(Glyphs(10, 10, 10, "ab") + Glyphs(10, 50, 10, "cd")), Page(Glyphs(10, 10, 10, "ef"))});
    for (std::size_t i = 1; i < parts.size(); ++i) { total += parts[i].body.size(); largest = std::max<std::uint64_t>(largest, parts[i].body.size()); }
    boundary(&xps::Limits::maximumSourceBytes, file.size(), Error::source_limit, "source");
    boundary(&xps::Limits::maximumEntries, 6, Error::entry_limit, "entries");
    boundary(&xps::Limits::maximumPartBytes, largest, Error::part_limit, "part bytes");
    boundary(&xps::Limits::maximumExpandedBytes, total, Error::part_limit, "expanded bytes");
    boundary(&xps::Limits::maximumXmlDepth, 2, Error::xml_limit, "depth");
    boundary(&xps::Limits::maximumXmlAttributes, 7, Error::xml_limit, "attributes");
    boundary(&xps::Limits::maximumDocuments, 1, Error::document_limit, "documents");
    boundary(&xps::Limits::maximumPages, 2, Error::page_limit, "pages");
    boundary(&xps::Limits::maximumPageGlyphRuns, 2, Error::glyph_run_limit, "page runs");
    boundary(&xps::Limits::maximumGlyphRuns, 3, Error::glyph_run_limit, "runs");
    boundary(&xps::Limits::maximumTextBytes, 6, Error::text_limit, "text");
    boundary(&xps::Limits::maximumBlocks, 3, Error::text_limit, "blocks");
}
// Small files whose markup asks for the same large thing again and again.
void Amplification() {
    const auto limited = [](const std::string& file, auto member, std::uint64_t value, Error error, const std::string& what) {
        Check(bool(xps::Decode(Raw(file))), what + " within the default limits");
        xps::Limits limits;
        limits.*member = value;
        const auto r = xps::Decode(Raw(file), {}, limits);
        Check(r.error == error && r.document.blocks.empty(), what + ": " + std::string(xps::ErrorCode(r.error)));
    };
    const auto repeat = [](const std::string& text, int n) { std::string out; for (int i = 0; i < n; ++i) out += text; return out; };
    // Attributes of a brush are read again for every path it fills.
    limited(One("<FixedPage.Resources><ResourceDictionary><VisualBrush x:Key=\"b\" Viewbox=\"0,0,9,9\" Viewport=\"0,0,9,9\"><VisualBrush.Visual><Path Data=\"M0,0" + repeat(" 1,1", 1000)
        + "\"/></VisualBrush.Visual></VisualBrush></ResourceDictionary></FixedPage.Resources>" + repeat("<Path Data=\"M0,0\" Fill=\"{StaticResource b}\"/>", 100) + Glyphs(1, 1, 10, "t")),
        &xps::Limits::maximumWork, 100'000, Error::work_limit, "replayed attributes");
    // A remote dictionary is copied for every canvas that names it.
    auto parts = Package({Page(repeat("<Canvas><Canvas.Resources><ResourceDictionary Source=\"/d\"/></Canvas.Resources></Canvas>", 50) + Glyphs(1, 1, 10, "t"))});
    std::string dictionary = "<ResourceDictionary xmlns=\"" + ms + "\" xmlns:x=\"" + ms + "/resourcedictionary-key\">";
    for (int i = 0; i < 100; ++i) dictionary += "<MatrixTransform x:Key=\"" + std::string(200, 'k') + std::to_string(i) + "\" Matrix=\"1,0,0,1,0,0\"/>";
    parts.push_back({"d", dictionary + "</ResourceDictionary>"});
    limited(Zip(parts), &xps::Limits::maximumWork, 100'000, Error::work_limit, "copied dictionaries");
    // Every output run holds its own copy of a link target.
    std::string runs;
    for (int i = 0; i < 20; ++i) runs += Glyphs(10 + 20 * i, 10, 10, "a", i % 2 ? "StyleSimulations=\"BoldSimulation\"" : "");
    limited(One("<Canvas FixedPage.NavigateUri=\"" + std::string(1000, 'u') + "\">" + runs + "</Canvas>"), &xps::Limits::maximumTextBytes, 10'000, Error::text_limit, "copied link targets");
    // ProcessContent names are compared with every foreign element.
    const auto names = [&](int distinct, int times) {
        std::string list;
        for (int i = 0; i < distinct; ++i) list += "v:e" + std::to_string(i) + " ";
        return Zip(Package({Page("<v:e0>" + Glyphs(1, 1, 10, "t") + "</v:e0>", ms, "xmlns:mc=\"" + mc + "\" xmlns:v=\"urn:v\" mc:Ignorable=\"" + repeat("v ", times) + "\" mc:ProcessContent=\"" + repeat(list, times) + "\"")}));
    };
    Expect(names(32, 50), "t", "32 names, repeated");
    Expect(names(33, 1), "error:xml_limit", "33 names");
}
void Sweeps() {
    std::uint32_t seed = 20240611;
    const auto random = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    std::uint64_t accepted = 0, rejected = 0;
    for (const auto& [name, file] : Fixtures()) {
        const auto again = Read(file);
        Check(again == Read(file), "not deterministic: " + name);
        for (std::size_t cut = 0; cut < file.size(); cut += 1 + file.size() / 700) {
            // A copy of exactly this length lets AddressSanitizer see any read past the end.
            const std::vector<char> part(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(cut));
            const auto r = xps::Decode(std::as_bytes(std::span(part)));
            Check(!r && r.document.blocks.empty(), "truncated input accepted: " + name);
        }
        for (int i = 0; i < 400; ++i) {
            auto mutated = file;
            for (std::uint32_t n = 1 + random() % 4; n; --n) mutated[random() % mutated.size()] = static_cast<char>(random());
            const auto r = xps::Decode(Raw(mutated));
            Check(bool(r) ? !r.document.blocks.empty() : r.document.blocks.empty(), "partial result");
            ++(r ? accepted : rejected);
        }
    }
    // Mutated markup behind valid checksums reaches the XML, page and layout code.
    const auto base = Fixtures();
    // Damaged fonts behind valid checksums: metrics fall back to estimates, never a failure.
    for (int i = 0; i < 1500; ++i) {
        auto font = Font(i % 2 == 0);
        for (std::uint32_t n = 1 + random() % 4; n; --n) font[random() % font.size()] = static_cast<char>(random() % 3 ? random() : 0xff);
        if (i % 5 == 0) font.resize(random() % font.size());
        if (i % 7 == 0) font.replace(0, 4, "ttcf");
        Check(bool(xps::Decode(Raw(WithFont(font, "f.ttf")))), "a damaged font stopped the extraction");
    }
    for (const auto& [name, unused] : base) {
        (void)unused;
        if (name != "order" && name != "transforms" && name != "brush" && name != "compatibility" && name != "bidi") continue;
        for (int i = 0; i < 600; ++i) {
            const auto body = [&] {
                std::string text = Page("<Canvas RenderTransform=\"2,0,0,2,10,10\">" + Glyphs(5, 5, 8, "above", "BidiLevel=\"1\"") + "<Path Fill=\"{StaticResource b}\" Data=\"M0,0L9,9z\" FixedPage.NavigateUri=\"u\"/></Canvas><Path Data=\"M 0,0 L 9,9\"><Path.Fill><VisualBrush Viewbox=\"0,0,100,100\" Viewport=\"50,400,100,100\"><VisualBrush.Visual>"
                    + Glyphs(5, 20, 10, "inline", "IsSideways=\"true\"") + "</VisualBrush.Visual></VisualBrush></Path.Fill></Path>");
                static constexpr char interesting[] = "<>/\"'&;:,.-+eE0123456789(){} MLzZxX\x7f\xc3\x00";
                for (std::uint32_t n = 1 + random() % 6; n; --n) text[random() % text.size()] = interesting[random() % (sizeof interesting - 1)];
                return text;
            }();
            const auto r = xps::Decode(Raw(Zip(Package({body}))));
            Check(bool(r) ? !r.document.blocks.empty() : r.document.blocks.empty(), "partial result");
            ++(r ? accepted : rejected);
        }
    }
    Check(accepted > 50 && rejected > 50, "the sweep did not reach both outcomes");
}
void RegistryRoute() {
    registry::Registry formats;
    arken_fmt_xps_register(formats);
    registry::FormatInfo text;
    text.id = "flat"; text.name = "Flat"; text.family = "document"; text.extensions = {"flat"}; text.mediaType = "text/plain";
    formats.addFormat(text);
    registry::Encoder encoder;
    encoder.format = "flat"; encoder.model = std::string(registry::kind::document);
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        for (const char c : Flat(registry::ModelAs<doc::Document>(model))) out.bytes.push_back(static_cast<std::byte>(c));
        return out;
    };
    formats.addEncoder(encoder);
    Check(formats.formatForFileName("A.XPS") == formats.format("xps") && formats.formatForFileName("a.oxps") == formats.format("oxps"), "extensions");
    Check(formats.format("xps")->mediaType == "application/vnd.ms-xpsdocument" && formats.format("oxps")->mediaType == "application/oxps", "media types");
    Check(formats.samples().size() == 2, "samples");
    const auto string = [](const registry::Registry::Conversion& c) {
        if (!c) return "error:" + c.failure->code;
        std::string out;
        for (const auto b : c.bytes) out.push_back(static_cast<char>(b));
        return out;
    };
    for (const auto& sample : formats.samples()) {
        const bool isOpen = sample.format == "oxps";
        Check(formats.format("xps")->sniff(sample.bytes) != isOpen && formats.format("oxps")->sniff(sample.bytes) == isOpen, "sniff");
        const auto got = formats.convert(sample.format, "flat", sample.bytes);
        const std::string expected = isOpen ? "One interleaved page" : "Sample report|The first paragraph has two lines and a [link](https://example.com/)|{Second} page \xc3\xa9";
        Check(string(got) == expected && got.route == "decode:document:encode", "sample route: " + string(got));
        Check(got.report.front().first == "variant" && got.report.front().second == (isOpen ? "openxps" : "xps"), "report");
        for (const auto& decoder : formats.decoders())
            for (const auto& option : decoder.options)
                for (const std::string value : {"true", "false"}) {
                    if (option.type != "boolean") continue;
                    registry::Options options;
                    options.set(option.name, value);
                    Check(bool(formats.convert(sample.format, "flat", sample.bytes, options)), "option " + option.name);
                }
    }
    const auto& sample = formats.samples().front();
    registry::Options options;
    options.set("page_breaks", "true"); options.set("detect_headings", "true");
    Check(string(formats.convert("xps", "flat", sample.bytes, options)) == "#1 Sample report|The first paragraph has two lines and a [link](https://example.com/)|---|{Second} page \xc3\xa9", "options through the registry");
    options = {}; options.set("page_breaks", "yes");
    Check(string(formats.convert("xps", "flat", sample.bytes, options)) == "error:invalid_options", "malformed boolean");
    options = {}; options.set("dpi", "9");
    Check(string(formats.convert("xps", "flat", sample.bytes, options)) == "error:invalid_options", "unknown option");
    registry::Limits limits; limits.maximumSourceBytes = 8;
    Check(string(formats.convert("xps", "flat", sample.bytes, {}, limits)) == "error:source_limit", "registry limit");
    Check(!formats.format("xps")->sniff({}) && !formats.format("xps")->sniff(Raw("PK\3\4 not a package, only a signature")), "sniff rejects others");
}
// Compares every fixture and sample with tests/xps_reference.py where python3 exists.
void Reference(const char* self) {
    if (std::system("python3 -I -c 'import zipfile' >/dev/null 2>&1") != 0) { std::printf("python3 not found: reference comparison skipped\n"); return; }
    const auto directory = std::filesystem::temp_directory_path() / ("arken-fmt-xps-" + std::to_string(getpid()));
    std::filesystem::create_directory(directory);
    const auto write = [&](const std::string& name, std::span<const std::byte> bytes) {
        std::ofstream(directory / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    };
    for (const auto& [name, file] : Fixtures()) write(name + ".xps", Raw(file));
    registry::Registry formats;
    arken_fmt_xps_register(formats);
    for (const auto& sample : formats.samples()) write(sample.name + "." + sample.format, sample.bytes);
    const auto command = "python3 -I '" ARKEN_FMT_CAPSULE_DIR "/tests/xps_reference.py' --compare '" + std::filesystem::absolute(self).string() + "' '" + directory.string() + "'/*";
    const auto status = std::system(command.c_str());
    std::filesystem::remove_all(directory);
    Check(status == 0, "the reference extractor disagrees");
}
// --extract FILE: one paragraph per line (inner line breaks as 0x01), for the reference comparison.
int Extract(const char* path) {
    std::ifstream in(path, std::ios::binary);
    const std::string file((std::istreambuf_iterator<char>(in)), {});
    const auto r = xps::Decode(Raw(file));
    if (!r) { std::fprintf(stderr, "%s\n", std::string(xps::ErrorCode(r.error)).c_str()); return 3; }
    for (const auto& block : r.document.blocks) {
        std::string line;
        for (const auto& run : block.runs) line += run.text;
        for (auto& c : line)
            if (c == '\n') c = '\x01';
        std::printf("%s\n", line.c_str());
    }
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(xps::revision).c_str()); return 0; }
        if (!std::strcmp(argv[i], "--extract") && i + 1 < argc) return Extract(argv[i + 1]);
    }
    try {
        Variants(); Report(); LinksAndStyles(); OptionsAndHeadings(); Rejections(); LimitBoundaries(); Amplification(); RegistryRoute(); Sweeps(); Reference(argv[0]);
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("XPS format checks passed: %u\n", checks);
    return 0;
}
