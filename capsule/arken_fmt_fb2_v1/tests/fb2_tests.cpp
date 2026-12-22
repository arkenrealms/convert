#include "arken_fmt_fb2_v1/fb2.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {
namespace fb2 = arken::fmt::fb2;
namespace document = arken::document::v1;
namespace registry = arken::file_conversion::v1::registry;
using K = document::BlockKind;
using E = fb2::Error;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
std::span<const std::byte> Raw(std::string_view text) { return std::as_bytes(std::span(text)); }
std::string Text(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }

// A readable form of the model: one line per block, *bold*, /italic/, text{link}, "|" for line breaks.
std::string Inline(const std::vector<document::Run>& runs) {
    std::string out;
    for (const auto& run : runs) {
        if (run.bold) out += '*';
        if (run.italic) out += '/';
        for (const auto c : run.text) out += c == '\n' ? '|' : c;
        if (run.italic) out += '/';
        if (run.bold) out += '*';
        if (!run.link.empty()) out += "{" + run.link + "}";
    }
    return out;
}
std::string Dump(const document::Document& model) {
    std::string out;
    for (const auto& block : model.blocks) {
        switch (block.kind) {
            case K::paragraph: out += "P " + Inline(block.runs); break;
            case K::heading: out += "H" + std::to_string(block.level) + " " + Inline(block.runs); break;
            case K::list_item: out += "L " + Inline(block.runs); break;
            case K::block_quote: out += "Q " + Inline(block.runs); break;
            case K::thematic_break: out += "-"; break;
            case K::code_block: out += "C " + Inline(block.runs); break;
            case K::table:
                out += "T";
                for (const auto& row : block.rows) {
                    out += " [";
                    for (std::size_t i = 0; i < row.size(); ++i) out += (i ? ";" : "") + Inline(row[i]);
                    out += "]";
                }
                break;
        }
        out += '\n';
    }
    return out;
}
std::string Book(std::string_view body, std::string_view info = "<book-title>T</book-title>") {
    return "<?xml version=\"1.0\"?><FictionBook xmlns=\"http://www.gribuser.ru/xml/fictionbook/2.0\" xmlns:l=\"http://www.w3.org/1999/xlink\">"
        "<description><title-info>" + std::string(info) + "</title-info></description>" + std::string(body) + "</FictionBook>";
}
std::string Section(std::string_view content) { return Book("<body><section>" + std::string(content) + "</section></body>"); }
fb2::DecodeResult Read(std::string_view text, const fb2::DecodeOptions& options = {}, const fb2::Limits& limits = {}) {
    return fb2::Decode(Raw(text), options, limits);
}
void Expect(std::string_view source, std::string_view expected, const std::string& what, const fb2::DecodeOptions& options = {}) {
    const auto decoded = Read(source, options);
    Check(bool(decoded), what + ": " + std::string(fb2::ErrorCode(decoded.error)));
    const auto actual = Dump(decoded.document);
    Check(actual == expected, what + ":\n" + actual + "expected:\n" + std::string(expected));
}
void Rejects(std::string_view source, E error, const std::string& what, const fb2::Limits& limits = {}) {
    const auto decoded = Read(source, {}, limits);
    Check(decoded.error == error && decoded.document.blocks.empty(), what + " gave " + std::string(fb2::ErrorCode(decoded.error)));
    Check(!fb2::ErrorMessage(error).empty() && fb2::ErrorCode(error) != "unknown", "error text missing");
}

