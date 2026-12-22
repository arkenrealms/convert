#include "arken_fmt_doc_v1/doc.hpp"
#include "arken_fmt_doc_v1/src/builder.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace doc = arken::fmt::doc;
namespace build = arken::fmt::doc::builder;
namespace model = arken::document::v1;
namespace registry = arken::file_conversion::v1::registry;
using build::operator+;
using build::Sprm;
unsigned long checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}

// Compact readable form of the model, used for exact comparisons.
std::string Show(const std::vector<model::Run>& runs) {
    std::string out;
    for (const auto& run : runs) {
        std::string text = run.text;
        if (run.italic) text = "<i>" + text + "</i>";
        if (run.bold) text = "<b>" + text + "</b>";
        if (!run.link.empty()) text = "<a " + run.link + ">" + text + "</a>";
        out += text;
    }
    return out;
}
std::string Show(const model::Document& document) {
    std::string out;
    for (const auto& block : document.blocks) {
        switch (block.kind) {
        case model::BlockKind::paragraph: out += "p "; break;
        case model::BlockKind::heading: out += "h" + std::to_string(block.level) + " "; break;
        case model::BlockKind::list_item: out += (block.ordered ? "ol" : "ul") + std::to_string(block.level) + " "; break;
        case model::BlockKind::table: out += "table"; break;
        case model::BlockKind::thematic_break: out += "---"; break;
        default: out += "?"; break;
        }
        out += Show(block.runs);
        for (const auto& row : block.rows) {
            out += "\n ";
            for (const auto& cell : row) out += "[" + Show(cell) + "]";
        }
        out += "\n";
    }
    return out;
}
void Expect(const build::Spec& spec, const std::string& expected, const std::string& what) {
    const auto decoded = doc::Decode(build::Build(spec));
    Check(bool(decoded), what + ": " + std::string(doc::ErrorCode(decoded.error)) + " " + decoded.containerCode);
    const auto shown = Show(decoded.document);
    Check(shown == expected, what + "\n--- got\n" + shown + "--- expected\n" + expected);
}
build::Paragraph Par(std::u16string text, build::Buffer properties = {}, std::uint32_t style = 0) {
    return {std::move(text), style, std::move(properties), {}};
}
const char* const featureText =
    "h1 Sample report\n"
    "p Plain, <b>bold</b> and <i>italic</i> text \u2014 caf\u00e9.\n"
    "p See <a https://example.com/>the site</a> now.\n"
    "h2 Details\n"
    "ul0 First\n"
    "ol0 Second\n"
    "ol1 Second, nested\n"
    "table\n [Name][Value]\n [Alpha][1]\n"
    "p Line one\nline two\n"
    "---\n"
    "p After the page break.\n";

void Pieces() {
    auto spec = build::FeatureSpec();
    for (const std::size_t size : {0u, 1u, 2u, 3u, 7u, 50u, 1000u})
        for (const bool wide : {false, true})
            for (const bool first : {false, true}) {
                spec.pieceCharacters = size;
                spec.wideOnly = wide;
                spec.firstTable = first;
                Expect(spec, featureText, "piece size " + std::to_string(size));
            }
    // No piece table: only for files that were never fast-saved.
    spec.pieceCharacters = 0;
    spec.wideOnly = true;
    spec.writePieces = false;
    Expect(spec, featureText, "implicit piece");
    spec.flags |= 4;
    Check(doc::Decode(build::Build(spec)).error == doc::Error::corrupt_piece_table, "fast-saved file without pieces accepted");

    // Properties attached to a piece: short form and list form.
    build::Spec one;
    one.paragraphs = {Par(u"abc\r")};
    one.piecePrm = (0x55u << 1) | (1u << 8);
    Expect(one, "p <b>abc</b>\n", "short piece property");
    one.pieceProperties = {Sprm(0x0836, 1), Sprm(0x0835, 1) + Sprm(0x460b, 1)};
    one.piecePrm = (1u << 1) | 1;
    Expect(one, "ul0 <b>abc</b>\n", "piece property list");
    one.piecePrm = (9u << 1) | 1;
    Check(doc::Decode(build::Build(one)).stats.anomalies == 1, "unknown piece property list not counted");
}
void Characters() {
    build::Spec spec;
    // Every byte of a compressed piece, through a hand-patched character.
    spec.paragraphs = {Par(u"x\r")};
    const auto base = build::Build(spec);
    std::size_t at = 0;
    for (std::size_t i = 0; i + 1 < base.size(); ++i)
        if (base[i] == std::byte{'x'} && base[i + 1] == std::byte{'\r'}) at = i;
    Check(at != 0, "text not found");
    const char16_t specials[32] = {0x20ac, 0, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017d, 0,
        0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0, 0x017e, 0x0178};
    for (unsigned c = 0x21; c < 0x100; ++c) {
        auto bytes = base;
        bytes[at] = std::byte(c);
        const auto decoded = doc::Decode(bytes);
        const unsigned unicode = c >= 0x80 && c < 0xa0 ? specials[c - 0x80] : c == 0x7f ? 0 : c;
        std::string expected;
        if (unicode >= 0x800) expected = {char(0xe0 | (unicode >> 12)), char(0x80 | ((unicode >> 6) & 63)), char(0x80 | (unicode & 63))};
        else if (unicode >= 0x80) expected = {char(0xc0 | (unicode >> 6)), char(0x80 | (unicode & 63))};
        else if (unicode) expected = {char(unicode)};
        Check(bool(decoded) && Show(decoded.document) == (expected.empty() ? "" : "p " + expected + "\n"), "byte " + std::to_string(c));
        Check(decoded.stats.controlCharacters == (unicode ? 0u : 1u), "control count " + std::to_string(c));
    }
    spec.paragraphs = {Par(u"a\u001eb\u001fc\u0001\u0008\u0002\u0005d\te\u000bf\u000eg\u0003h\r"), Par(u"\U0001f600 \xd800x\xdc00 \xffff\r"), Par(u" \t\r")};
    spec.wideOnly = true;
    Expect(spec, "p a\u2011bcd\te\nf\ngh\np \U0001f600 \ufffdx\ufffd \ufffd\n", "special characters");
    const auto s = doc::Decode(build::Build(spec)).stats;
    Check(s.pictures == 1 && s.drawings == 1 && s.noteReferences == 1 && s.annotationReferences == 1 && s.optionalHyphens == 1
        && s.columnBreaks == 1 && s.controlCharacters == 1 && s.invalidCharacters == 3 && s.emptyParagraphs == 1, "special character counts");

    // Symbol fonts: sprmCSymbol and private-use text.
    spec = {};
    spec.fonts = {u"Times New Roman", u"Symbol", u"Wingdings", u"Webdings"};
    const auto font = [](unsigned f) { return Sprm(0x4a4f, f) + Sprm(0x4a51, f); };
    const auto special = [](unsigned f, unsigned c) { return Sprm(0x0855, 1) + Sprm(0x6a09, f | (c << 16)); };
    spec.paragraphs = {{u"\xf061(\xf0fc(\xf041!(\r", 0, {}, {{0, 1, font(1)}, {1, 1, special(1, 0xf0b7)}, {2, 1, font(2)}, {3, 1, special(2, 0xf0e0)},
        {4, 1, font(3)}, {5, 1, font(3)}, {6, 1, special(0, 0x263a)}}}};
    Expect(spec, "p \u03b1\u2022\u2714\u2192\uf041!\u263a\n", "symbols");
    spec.paragraphs = {{u"\u00feok a(\r", 0, {}, {{0, 1, font(2)}, {4, 1, font(1)}, {5, 1, font(3)}}}};
    Expect(spec, "p \u2611ok \u03b1(\n", "symbol font over 8-bit codes");
}
void Properties() {
    build::Spec spec;
    const auto bold = Sprm(0x0835, 1), italic = Sprm(0x0836, 1);
    spec.styles = {{0, 1, 0x0fff, {}, {}, true},
        {1, 1, 0, {}, bold, true},                    // 1 heading 1
        {9, 1, 0, {}, {}, true},                      // 2 heading 9
        {0x0ffe, 1, 1, {}, {}, true},                 // 3 based on heading 1
        {0x0ffe, 1, 1, Sprm(0x2640, 9), {}, true},    // 4 based on heading 1, body level
        {0x0ffe, 1, 0, Sprm(0x2640, 2), {}, true},    // 5 outline level 3
        {0x0ffe, 1, 0, Sprm(0x460b, 1), bold, true},  // 6 bulleted, bold
        {0x0ffe, 2, 0x0fff, {}, bold, true},          // 7 character style: bold
        {0, 1, 0, {}, {}, false},                     // 8 unused slot
        {62, 1, 0, {}, {}, true},                     // 9 Title
        {0x0ffe, 1, 11, {}, italic, true},            // 10 <-> 11 based on each other
        {0x0ffe, 1, 10, {}, {}, true}};
    spec.lists = {{23}, {255}, {0}};
    const auto span = [](std::u16string text, std::uint32_t style, build::Buffer p) { const auto n = text.size() - 1; return build::Paragraph{std::move(text), style, {}, {{0, n, std::move(p)}}}; };
    spec.paragraphs = {Par(u"a\r", {}, 1), Par(u"b\r", {}, 2), Par(u"c\r", {}, 3), Par(u"d\r", {}, 4), Par(u"e\r", {}, 5), Par(u"f\r", {}, 6),
        span(u"g\r", 0, Sprm(0x4a30, 7)), span(u"h\r", 6, Sprm(0x4a30, 7)), span(u"i\r", 6, Sprm(0x0835, 0x81)), span(u"j\r", 6, Sprm(0x0835, 0x80)),
        span(u"k\r", 1, bold + italic), Par(u"l\r", {}, 8), Par(u"m\r", {}, 9), Par(u"n\r", {}, 400), Par(u"o\r", Sprm(0x2640, 3)), Par(u"p\r", Sprm(0x460b, 2)),
        Par(u"q\r", Sprm(0x460b, 3) + Sprm(0x260a, 5)), Par(u"r\r", Sprm(0x460b, 0), 6), Par(u"s\r", Sprm(0x460b, 77)), Par(u"t\r", Sprm(0x460b, 1), 1),
        span(u"u\r", 0, Sprm(0x0800, 1)), span(u"v\r", 0, Sprm(0x083c, 1)), Par(u"w\r", {}, 11)};
    Expect(spec, "h1 a\nh6 b\nh1 c\np <b>d</b>\nh3 e\nul0 <b>f</b>\np <b>g</b>\nul0 h\nul0 i\nul0 <b>j</b>\nh1 <i>k</i>\np l\nh1 m\np n\nh4 o\nul0 p\nol5 q\n"
        "p <b>r</b>\nul0 s\nh1 t\np v\np <i>w</i>\n", "styles and lists");
    const auto s = doc::Decode(build::Build(spec)).stats;
    Check(s.clampedHeadings == 1 && s.numberedHeadings == 1 && s.deletedCharacters == 1 && s.hiddenCharacters == 1, "property counts");

    // Property list kept in the Data stream; an endless indirection is refused.
    spec = {};
    spec.data = build::Buffer(8);
    const auto list = Sprm(0x2640, 1) + Sprm(0x6646, 8);
    build::Put(spec.data, list.size(), 2);
    build::Join(spec.data, list);
    spec.paragraphs = {Par(u"a\r", Sprm(0x6646, 8)), Par(u"b\r", Sprm(0x6646, 0x7fffffff))};
    Expect(spec, "h2 a\np b\n", "properties in Data");
    Check(doc::Decode(build::Build(spec)).stats.anomalies == 2, "indirection not counted");

    // Variable-length records before the interesting one, and a record cut short.
    build::Buffer tabs, tableRecord, cut;
    build::Put(tabs, 0xc615, 2);
    build::Put(tabs, 255, 1);
    build::Put(tabs, 1, 1);
    build::Put(tabs, 0, 4);
    build::Put(tabs, 1, 1);
    build::Put(tabs, 0, 3);
    build::Put(tableRecord, 0xd608, 2);
    build::Put(tableRecord, 4, 2);
    build::Put(tableRecord, 0, 3);
    build::Put(cut, 0xc63e, 2);
    build::Put(cut, 200, 1);
    spec.data.clear();
    spec.paragraphs = {Par(u"a\r", tabs + tableRecord + Sprm(0x2640, 0)), Par(u"b\r", Sprm(0x2640, 0) + cut)};
    Expect(spec, "h1 a\nh1 b\n", "variable records");
}
void Tables() {
    build::Spec spec;
    const auto in = [](unsigned depth) { return Sprm(0x2416, 1) + Sprm(0x6649, depth); };
    const auto cell = in(1), end = in(1) + Sprm(0x2417, 1), inner = in(2) + Sprm(0x244b, 1), innerEnd = in(2) + Sprm(0x244b, 1) + Sprm(0x244c, 1);
    spec.paragraphs = {Par(u"a\r", cell), Par(u"b\u0007", cell), Par(u"\u0007", cell), Par(u"\u0007", end), // two paragraphs, empty cell
        Par(u"x\r", cell), Par(u"1\r", inner), Par(u"2\r", inner), Par(u"\r", innerEnd), Par(u"3\r", inner), Par(u"4\r", inner), Par(u"\r", innerEnd), Par(u"y\u0007", cell), Par(u"z\u0007", cell), Par(u"\u0007", end),
        Par(u"text\r"), Par(u"open\u0007", cell), Par(u"after\r")};
    Expect(spec, "table\n [a\nb][]\n [x\n1\t2\n3\t4\ny][z]\np text\ntable\n [open]\np after\n", "tables");
    const auto s = doc::Decode(build::Build(spec)).stats;
    Check(s.tables == 2 && s.nestedTableCells == 4 && s.anomalies == 1, "table counts");
    // Page break inside a cell and a table that ends the document.
    spec.paragraphs = {Par(u"a\u000cb\u0007", cell), Par(u"\u0007", end)};
    Expect(spec, "table\n [a\nb]\n", "break in cell");
}
void Fields() {
    build::Spec spec;
    const auto field = [](std::u16string code, std::u16string result) { return u"\u0013" + code + u"\u0014" + result + u"\u0015"; };
    spec.paragraphs = {Par(field(u" PAGE ", u"7") + u" of 9\r"),
        Par(field(u" HYPERLINK \"http://a.test/x\" \\l \"top\" \\o \"tip\" ", u"A") + field(u"HYPERLINK mailto:b@c.test", u"B") + field(u" HYPERLINK \\l \"mark\" ", u"C") + u"\r"),
        Par(field(u" TOC \\o ", field(u" HYPERLINK \\l \"_Toc1\" ", u"One\t" + field(u" PAGEREF _Toc1 ", u"1")) + u"\r"), Sprm(0x2640, 9)), // result over paragraphs
        Par(u"x" + field(u" IF " + field(u" SECRET ", u"hidden") + u" = 1 ", u"shown") + u"\r"),
        Par(u"\u0013 SYMBOL 183 \\f \"Symbol\" \\s 10 \u0015|\u0013 MACROBUTTON Run [Click here] \u0015|\u0013 XE \"index\" \u0015|\r"),
        Par(field(u" OUTER \u0013 SYMBOL 65 \u0015 ", u"r") + u"\r"),
        Par(u"\u0013 QUOTE one\r two \u0014three\u0015\r"),
        Par(u"\u0015stray \u0014marks \u0013 kept\r")};
    // The TOC field closes in its own paragraph here; reopen it to cover results that span paragraphs.
    spec.paragraphs[2].text = u"\u0013 TOC \\o \u0014First\r";
    spec.paragraphs.insert(spec.paragraphs.begin() + 3, Par(u"Second\u0015\r"));
    Expect(spec, "p 7 of 9\np <a http://a.test/x#top>A</a><a mailto:b@c.test>B</a>C\np First\np Second\np xshown\np \u2022|[Click here] |"
        "|\np r\np three\np stray marks  kept\n", "fields");
    const auto s = doc::Decode(build::Build(spec)).stats;
    Check(s.links == 2 && s.internalLinks == 1 && s.unmatchedFieldMarks == 3 && s.fieldsWithoutResult == 1, "field counts");

    // A deleted SYMBOL field stays deleted; a symbol without a Unicode mapping is counted.
    const std::u16string symbolField = u"\u0013 SYMBOL 183 \\f \"Symbol\" \u0015";
    spec.paragraphs = {{u"a" + symbolField + u"b\r", 0, {}, {{1, symbolField.size(), Sprm(0x0800, 1)}}}, Par(u"\u0013 SYMBOL 61505 \\f \"Webdings\" \u0015\r")};
    Expect(spec, "p ab\np \uf041\n", "deleted and unmapped symbol fields");
    const auto marked = doc::Decode(build::Build(spec)).stats;
    Check(marked.deletedCharacters == 1 && marked.symbolsUnmapped == 1, "symbol field counts");

    doc::Limits limits;
    for (const std::size_t depth : {64u, 65u}) {
        spec.paragraphs = {Par(std::u16string(depth, u'\u0013') + u"\u0014x" + std::u16string(depth, u'\u0015') + u"\r")};
        Check(doc::Decode(build::Build(spec), limits).error == (depth <= limits.maximumFieldDepth ? doc::Error::none : doc::Error::field_depth_limit), "field depth limit");
    }
}
void Stories() {
    build::Spec spec;
    spec.paragraphs = {Par(u"One\u0002\r"), Par(u"Two\u000c"), Par(u"Three\u000c"), Par(u"Four\r")};
    spec.sections = {{0, 2}, {9, 0}, {15, 2}};
    spec.otherStories = u"NOTE\rHEAD\rANNOT\rEND\rBOX\r";
    const std::uint32_t lengths[7] = {5, 5, 0, 6, 4, 4, 0};
    std::copy(std::begin(lengths), std::end(lengths), spec.storyLengths);
    spec.extraStreams = {{"Macros", {}}};
    Expect(spec, "p One\np Two\np Three\n---\np Four\n", "stories and sections");
    const auto s = doc::Decode(build::Build(spec)).stats;
    Check(s.footnoteCharacters == 5 && s.headerCharacters == 5 && s.annotationCharacters == 6 && s.endnoteCharacters == 4 && s.textBoxCharacters == 4
        && s.continuousSections == 1 && s.pageBreaks == 1 && s.noteReferences == 1 && s.macros && s.nFib == 0xc1 && !s.isTemplate, "story counts");
    Check(s.unassignedCharacters == 0, "declared stories counted as unassigned");
    auto undeclared = spec; // the header claims fewer characters than the piece table holds
    undeclared.storyLengths[3] = 0;
    Check(doc::Decode(build::Build(undeclared)).stats.unassignedCharacters == 6, "undeclared text not counted");
    spec.flags |= 1;
    Check(doc::Decode(build::Build(spec)).stats.isTemplate, "template flag");
    spec = {};
    const auto empty = doc::Decode(build::Build(spec));
    Check(bool(empty) && empty.document.blocks.empty(), "empty document");
}
void Rejections() {
    const auto error = [](const build::Spec& spec) { return doc::Decode(build::Build(spec)).error; };
    auto spec = build::FeatureSpec();
    spec.flags |= 0x100;
    Check(error(spec) == doc::Error::encrypted, "encrypted file accepted");
    spec = build::FeatureSpec();
    spec.flags |= 0x8000;
    Check(error(spec) == doc::Error::encrypted, "obfuscated file accepted");
    spec = build::FeatureSpec();
    spec.magic = 0xa5dc;
    Check(error(spec) == doc::Error::unsupported_version, "Word 95 magic accepted");
    spec.magic = 0xa5ec;
    spec.version = 0x68;
    Check(error(spec) == doc::Error::unsupported_version, "Word 95 version accepted");
    spec.magic = 0x1234;
    Check(error(spec) == doc::Error::corrupt_header, "foreign magic accepted");
    Check(doc::Decode(build::CompoundFile({{"Workbook", {}}})).error == doc::Error::not_word_document, "workbook accepted");
    Check(doc::Decode(build::CompoundFile({{"EncryptedPackage", {}}})).error == doc::Error::encrypted, "encrypted OOXML accepted");
    Check(!doc::Sniff(build::CompoundFile({{"Workbook", {}}})), "workbook sniffed");
    Check(doc::Decode({}).error == doc::Error::wrong_magic, "empty source accepted");
    build::Buffer raw(64);
    build::Set(raw, 0, 0xa5db, 2);
    Check(doc::Decode(raw).error == doc::Error::unsupported_version, "Word 2 file accepted");

    // Damage to single header fields.
    const auto patched = [](std::size_t at, std::uint64_t value, unsigned width) {
        auto bytes = build::Build(build::FeatureSpec());
        std::size_t word = 0;
        for (std::size_t i = 512; i < bytes.size(); i += 512)
            if (bytes[i] == std::byte{0xec} && bytes[i + 1] == std::byte{0xa5}) word = i;
        build::Set(bytes, word + at, value, width);
        const auto decoded = doc::Decode(bytes);
        Check(decoded.document.blocks.empty() == !decoded, "failure with content");
        return decoded.error;
    };
    Check(patched(0x4c, 0xffffffffu, 4) == doc::Error::corrupt_header, "negative text length");
    Check(patched(0x4c, 5000, 4) == doc::Error::corrupt_piece_table, "text longer than its pieces");
    Check(patched(0x20, 0xffff, 2) == doc::Error::corrupt_header, "short array size");
    Check(patched(0x98, 0xffff, 2) == doc::Error::corrupt_header, "pair count");
    Check(patched(0x0a, 0x1000, 2) == doc::Error::missing_table_stream, "missing table stream");
    Check(patched(0x9a + 33 * 8, 0x7ffffff0, 4) == doc::Error::corrupt_piece_table, "piece table offset");
    Check(patched(0x9a + 33 * 8 + 4, 9, 4) == doc::Error::corrupt_piece_table, "piece table size");
    Check(patched(0x9a + 13 * 8, 0xffffffffu, 4) == doc::Error::corrupt_formatting, "paragraph page offset");
    Check(patched(0x9a + 12 * 8 + 4, 13, 4) == doc::Error::corrupt_formatting, "character page size");
    Check(patched(0x9a + 1 * 8, 0xfffffff0u, 4) == doc::Error::corrupt_styles, "style sheet offset");
}
void LimitChecks() {
    const auto spec = build::FeatureSpec();
    const auto bytes = build::Build(spec);
    const auto full = doc::Decode(bytes);
    const auto boundary = [&](std::uint64_t doc::Limits::* field, std::uint64_t exact, doc::Error error) {
        doc::Limits limits;
        limits.*field = exact;
        Check(bool(doc::Decode(bytes, limits)), "exact limit refused: " + std::string(doc::ErrorCode(error)));
        limits.*field = exact - 1;
        const auto refused = doc::Decode(bytes, limits);
        Check(refused.error == error && refused.document.blocks.empty(), "limit ignored: " + std::string(doc::ErrorCode(error)));
    };
    boundary(&doc::Limits::maximumSourceBytes, bytes.size(), doc::Error::source_limit);
    boundary(&doc::Limits::maximumCharacters, full.stats.characters, doc::Error::text_limit);
    boundary(&doc::Limits::maximumItems, full.document.blocks.size() + 4, doc::Error::item_limit);
    const auto smallest = [&](std::uint64_t doc::Limits::* field) {
        std::uint64_t low = 0, high = 1u << 20;
        while (low < high) {
            const auto middle = (low + high) / 2;
            doc::Limits limits;
            limits.*field = middle;
            if (doc::Decode(bytes, limits)) high = middle;
            else low = middle + 1;
        }
        return low;
    };
    boundary(&doc::Limits::maximumModelBytes, smallest(&doc::Limits::maximumModelBytes), doc::Error::text_limit);
    boundary(&doc::Limits::maximumPropertyBytes, smallest(&doc::Limits::maximumPropertyBytes), doc::Error::work_limit);
}
void Damage() {
    const auto bytes = build::Build(build::FeatureSpec());
    for (std::size_t cut = 0; cut < bytes.size(); cut += cut < 1100 ? 1 : 37) {
        const auto decoded = doc::Decode(std::span(bytes).first(cut));
        // The last sector may be short: only the zero padding of the last stream is missing then.
        Check((!decoded && decoded.document.blocks.empty()) || Show(decoded.document) == featureText, "truncated file accepted at " + std::to_string(cut));
    }
    std::uint32_t seed = 20260101;
    const auto next = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    auto rich = build::FeatureSpec();
    rich.pieceProperties = {Sprm(0x0835, 1)};
    rich.piecePrm = 1;
    rich.sections = {{0, 2}, {20, 0}};
    rich.data = build::Buffer(8);
    const auto second = build::Build(rich);
    unsigned accepted = 0;
    for (unsigned i = 0; i < 40000; ++i) {
        auto mutated = i % 2 ? bytes : second;
        for (unsigned k = 1 + next() % 4; k; --k) {
            const std::size_t at = next() % 5 ? 512 + next() % (mutated.size() - 512) : next() % 512;
            static constexpr unsigned char values[] = {0, 1, 0x7f, 0x80, 0xff};
            mutated[at] = next() % 2 ? std::byte(next() & 0xff) : std::byte(values[next() % 5]);
        }
        const auto first = doc::Decode(mutated);
        Check(first || first.document.blocks.empty(), "failure with content");
        accepted += bool(first);
        if (i % 50 == 0) {
            const auto again = doc::Decode(mutated);
            Check(again.error == first.error && Show(again.document) == Show(first.document), "not deterministic");
        }
    }
    Check(accepted > 1000 && accepted < 39999, "mutation sweep is not meaningful");
}
void Registry() {
    registry::Registry formats;
    arken_fmt_doc_register(formats);
    const auto* format = formats.format("doc");
    Check(format && formats.formatForFileName("Old Letter.DOC") == format && formats.formatForFileName("normal.dot") == format, "format lookup failed");
    // A readable stand-in for the server's document encoders.
    registry::FormatInfo info;
    info.id = "shown";
    info.name = "Test";
    info.family = "document";
    info.extensions = {"shown"};
    info.mediaType = "text/plain";
    formats.addFormat(info);
    format = formats.format("doc"); // adding a format may move the others
    registry::Encoder encoder;
    encoder.format = "shown";
    encoder.model = "document";
    encoder.run = [](const registry::Model& value, const registry::Options&, const registry::Limits&) {
        registry::Encoded result;
        for (const char c : Show(registry::ModelAs<model::Document>(value))) result.bytes.push_back(std::byte(static_cast<unsigned char>(c)));
        return result;
    };
    formats.addEncoder(encoder);
    Check(formats.samples().size() == 2, "samples missing");
    const char* const expected[] = {featureText, "p Hello from Word.\np Unicode: \u03b1\u03b2\u03b3 \U0001f600\n"};
    std::size_t index = 0;
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert("doc", "shown", sample.bytes);
        Check(bool(converted), "sample not converted");
        std::string text;
        for (const auto b : converted.bytes) text.push_back(static_cast<char>(b));
        Check(text == expected[index++], "sample text: " + text);
        Check(format->sniff(sample.bytes), "sniff rejected its own sample");
        Check(formats.convert("doc", "shown", sample.bytes).bytes == converted.bytes, "registry route is not deterministic");
        Check(!converted.report.empty() && converted.report[0].second == "193", "report missing");
    }
    registry::Options options;
    options.set("quality", "5");
    Check(formats.convert("doc", "shown", formats.samples()[0].bytes, options).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits;
    limits.maximumSourceBytes = 8;
    Check(formats.convert("doc", "shown", formats.samples()[0].bytes, {}, limits).failure->code == "source_limit", "registry source limit ignored");
    auto cut = formats.samples()[0].bytes;
    cut.resize(4096);
    Check(formats.convert("doc", "shown", cut).failure->code == "truncated", "container failure code lost");
}

// Oracle help: --dump FILE prints the model as text; --report FILE prints one status line.
int Tool(const std::string& mode, const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<char> raw{std::istreambuf_iterator<char>(in), {}};
    const auto bytes = std::as_bytes(std::span(raw));
    registry::Registry formats;
    arken_fmt_doc_register(formats);
    const auto decoded = formats.decoders()[0].run(bytes, {}, {});
    if (!decoded) {
        std::printf("FAIL %s\n", decoded.failure->code.c_str());
        return 2;
    }
    if (mode == "--report") {
        std::printf("OK");
        for (const auto& [name, value] : decoded.report) std::printf(" %s=%s", name.c_str(), value.c_str());
        std::printf("\n");
    } else {
        std::printf("%s", Show(registry::ModelAs<model::Document>(decoded.model)).c_str());
    }
    return 0;
}
}
int main(int argc, char** argv) {
    if (argc == 3) return Tool(argv[1], argv[2]);
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(doc::revision).c_str());
            return 0;
        }
    try {
        Pieces();
        Characters();
        Properties();
        Tables();
        Fields();
        Stories();
        Rejections();
        LimitChecks();
        Damage();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Word document format checks passed: %lu\n", checks);
    return 0;
}