void Structure() {
    Expect(Book("<body><title><p>Ada</p><p>Book</p></title><epigraph><p>Q</p><text-author>Who</text-author></epigraph>"
                "<section><title><p>One</p><empty-line/><p><emphasis>1</emphasis></p></title><p>a</p>"
                "<section><title><p>Two</p></title><p>b</p></section><section><p>c</p></section></section></body><body><section><title><p>More</p></title><p>d</p></section></body>",
               "<genre>sf</genre><author><first-name>Ada</first-name><middle-name>B.</middle-name><last-name> Reader </last-name></author>"
               "<author><nickname>nick</nickname></author><author><nickname/></author><book-title>\n The  Book </book-title>"),
        "H1 The Book\nP Ada B. Reader, nick\nH1 Ada|Book\nQ Q\nQ Who\nH2 One|/1/\nP a\nH3 Two\nP b\nP c\nH2 More\nP d\n", "sections");
    Expect(Book("<body><title><p>T</p></title><section><p>x</p></section></body>"), "H1 T\nP x\n", "duplicate title");
    Expect(Section("<p> a <strong>b<emphasis> c</emphasis></strong> d\n e</p><p>x<a l:href=\"https://e.org/?a=1&amp;b=2\">y <strong>z</strong></a><a l:href=\"#n\" type=\"note\">[1]</a></p>"),
        "H1 T\nP a *b**/ c/* d e\nP xy {https://e.org/?a=1&b=2}*z*{https://e.org/?a=1&b=2}[1]\n", "inline");
    Expect(Section("<subtitle>S</subtitle><p>a<sup>2</sup><style name=\"x\">b</style><strikethrough>c</strikethrough></p><cite><p>q</p><subtitle>s</subtitle><poem><stanza><v>1</v><v>2</v></stanza></poem><text-author>A</text-author></cite>"),
        "H1 T\nP *S*\nP a2bc\nQ q\nQ *s*\nQ 1|2\nQ A\n", "subtitle and cite");
    Expect(Section("<poem><title><p>PT</p><p>2</p></title><epigraph><p>e</p></epigraph><stanza><title><p>ST</p></title><v>a</v><v><emphasis>b</emphasis></v></stanza>"
                   "<stanza><v>c</v></stanza><text-author>W</text-author><date value=\"1900-01-01\">1900</date></poem>"),
        "H1 T\nP *PT*|*2*\nQ e\nP *ST*\nP a|/b/\nP c\nP W\nP 1900\n", "poem");
    Expect(Section("<empty-line/><p>a</p><empty-line/><empty-line/><p>b</p><empty-line/><section><title><p>h</p></title><empty-line/><p>c</p><empty-line/></section>"),
        "H1 T\nP a\n-\nP b\nH3 h\nP c\n", "empty lines");
    Check(Read(Section("<p>a</p><empty-line/><empty-line/><p>b</p>")).report.emptyLinesCollapsed == 1, "collapsed empty lines not counted");
    Expect(Section("<p><code>  int a;\tb</code></p><p> <code></code> </p><p><code>}</code></p><p>use <code>x  y</code></p><p><code>z</code></p>"),
        "H1 T\nC   int a;\tb||}\nP use x y\nC z\n", "code");
    Expect(Section("<table><tr><th>a</th><th colspan=\"2\">b</th></tr><tr><td rowspan=\"2\">c</td><td>d</td><td><p>e</p><p>f</p></td></tr><tr><td><strong>g</strong></td></tr><tr/></table><table/>"),
        "H1 T\nT [a;b;] [c;d;e|f] [;*g*;]\n", "table");
    Expect(Section("<table><tr><td>a</td><td rowspan=\"3\">b</td></tr><tr><td>c</td></tr><tr/></table>"), "H1 T\nT [a;b] [c;] [;]\n", "row span");
    const auto images = Read(Section("<p>a<image l:href=\"#i\" alt=\"A cat\"/>b</p><image l:href=\"#j\"/>"));
    Check(images.report.imagesDropped == 2 && images.report.imageDescriptionsDropped == 1 && Dump(images.document) == "H1 T\nP ab\n", "images");
    std::string deep = "<body>";
    for (int i = 0; i < 8; ++i) deep += "<section><title><p>" + std::to_string(i) + "</p></title>";
    deep += "<p>x</p>";
    for (int i = 0; i < 8; ++i) deep += "</section>";
    const auto capped = Read(Book(deep + "</body>"));
    Check(capped.report.headingLevelsCapped == 3 && Dump(capped.document) == "H1 T\nH2 0\nH3 1\nH4 2\nH5 3\nH6 4\nH6 5\nH6 6\nH6 7\nP x\n", "deep sections");
}
void Notes() {
    const auto source = Book("<body name=\"main\"><section><p>x<a l:href=\"#1\" type=\"note\">1</a></p></section></body>"
        "<body name=\"notes\"><title><p>Примечания</p></title><section id=\"1\"><title><p>1</p></title><p>First.</p><p>More.</p></section>"
        "<section id=\"2\"><title><p>2</p></title><cite><p>Cited.</p></cite></section><section id=\"3\"><title><p>3</p></title></section></body>",
        "<book-title>T</book-title><annotation><p>About.</p></annotation>");
    Expect(source, "H1 T\nP x1\n", "notes left out");
    const auto without = Read(source);
    Check(without.report.notesDropped == 3 && without.report.annotationsDropped == 1 && without.report.noteReferences == 1
        && without.report.internalLinksDropped == 1, "dropped notes not counted");
    fb2::DecodeOptions options;
    options.includeNotes = options.includeAnnotation = true;
    Expect(source, "H1 T\nQ About.\nP x1\nH2 Notes\nP *Примечания*\nP *1* First.\nP More.\nQ *2* Cited.\nP *3*\n", "notes", options);
    Check(Read(source, options).report.notesIncluded == 3, "included notes not counted");
}
// Content that leaves the document has to appear in the report, and white space must not vanish with it.
void Losses() {
    Expect(Section("<p> <code>foo</code>\n <code>bar</code> <code>x</code><code>y</code> </p>"), "H1 T\nC foo bar xy\n", "space between code elements");
    const auto links = Read(Section("<p>a<a l:href=\"http://e.org/\"><image l:href=\"#i\"/></a>b<a l:href=\"http://e.org/\">c<a l:href=\"http://f.org/\"> </a></a></p>"));
    Check(links.report.emptyLinksDropped == 2 && links.report.imagesDropped == 1, "links without text not counted");
    const auto names = Read(Book("<body><section><p>a</p></section></body>", "<author><first-name>A</first-name><first-name>B</first-name></author>"));
    Check(names.report.metadataDropped == 1 && Dump(names.document) == "P B\nP a\n", "repeated name part not counted");
    const auto bare = Book("<body><section><p>a</p></section></body><body name=\"notes\"><p>n</p><p>m</p></body>");
    fb2::DecodeOptions options;
    Check(Read(bare).report.notesDropped == 1 && Read(bare).report.notesIncluded == 0, "dropped notes outside sections not counted");
    options.includeNotes = true;
    Check(Read(bare, options).report.notesIncluded == 1 && Read(bare, options).report.notesDropped == 0, "included notes outside sections not counted");
    // Structure without any text is not a book.
    for (const char* empty : {"<p><code></code></p>", "<p><code> </code></p>", "<table><tr><td/><td> </td></tr></table>"})
        Rejects(Book("<body><section>" + std::string(empty) + "</section></body>", ""), E::no_text, empty);
}
void Tolerance() {
    // Prefixed names, no namespace, blank lines before the declaration, HTML names, comments, CDATA, processing instructions.
    Expect("\n<?xml version='1.0' encoding='utf-8' standalone='yes' ?><!-- c --><fb:FictionBook xmlns:fb='x'><fb:body><fb:section><fb:p>a&nbsp;&mdash;&#x41;&#66;<![CDATA[<&]]><!--x--><?pi y?>&amp;</fb:p></fb:section></fb:body></fb:FictionBook>\n",
        "P a\u00a0\u2014AB<&&\n", "tolerant reading");
    const auto odd = Read(Section("loose <strong>text</strong><p>a<p>b</p>c</p><div>d <font>e</font></div><p>f<br/>g</p><p/><p>h</p><td>i</td><author>j</author>"));
    Check(Dump(odd.document) == "H1 T\nP loose *text*\nP a\nP b\nP c\nP d e\nP f g\nP h\nP i\nP j\n", "malformed structure:\n" + Dump(odd.document));
    Check(odd.report.strayText == 4 + 1 && odd.report.unknownElements == 3 && odd.report.misplacedElements == 2
        && odd.report.emptyParagraphsDropped == 1, "malformed structure not counted " + std::to_string(odd.report.strayText));
    const auto root = Read(Book("<output>x</output><stylesheet type=\"t\">s</stylesheet>y<body><section><p>a</p></section></body><binary id=\"a\">AA</binary>"));
    Check(root.report.skippedElements == 1 && root.report.stylesheetsDropped == 1 && root.report.strayTextDropped == 1 && root.report.binariesDropped == 1, "root content not counted");
    Expect(Section("<table><tr><td>a<table><tr><td>b</td></tr></table></td><td><section><title><p>c</p></title><cite><p>d</p></cite></section></td></tr></table>"),
        "H1 T\nT [a|b;c|d]\n", "nested table");
}
void Encodings() {
    const auto book = [](std::string_view encoding, std::string_view text) {
        return "<?xml version=\"1.0\" encoding=\"" + std::string(encoding) + "\"?><FictionBook><body><section><p>" + std::string(text) + "</p></section></body></FictionBook>";
    };
    Expect(book("windows-1251", "\xcf\xf0\xe8\xe2\xe5\xf2 \x97 \xb9\xa8"), "P Привет — №Ё\n", "windows-1251");
    Expect(book("WINDOWS-1251", "\xcf\xf0\xe8\xe2\xe5\xf2"), "P Привет\n", "upper-case encoding name");
    Expect(book("KOI8-R", "\xf0\xd2\xc9\xd7\xc5\xd4 \xb3"), "P Привет Ё\n", "koi8-r");
    Expect(book("koi8-u", "\xa4\xb4\xa7\xb7"), "P єЄїЇ\n", "koi8-u");
    Expect(book("windows-1252", "caf\xe9 \x80 \x93q\x94"), "P café € “q”\n", "windows-1252");
    Expect(book("iso-8859-1", "caf\xe9"), "P café\n", "iso-8859-1");
    Expect(book("windows-1250", "\xb9\xea\x9c"), "P ąęś\n", "windows-1250");
    Expect(book("iso-8859-5", "\xbf\xe0"), "P Пр\n", "iso-8859-5");
    Expect(book("cp866", "\x8f\xe0\xa8"), "P При\n", "ibm866");
    // Declared as windows-1251 but saved as UTF-8.
    const auto relabelled = Read(book("windows-1251", "Привет, мир"));
    Check(Dump(relabelled.document) == "P Привет, мир\n" && relabelled.report.encodingDeclarationIgnored && relabelled.report.encoding == "utf-8", "relabelled UTF-8");
    Check(Dump(Read(book("windows-1251", "\xd0\xb0")).document) == "P Р°\n", "short windows-1251 text taken for UTF-8");
    Rejects(book("windows-1251", "\x98\xcf"), E::invalid_encoding, "unassigned byte");
    Rejects(book("windows-1252", "\x81"), E::invalid_encoding, "unassigned byte");
    Rejects(book("shift_jis", "a"), E::unsupported_encoding, "shift_jis");
    Rejects(book("utf-8", "\xcf\xf0"), E::invalid_encoding, "invalid UTF-8");
    Rejects(book("utf-8", "\xed\xa0\x80"), E::invalid_encoding, "encoded surrogate");
    Rejects(book("utf-8", "\xc0\xaf"), E::invalid_encoding, "overlong UTF-8");
    Rejects(book("utf-8", "a\x01"), E::invalid_character, "control character");
    Rejects(book("utf-8", "&#1;"), E::invalid_character, "control character reference");
    Expect("\xef\xbb\xbf" + book("windows-1251", "é"), "P é\n", "byte order mark beats the declaration");
    // UTF-16, both orders, with and without a mark.
    const auto wide = [](std::u16string_view text, bool big, bool mark) {
        std::string out;
        const auto put = [&](char16_t c) {
            const char high = static_cast<char>(c >> 8), low = static_cast<char>(c & 255);
            out += big ? high : low;
            out += big ? low : high;
        };
        if (mark) put(0xfeff);
        for (const auto c : text) put(c);
        return out;
    };
    const std::u16string text = u"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n<FictionBook><body><section><p>Привет \U0001f600</p></section></body></FictionBook>";
    for (const bool big : {false, true})
        for (const bool mark : {false, true}) {
            const auto source = wide(text, big, mark);
            Expect(source, "P Привет 😀\n", "utf-16");
            Check(fb2::Sniff(Raw(source)), "utf-16 not recognised");
            Rejects(source.substr(0, source.size() - 1), E::invalid_encoding, "odd utf-16 length");
        }
    std::u16string lone = text;
    lone.insert(lone.find(u"Привет"), 1, char16_t(0xd83d));
    Rejects(wide(lone, false, true), E::invalid_encoding, "lone surrogate");
    Rejects(std::string("\xff\xfe\0\0<\0\0\0", 8), E::unsupported_encoding, "utf-32");
}
void Rejections() {
    Rejects("", E::malformed_xml, "empty");
    Rejects("plain text", E::malformed_xml, "text");
    Rejects("<html/>", E::not_fictionbook, "html");
    Rejects("<FictionBook/>", E::missing_body, "no body");
    Rejects("<FictionBook><body><section><image/></section></body></FictionBook>", E::no_text, "no text");
    Rejects("<!DOCTYPE FictionBook [<!ENTITY a \"b\">]><FictionBook/>", E::doctype_rejected, "doctype");
    Rejects(Section("<p>&bomb;</p>"), E::unknown_entity, "entity");
    for (const char* bad : {"<p>a</q>", "<p>a & b</p>", "<p a=1>x</p>", "<p a=\"1\" a=\"2\">x</p>", "<p a=\"<\">x</p>", "<p>]]></p>", "<p a=\"1\"b=\"2\">x</p>",
             "<p>&#xZZ;</p>", "<p>&#;</p>", "<!-- a -- b -->", "<p:>x</p:>", "<1>x</1>", "<?xml version=\"1.0\"?>", "<p>a</ p>", "< p>a</p>", "<!ELEMENT a>"})
        Rejects(Section(bad), E::malformed_xml, bad);
    Rejects(Section("<p>&#x110000;</p>"), E::invalid_character, "character out of range");
    Rejects(Section("<p>a</p>") + "x", E::malformed_xml, "text after the root");
    Rejects(Section("<p>a</p>") + "<b/>", E::malformed_xml, "second root");
}
void Boundaries() {
    const auto source = Section("<p>one</p><p>two</p>");
    fb2::Limits limits;
    limits.maximumSourceBytes = source.size();
    Check(bool(Read(source, {}, limits)), "source at the limit rejected");
    --limits.maximumSourceBytes;
    Rejects(source, E::source_limit, "source limit", limits);
    limits = {};
    limits.maximumBlocks = 3;
    Check(bool(Read(source, {}, limits)), "blocks at the limit rejected");
    limits.maximumBlocks = 2;
    Rejects(source, E::block_limit, "block limit", limits);
    limits.maximumBlocks = 1;
    Rejects(source, E::block_limit, "block limit", limits);
    limits = {};
    limits.maximumDepth = 4;
    Check(bool(Read(source, {}, limits)), "depth at the limit rejected");
    limits.maximumDepth = 3;
    Rejects(source, E::depth_limit, "depth limit", limits);
    limits = {};
    limits.maximumAttributes = 2;
    Check(bool(Read(source, {}, limits)), "attributes at the limit rejected");
    limits.maximumAttributes = 1;
    Rejects(source, E::attribute_limit, "attribute limit", limits);
    // The smallest admitted model budget admits, one byte less does not.
    std::uint64_t low = 0, high = 1 << 20;
    while (low + 1 < high) {
        limits = {};
        limits.maximumModelBytes = (low + high) / 2;
        (Read(source, {}, limits) ? high : low) = limits.maximumModelBytes;
    }
    limits.maximumModelBytes = low;
    Rejects(source, E::model_limit, "model limit", limits);
    limits = {};
    const auto table = Section("<table><tr><td>a</td><td>b</td></tr><tr><td>c</td></tr></table>");
    limits.maximumTableCells = 4;
    Check(bool(Read(table, {}, limits)), "cells at the limit rejected");
    limits.maximumTableCells = 3;
    Rejects(table, E::table_limit, "cell limit", limits);
    limits = {};
    Check(bool(Read(Section("<table><tr><td colspan=\"1024\">a</td></tr></table>"))), "widest table rejected");
    Rejects(Section("<table><tr><td colspan=\"1023\">a</td><td colspan=\"2\">a</td></tr></table>"), E::table_limit, "column limit");
    // A small file that asks for a huge grid.
    std::string grid = "<table><tr><td colspan=\"99999999999\" rowspan=\"99999999999\">a</td></tr>";
    for (int i = 0; i < 1000; ++i) grid += "<tr/>";
    Rejects(Section(grid + "</table>"), E::table_limit, "span bomb");
    // Nesting far beyond the depth limit, and many elements inside one paragraph with a long link.
    std::string nested;
    for (int i = 0; i < 100000; ++i) nested += "<section>";
    Rejects(Book("<body>" + nested), E::depth_limit, "nesting bomb");
    std::string links = "<p><a l:href=\"http://" + std::string(4000, 'a') + "\">";
    for (int i = 0; i < 60000; ++i) links += "x<strong>y</strong>";
    limits.maximumModelBytes = 64 * 1024 * 1024;
    Rejects(Section(links + "</a></p>"), E::model_limit, "link copies", limits);
    const auto longLink = Read(Section("<p><a l:href=\"http://" + std::string(5000, 'a') + "\">x</a></p>"));
    Check(longLink.report.oversizedLinksDropped == 1 && Dump(longLink.document) == "H1 T\nP x\n", "oversized link");
}

document::Block Make(K kind, std::string text, std::uint8_t level = 0) {
    document::Block block;
    block.kind = kind;
    block.level = level;
    if (!text.empty()) {
        block.runs.emplace_back();
        block.runs.back().text = std::move(text);
    }
    return block;
}
void Writing() {
    document::Document model;
    auto& blocks = model.blocks;
    blocks.push_back(Make(K::heading, "Book & <title>", 1));
    blocks.push_back(Make(K::paragraph, "intro"));
    blocks.push_back(Make(K::heading, "One", 2));
    blocks.push_back(Make(K::paragraph, "text"));
    blocks.back().runs.push_back({" link", "https://e.org/?a&b", true, true});
    blocks.back().runs.push_back({" js", "javascript:x", false, false});
    blocks.push_back(Make(K::paragraph, "line 1\nline 2\n\nline 3"));
    blocks.push_back(Make(K::heading, "Deep", 4));
    blocks.push_back(Make(K::list_item, "a"));
    blocks.push_back(Make(K::list_item, "b", 1));
    blocks.back().ordered = true;
    blocks.push_back(Make(K::list_item, "c", 1));
    blocks.back().ordered = true;
    blocks.push_back(Make(K::block_quote, "q1"));
    blocks.push_back(Make(K::block_quote, "q2\nq3"));
    blocks.push_back(Make(K::thematic_break, ""));
    blocks.push_back(Make(K::code_block, "if (a) {\n\n  b;\n}\n"));
    blocks.push_back(Make(K::paragraph, " \n"));
    blocks.push_back(Make(K::table, ""));
    blocks.back().rows = {{{{"a", "", false, false}}, {{"b\nc", "", true, false}}}, {{}, {{"d", "", false, false}}}};
    blocks.push_back(Make(K::heading, "Last\nTitle", 2));
    const auto encoded = fb2::Encode(model);
    Check(bool(encoded), "encoding failed");
    const auto text = Text(encoded.bytes);
    Expect(text, "H1 Book & <title>\nP intro\nH2 One\nP text*/ link/*{https://e.org/?a&b} js\nP line 1|line 2\nP line 3\nH3 Deep\n"
                 "P • a\nP \u00a0\u00a0\u00a0\u00a01. b\nP \u00a0\u00a0\u00a0\u00a02. c\nQ q1\nQ q2|q3\n-\nC if (a) {||  b;|}\nT [a;*b* *c*] [;d]\nH2 Last|Title\n", "written book");
    auto labelled = model;
    for (auto& block : labelled.blocks)
        if (block.kind == K::code_block) block.language = "c";
    Check(fb2::Encode(labelled).report.codeLanguagesDropped == 1 && encoded.report.codeLanguagesDropped == 0, "code language not counted");
    const auto& r = encoded.report;
    Check(r.listItemsAsParagraphs == 3 && r.linksDropped == 1 && r.emptyBlocksDropped == 1 && r.headingLevelsChanged == 1
        && r.cellLineBreaksDropped == 1 && r.codeLines == 4 && r.sections == 5 && !r.titleMissing, "encode report");
    Check(fb2::Encode(model).bytes == encoded.bytes, "encoding is not deterministic");
    Check(Text(fb2::Encode(Read(text).document).bytes).find("<id>") != std::string::npos, "re-encoding failed");
    fb2::EncodeOptions options;
    options.title = "A \"new\" title";
    options.author = "Ann <A>";
    options.language = "pt-BR";
    const auto named = Text(fb2::Encode(model, options).bytes);
    Check(named.find("<lang>pt-BR</lang>") != std::string::npos && named.find("<nickname>Ann &lt;A&gt;</nickname>") != std::string::npos
        && named.find("<book-title>A &quot;new&quot; title</book-title>") != std::string::npos, "options ignored");
    options.language = "p<";
    Check(fb2::Encode(model, options).error == E::invalid_option, "bad language accepted");
    fb2::Limits limits;
    limits.maximumOutputBytes = encoded.bytes.size();
    Check(bool(fb2::Encode(model, {}, limits)), "output at the limit rejected");
    --limits.maximumOutputBytes;
    Check(fb2::Encode(model, {}, limits).error == E::output_limit, "output limit ignored");
    Check(fb2::Encode({}).error == E::no_text, "empty document accepted");
    document::Document one;
    one.blocks.push_back(Make(K::paragraph, "a\x01\xff"));
    Check(fb2::Encode(one).error == E::invalid_model, "invalid UTF-8 written");
    one.blocks[0].runs[0].text = "a\x01\r";
    const auto cleaned = fb2::Encode(one);
    Check(bool(cleaned) && cleaned.report.controlCharactersDropped == 2 && cleaned.report.titleMissing && Dump(Read(Text(cleaned.bytes)).document) == "P a\n", "control characters");
    one.blocks[0] = Make(K::heading, "Only", 1);
    Expect(Text(fb2::Encode(one).bytes), "H1 Only\n", "title only");
    // The model may come from any decoder: odd levels and empty tables must not break the output.
    one.blocks = {Make(K::heading, "x", 0), Make(K::heading, "y", 200), Make(K::table, ""), Make(K::list_item, "", 255), Make(K::heading, "", 2)};
    Expect(Text(fb2::Encode(one).bytes), "H1 x\nH2 y\nP " + [] { std::string s; for (int i = 0; i < 128; ++i) s += "\u00a0"; return s; }() + "•\n", "odd model");
}
std::string SampleText() {
    registry::Registry formats;
    arken_fmt_fb2_register(formats);
    return Text(formats.samples().front().bytes);
}
void Sweeps() {
    const auto sample = SampleText();
    const auto end = sample.rfind('>') + 1;
    fb2::DecodeOptions options;
    options.includeNotes = options.includeAnnotation = true;
    for (std::size_t cut = 0; cut < end; ++cut) {
        const auto partial = Read(std::string_view(sample).substr(0, cut), options);
        Check(!partial && partial.document.blocks.empty(), "truncated book accepted at " + std::to_string(cut));
        if (cut > 60) Check(partial.error == E::truncated || partial.error == E::malformed_xml, "truncation reported as " + std::string(fb2::ErrorCode(partial.error)));
    }
    static constexpr std::string_view pieces[] = {"<", ">", "&", "\"", "/", "</p>", "<p>", "<table>", "<tr>", "<td rowspan='9' colspan='9'>", "</td>", "</tr>", "</table>",
        "<title>", "</title>", "<section>", "</section>", "<stanza>", "</stanza>", "<code>", "</code>", "<empty-line/>", "&#0;", "]]>", "<![CDATA[", "<body>", "</body>", "\xff", "<poem/>",
        "<title><p>t</p></title>", "<cite><p>c</p></cite>", "<table><tr><td>x</td></tr></table>", "<td>y</td>", "<tr><td>z</td></tr>", "<body><p>b</p></body>", "<binary>AA</binary>"};
    std::uint32_t seed = 20260731;
    const auto next = [&](std::size_t bound) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return static_cast<std::size_t>(seed) % bound;
    };
    unsigned accepted = 0;
    for (int round = 0; round < 60000; ++round) {
        auto mutated = sample;
        const auto edits = 1 + next(4);
        for (std::size_t i = 0; i < edits; ++i) {
            const auto at = next(mutated.size());
            switch (next(4)) {
                case 0: mutated[at] = static_cast<char>(next(256)); break;
                case 1: mutated.erase(at, 1 + next(20)); break;
                case 2: { // insert a whole piece between two tags, so that many results stay well-formed
                    const auto tag = mutated.find('>', at);
                    mutated.insert(tag == std::string::npos ? at : tag + 1, pieces[next(std::size(pieces))]);
                    break;
                }
                default: mutated.insert(at, pieces[next(std::size(pieces))]); break;
            }
        }
        const auto decoded = Read(mutated, options);
        if (!decoded) {
            Check(decoded.document.blocks.empty() && fb2::ErrorCode(decoded.error) != "unknown", "failure with content");
            continue;
        }
        ++accepted;
        Check(!decoded.document.blocks.empty(), "empty success");
        const auto encoded = fb2::Encode(decoded.document);
        Check(bool(encoded) && bool(fb2::Decode(encoded.bytes)), "a mutated book does not re-encode");
    }
    Check(accepted > 2000, "too few mutations stay readable: " + std::to_string(accepted));
}
void Registry() {
    registry::Registry formats;
    arken_fmt_fb2_register(formats);
    const auto* format = formats.format("fb2");
    Check(format && formats.formatForFileName("Book.FB2") == format && format->mediaType == "application/x-fictionbook+xml" && format->family == "ebook", "format lookup failed");
    for (const auto& sample : formats.samples()) {
        Check(format->sniff(sample.bytes), "sniff rejected its own sample");
        for (const bool notes : {false, true}) {
            registry::Options options;
            options.set("include_notes", notes ? "true" : "false");
            options.set("include_annotation", "true");
            options.set("language", "en");
            const auto converted = formats.convert(sample.format, "fb2", sample.bytes, options);
            Check(bool(converted) && converted.lossy && converted.route == "decode:document:encode", "sample did not convert");
            Expect(Text(converted.bytes), std::string("H1 Small book\nP Ada Reader\nH2 One\nQ Quoted.\nP Plain, *strong* and /emphasis/, a link{https://example.com/} and a note[1].\n-\nP First line|Second line\nH3 Two\nT [a;b] [1;2]\n")
                + (notes ? "H2 Notes\nP *1* A footnote.\n" : ""), "registry sample");
            Check(formats.convert(sample.format, "fb2", sample.bytes, options).bytes == converted.bytes, "conversion is not deterministic");
        }
        const auto code = [&](const char* name, const char* value, registry::Limits limits = {}) {
            registry::Options options;
            if (*name) options.set(name, value);
            const auto converted = formats.convert(sample.format, "fb2", sample.bytes, options, limits);
            return converted.failure ? converted.failure->code : std::string();
        };
        Check(code("quality", "5") == "invalid_options" && code("include_notes", "yes") == "invalid_options" && code("include_annotation", "1") == "invalid_options"
            && code("language", "") == "invalid_options", "bad option accepted");
        Check(code("title", "").empty() && code("author", "A").empty(), "option rejected");
        registry::Limits limits;
        limits.maximumSourceBytes = 8;
        Check(code("", "", limits) == "source_limit", "source limit ignored");
        limits = {};
        limits.maximumItems = 3;
        Check(code("", "", limits) == "block_limit", "item limit ignored");
        limits = {};
        limits.maximumOutputBytes = 100;
        Check(code("", "", limits) == "output_limit", "output limit ignored");
        limits = {};
        limits.maximumModelBytes = 100;
        Check(code("", "", limits) == "model_limit", "model limit ignored");
    }
    Check(!format->sniff(Raw("<html>FictionBook</html>")) && !format->sniff(Raw("<FictionBooks>")) && !format->sniff(Raw("")) && !format->sniff(Raw("FictionBook")), "sniff accepts other files");
    Check(format->sniff(Raw("\xef\xbb\xbf\n<!-- x --><f:FictionBook xmlns:f='y'>")), "sniff rejects a prefixed root");
}

// ---- Oracle support: fb2_tests --extract <output directory> <files...> writes what tests/oracle.py compares ----
std::string Json(std::string_view text) {
    std::string out = "\"";
    for (const auto c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<unsigned char>(c) < 0x20) {
            char escaped[8];
            std::snprintf(escaped, sizeof escaped, "\\u%04x", static_cast<unsigned>(c));
            out += escaped;
        } else {
            out += c;
        }
    }
    return out + "\"";
}
std::string Json(const document::Document& model) {
    std::string out = "[";
    const auto runs = [&](const std::vector<document::Run>& list) {
        out += "[";
        for (std::size_t i = 0; i < list.size(); ++i)
            out += (i ? ",[" : "[") + Json(list[i].text) + "," + Json(list[i].link) + (list[i].bold ? ",1" : ",0") + (list[i].italic ? ",1]" : ",0]");
        out += "]";
    };
    for (std::size_t i = 0; i < model.blocks.size(); ++i) {
        const auto& block = model.blocks[i];
        out += (i ? ",[" : "[") + std::to_string(static_cast<int>(block.kind)) + "," + std::to_string(block.level) + ",";
        runs(block.runs);
        out += ",[";
        for (std::size_t r = 0; r < block.rows.size(); ++r) {
            out += r ? ",[" : "[";
            for (std::size_t c = 0; c < block.rows[r].size(); ++c) {
                if (c) out += ",";
                runs(block.rows[r][c]);
            }
            out += "]";
        }
        out += "]]\n";
    }
    return out + "]";
}
int Extract(int count, char** arguments) {
    const std::string directory = arguments[0];
    for (int i = 1; i < count; ++i) {
        std::ifstream input(arguments[i], std::ios::binary);
        const std::string source((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        fb2::DecodeOptions options;
        options.includeNotes = true;
        const auto decoded = Read(source, options);
        const auto& r = decoded.report;
        std::printf("%s\t%s\t%s\t%d\n", arguments[i], std::string(fb2::ErrorCode(decoded.error)).c_str(), r.encoding.c_str(), r.encodingDeclarationIgnored);
        if (!decoded) continue;
        std::string name = arguments[i];
        name = directory + "/" + name.substr(name.rfind('/') + 1);
        std::ofstream(name + ".json", std::ios::binary) << "{\"blocks\":" << Json(decoded.document) << ",\"images\":" << r.imagesDropped << ",\"binaries\":" << r.binariesDropped
            << ",\"sections\":" << r.sections << ",\"merged\":" << r.duplicateTitlesMerged << ",\"unknown\":" << r.unknownElements << ",\"misplaced\":" << r.misplacedElements
            << ",\"stray\":" << r.strayText << ",\"stray_dropped\":" << r.strayTextDropped << ",\"skipped\":" << r.skippedElements << ",\"entities\":" << r.namedEntities << "}";
        const auto encoded = fb2::Encode(decoded.document);
        if (!encoded) {
            std::printf("%s\tencode:%s\n", arguments[i], std::string(fb2::ErrorCode(encoded.error)).c_str());
            continue;
        }
        const auto text = Text(encoded.bytes);
        std::ofstream(name + ".out.fb2", std::ios::binary) << text;
        const auto again = Read(text);
        std::ofstream(name + ".again.json", std::ios::binary) << "{\"blocks\":" << Json(again.document) << "}";
    }
    return 0;
}
}
int main(int argc, char** argv) {
    if (argc > 3 && !std::strcmp(argv[1], "--extract")) return Extract(argc - 2, argv + 2);
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(fb2::revision).c_str());
            return 0;
        }
    try {
        Structure();
        Notes();
        Losses();
        Tolerance();
        Encodings();
        Rejections();
        Boundaries();
        Writing();
        Sweeps();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("FB2 format checks passed: %u\n", checks);
    return 0;
}
