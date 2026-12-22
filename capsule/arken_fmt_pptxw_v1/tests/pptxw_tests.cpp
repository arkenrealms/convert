#include "arken_document_extraction_v1/kit.hpp"
#include "arken_document_extraction_v1/text_documents.hpp"
#include "arken_fmt_pptxw_v1/pptxw.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <set>
#include <stdexcept>

namespace {
namespace pptxw = arken::fmt::pptxw;
namespace document = arken::document::v1;
namespace kit = document::kit;
namespace registry = arken::file_conversion::v1::registry;
using document::Block;
using document::BlockKind;
using document::Document;
using document::Run;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}

// ---- Model construction ----
Run R(std::string text, bool bold = false, bool italic = false, std::string link = {}) { return Run{std::move(text), std::move(link), bold, italic}; }
Block B(BlockKind kind, std::vector<Run> runs, std::uint8_t level = 0, bool ordered = false) {
    Block block;
    block.kind = kind;
    block.level = level;
    block.ordered = ordered;
    block.runs = std::move(runs);
    return block;
}
Block H(std::uint8_t level, std::string text) { return B(BlockKind::heading, {R(std::move(text))}, level); }
Block P(std::string text) { return B(BlockKind::paragraph, {R(std::move(text))}); }
Block L(std::uint8_t level, bool ordered, std::string text) { return B(BlockKind::list_item, {R(std::move(text))}, level, ordered); }
Block Rule() { return B(BlockKind::thematic_break, {}); }
Block Code(std::string text, std::string language = {}) {
    auto block = B(BlockKind::code_block, {R(std::move(text))});
    block.language = std::move(language);
    return block;
}
Block T(const std::vector<std::vector<std::string>>& cells) {
    Block block;
    block.kind = BlockKind::table;
    for (const auto& row : cells) {
        document::Row out;
        for (const auto& cell : row) out.push_back(cell.empty() ? document::Cell{} : document::Cell{R(cell)});
        block.rows.push_back(std::move(out));
    }
    return block;
}
std::string Words(std::size_t count, const std::string& stem = "word") {
    std::string out;
    for (std::size_t i = 0; i < count; ++i) out += (i ? " " : "") + stem + std::to_string(i);
    return out;
}
Document Rich() {
    Document d;
    d.blocks = {H(1, "Quarterly report"), P("Prepared for the board"), H(2, "Overview"),
        B(BlockKind::paragraph, {R("Plain, "), R("bold", true), R(" and "), R("italic", false, true), R(" and "), R("both", true, true), R(".")}),
        L(0, false, "First"), L(1, false, "Nested"), L(2, false, "Deeper"), L(0, false, "Second"),
        L(0, true, "One"), L(1, true, "Sub one"), L(1, true, "Sub two"), L(0, true, "Two"),
        H(3, "Detail"), B(BlockKind::block_quote, {R("Quoted text")}),
        H(2, "Code & <markup>"), Code("int main() {\n    return 0; // \"a\" < b && c\n\n\tx();\n}", "cpp"),
        B(BlockKind::paragraph, {R("See "), R("the site", false, false, "https://example.com/a b?q=1&r=2#top"), R(" or "), R("mail", true, false, "mailto:a@example.com"), R(" not "), R("this", false, false, "javascript:alert(1)")}),
        H(2, "Numbers"), P("Before the table"), T({{"Name", "Value", "Note"}, {"Alpha", "1", ""}, {"Beta\nline two", "2"}}), P("After the table"), L(0, false, "Bullet after"),
        Rule(), P("On a new slide"), H(2, "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d"), P("\xe4\xbd\xa0\xe5\xa5\xbd \xf0\x9f\x98\x80 caf\xc3\xa9")};
    return d;
}
Document Long() {
    Document d;
    d.blocks = {H(2, "Long text"), P(Words(900)), H(2, "Long list")};
    for (int i = 0; i < 70; ++i) d.blocks.push_back(L(i % 10 == 3 ? 1 : 0, true, "Item " + std::to_string(i)));
    d.blocks.push_back(H(2, "Long code"));
    std::string code;
    for (int i = 0; i < 90; ++i) code += (i ? "\n" : "") + std::string(static_cast<std::size_t>(i % 5) * 2, ' ') + "line " + std::to_string(i);
    d.blocks.push_back(Code(code));
    d.blocks.push_back(H(2, "Long table"));
    std::vector<std::vector<std::string>> rows{{"Key", "Text"}};
    for (int i = 0; i < 60; ++i) rows.push_back({"k" + std::to_string(i), i == 30 ? Words(1200, "cell") : "value " + std::to_string(i)});
    d.blocks.push_back(T(rows));
    std::vector<std::vector<std::string>> wide(3);
    for (std::size_t r = 0; r < 3; ++r)
        for (int c = 0; c < 45; ++c) wide[r].push_back("r" + std::to_string(r) + "c" + std::to_string(c));
    d.blocks.push_back(T(wide));
    d.blocks.push_back(H(2, Words(80, "title")));
    d.blocks.push_back(P("End"));
    return d;
}

// ---- Package checks ----
using Text = std::string;
Text ReadPart(kit::ZipReader& zip, const Text& name) {
    const auto* member = zip.Find(name);
    Check(member != nullptr, "missing part " + name);
    auto text = zip.ReadText(*member);
    Check(bool(text), "unreadable part " + name);
    return std::move(text.text);
}
// Every part is well-formed, has a content type, is reachable, and every relationship and r:id resolves.
void CheckPackage(std::span<const std::byte> bytes) {
    kit::ZipReader zip;
    Check(zip.Open(bytes, kit::ZipLimitsFor(1ull << 30, 1ull << 30)) == document::Error::none, "the package is not a ZIP archive");
    std::set<Text> names, typed, reached;
    for (const auto& member : zip.Members()) names.insert(member.name);
    kit::XmlTree types;
    Check(types.Parse(ReadPart(zip, "[Content_Types].xml")) == document::Error::none, "content types are malformed");
    for (const auto& entry : types.Root().Children("Override")) typed.insert(Text(entry.Attribute("PartName").value_or("/")).substr(1));
    for (const auto& name : typed) Check(names.contains(name), "content type of an absent part " + name);
    const std::function<void(const Text&, const Text&)> visit = [&](const Text& directory, const Text& relationships) {
        kit::XmlTree tree;
        Check(tree.Parse(ReadPart(zip, relationships)) == document::Error::none, "malformed " + relationships);
        std::set<Text> ids;
        for (const auto& r : tree.Root().Children("Relationship")) {
            Check(ids.insert(Text(*r.Attribute("Id"))).second, "duplicate relationship id");
            if (r.Attribute("TargetMode") == "External") {
                const auto target = *r.Attribute("Target");
                Check(target.starts_with("http://") || target.starts_with("https://") || target.starts_with("mailto:"), "unexpected external target");
                continue;
            }
            Text path = directory + Text(*r.Attribute("Target"));
            for (auto up = path.find("/../"); up != Text::npos; up = path.find("/../")) path.erase(path.rfind('/', up - 1) + 1, up + 4 - (path.rfind('/', up - 1) + 1));
            Check(names.contains(path), "relationship to an absent part " + path);
            Check(typed.contains(path), "part without a content type " + path);
            if (!reached.insert(path).second) continue;
            const auto slash = path.rfind('/');
            const auto own = path.substr(0, slash + 1) + "_rels/" + path.substr(slash + 1) + ".rels";
            kit::XmlTree part;
            document::XmlLimits xmlLimits;
            Check(part.Parse(ReadPart(zip, path), xmlLimits) == document::Error::none, "malformed " + path);
            std::set<Text> used;
            const std::function<void(kit::XmlElement)> walk = [&](kit::XmlElement e) {
                for (std::size_t i = 0; i < e.AttributeCount(); ++i)
                    if (e.AttributeAt(i).ns.ends_with("officeDocument/2006/relationships")) used.insert(Text(e.AttributeAt(i).value));
                for (const auto& child : e.Children()) walk(child);
            };
            walk(part.Root());
            if (names.contains(own)) {
                kit::XmlTree rels;
                Check(rels.Parse(ReadPart(zip, own)) == document::Error::none, "malformed " + own);
                std::set<Text> present;
                for (const auto& entry : rels.Root().Children("Relationship")) present.insert(Text(*entry.Attribute("Id")));
                for (const auto& id : used) Check(present.contains(id), "dangling " + id + " in " + path);
                reached.insert(own);
                visit(path.substr(0, slash + 1), own);
            } else Check(used.empty(), "relationship ids without a relationships part in " + path);
        }
    };
    visit("", "_rels/.rels");
    for (const auto& name : names)
        Check(name == "[Content_Types].xml" || name == "_rels/.rels" || reached.contains(name), "unreachable part " + name);
}
pptxw::Result Encoded(const Document& d, const pptxw::Options& options = {}, const pptxw::Limits& limits = {}) {
    auto result = pptxw::Encode(d, options, limits);
    Check(bool(result), "encode failed: " + Text(pptxw::ErrorCode(result.error)));
    CheckPackage(result.bytes);
    return result;
}
Document Reread(const pptxw::Result& result) {
    document::TextDocumentOptions options;
    options.maximumItems = 10000;
    options.extract.maximumSourceBytes = 1ull << 30;
    options.extract.zip = kit::ZipLimitsFor(1ull << 30, 1ull << 30);
    auto read = document::ExtractTextDocument(document::TextDocumentFormat::pptx, result.bytes, options);
    Check(bool(read), "the built-in reader rejected the output: " + Text(document::ErrorCode(read.error)));
    Check(read.report.slides == result.report.slides, "slide count differs");
    return std::move(read.document);
}
Text Markdown(const pptxw::Result& result) {
    auto text = document::SerializeMarkdown(Reread(result));
    Check(bool(text), "markdown serialization failed");
    return std::move(text.text);
}
void Same(const Text& actual, const Text& expected, const Text& what) {
    Check(actual == expected, what + " differs.\n--- actual\n" + actual + "\n--- expected\n" + expected);
}
Text SlideXml(const pptxw::Result& result, std::size_t slide) {
    kit::ZipReader zip;
    Check(zip.Open(result.bytes, kit::ZipLimitsFor(1ull << 30, 1ull << 30)) == document::Error::none, "open failed");
    return ReadPart(zip, "ppt/slides/slide" + std::to_string(slide) + ".xml");
}

void Mapping() {
    const auto result = Encoded(Rich());
    Same(Markdown(result), "# Slide 1\n\n## Quarterly report\n\nPrepared for the board\n\n"
        "# Slide 2\n\n## Overview\n\nPlain, **bold** and *italic* and ***both***.\n\n- First\n  - Nested\n    - Deeper\n- Second\n1. One\n   1. Sub one\n   2. Sub two\n2. Two\n\n**Detail**\n\n*Quoted text*\n\n"
        "# Slide 3\n\n## Code \\& \\<markup\\>\n\nint main() {\\\nreturn 0; // \"a\" \\< b \\&\\& c\\\n\\\nx();\\\n}\n\n"
        "See [the site](https://example.com/a%20b?q=1&r=2#top) or [**mail**](mailto:a@example.com) not this\n\n"
        "# Slide 4\n\n## Numbers\n\nBefore the table\n\n| Name | Value | Note |\n| --- | --- | --- |\n| Alpha | 1 |  |\n| Beta line two | 2 |  |\n\nAfter the table\n\n- Bullet after\n\n"
        "# Slide 5\n\nOn a new slide\n\n"
        "# Slide 6\n\n## \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d\n\n\xe4\xbd\xa0\xe5\xa5\xbd \xf0\x9f\x98\x80 caf\xc3\xa9\n", "Re-read presentation");
    const auto& r = result.report;
    Check(r.slides == 6 && r.titleSlides == 1 && r.subtitles == 1 && r.headingsInBody == 1 && r.tables == 1 && r.tableCellsPadded == 1
        && r.hyperlinks == 2 && r.linksDropped == 1 && r.thematicBreaks == 1 && r.codeLanguagesDropped == 1 && r.untitledSlides == 1
        && r.continuationSlides == 0 && r.titlesRepeated == 0 && r.emptyBlocksSkipped == 0 && r.charactersReplaced == 0, "report");
    // Whitespace in code survives in the file itself.
    const auto code = SlideXml(result, 3);
    Check(code.find("<a:t>    return 0; // \"a\" &lt; b &amp;&amp; c</a:t>") != Text::npos && code.find("<a:t>\tx();</a:t>") != Text::npos
        && code.find("typeface=\"Courier New\"") != Text::npos, "code text");
    Check(SlideXml(result, 6).find("rtl=\"1\"") != Text::npos, "right-to-left title");
}
void Structure() {
    using Blocks = std::vector<Block>;
    const auto markdown = [](Blocks blocks, pptxw::Options options = {}) { return Markdown(Encoded(Document{std::move(blocks)}, options)); };
    // Title slide by option; the first level-1 heading is then an ordinary one.
    pptxw::Options titled;
    titled.title = "Deck <1>";
    Same(markdown({P("Intro"), H(1, "Part"), P("Text")}, titled), "# Slide 1\n\n## Deck \\<1\\>\n\nIntro\n\n# Slide 2\n\n## Part\n\nText\n", "option title");
    // Body text after the title slide repeats its title when it is not a lone subtitle.
    auto result = Encoded(Document{{H(1, "Top"), P("a"), P("b")}});
    Same(Markdown(result), "# Slide 1\n\n## Top\n\n# Slide 2\n\n## Top\n\na\n\nb\n", "body after title slide");
    Check(result.report.titlesRepeated == 1 && result.report.subtitles == 0, "repeated title report");
    Same(markdown({P("before"), H(1, "Top"), H(1, "Next"), L(0, false, "x")}), "# Slide 1\n\nbefore\n\n# Slide 2\n\n## Top\n\n# Slide 3\n\n## Next\n\n- x\n", "text before the title");
    // Split levels.
    const Blocks headings{H(1, "One"), H(2, "Two"), H(3, "Three"), P("x")};
    pptxw::Options split;
    split.splitLevel = 1;
    Same(markdown(headings, split), "# Slide 1\n\n## One\n\n# Slide 2\n\n## One\n\n**Two**\n\n**Three**\n\nx\n", "split level 1");
    split.splitLevel = 3;
    Same(markdown(headings, split), "# Slide 1\n\n## One\n\n# Slide 2\n\n## Two\n\n# Slide 3\n\n## Three\n\nx\n", "split level 3");
    // Thematic breaks never make empty slides.
    result = Encoded(Document{{Rule(), P("a"), Rule(), Rule(), P("b"), Rule()}});
    Same(Markdown(result), "# Slide 1\n\na\n\n# Slide 2\n\nb\n", "thematic breaks");
    Check(result.report.thematicBreaks == 4 && result.report.untitledSlides == 2, "thematic break report");
    // Empty input and blocks without text.
    result = Encoded(Document{});
    Check(result.report.slides == 1 && Markdown(result) == "# Slide 1\n", "empty document");
    result = Encoded(Document{{P(""), P(" \t\n"), H(2, ""), L(0, true, ""), Code("\n"), T({{"", ""}, {""}}), T({}), P("x")}});
    Check(result.report.emptyBlocksSkipped == 7 && result.report.slides == 1, "empty blocks");
    // Levels outside the model are clamped, all nine list levels are written.
    result = Encoded(Document{{H(0, "Zero"), L(8, false, "deep"), L(20, false, "deeper"), H(9, "Nine")}});
    Check(result.report.levelsClamped == 3 && result.report.headingsInBody == 1 && result.report.titleSlides == 1, "clamped levels");
    // Table first, then text: the text is in the placeholder; text around it: a text box keeps its bullets.
    result = Encoded(Document{{T({{"h"}, {"1"}}), L(0, false, "a"), T({{"h"}, {"2"}}), L(0, false, "b"), L(0, true, "c")}});
    Same(Markdown(result), "# Slide 1\n\n| h |\n| --- |\n| 1 |\n\n- a\n\n| h |\n| --- |\n| 2 |\n\n- b\n1. c\n", "text around tables");
    const auto xml = SlideXml(result, 1);
    Check(xml.find("txBox=\"1\"") != Text::npos && xml.find("<p:ph idx=\"1\"/>") != Text::npos, "text box and placeholder");
    // Slide proportions.
    pptxw::Options standard;
    standard.aspect = pptxw::Aspect::standard;
    for (const auto& options : {pptxw::Options{}, standard}) {
        const auto deck = Encoded(Rich(), options);
        kit::ZipReader zip;
        Check(zip.Open(deck.bytes) == document::Error::none, "open");
        const auto part = ReadPart(zip, "ppt/presentation.xml");
        Check(part.find(options.aspect == pptxw::Aspect::wide ? "<p:sldSz cx=\"12192000\" cy=\"6858000\"/>" : "<p:sldSz cx=\"9144000\" cy=\"6858000\" type=\"screen4x3\"/>") != Text::npos, "slide size");
    }
}
// Content of a document in order without white space: the text of the source must be in the
// output exactly once, apart from the repetitions the report counts.
Text Dense(const Text& text) {
    Text out;
    for (const char c : text)
        if (c != ' ' && c != '\n' && c != '\t' && c != '\r') out.push_back(c);
    return out;
}
Text BodyText(const Document& d) { // Without "Slide N" and slide titles.
    Text out;
    for (const auto& block : d.blocks) {
        if (block.kind == BlockKind::heading) continue;
        for (const auto& run : block.runs) out += Dense(run.text);
    }
    return out;
}
void Continuation() {
    const auto result = Encoded(Long());
    const auto read = Reread(result);
    const auto& r = result.report;
    Check(r.continuationSlides > 10 && r.paragraphsSplit >= 2 && r.tableRowsSplit >= 1 && r.tableHeadersRepeated >= 2 && r.titlesShortened == 1 && r.tablePartsAdded >= 4, "continuation report");
    // Text, code and list items arrive complete and in order.
    Text expected;
    for (const auto& block : Long().blocks)
        if (block.kind != BlockKind::heading)
            for (const auto& run : block.runs) expected += Dense(run.text);
    auto actual = BodyText(read);
    const auto shortened = Dense(Words(80, "title"));
    const auto at = actual.find(shortened);
    Check(at != Text::npos, "the full long heading is not in the body");
    actual.erase(at, shortened.size());
    Check(actual == expected, "continued text changed");
    // Continuation titles.
    std::size_t continued = 0;
    for (const auto& block : read.blocks)
        if (block.kind == BlockKind::heading && block.level == 2 && !block.runs.empty() && block.runs.back().text.ends_with(" (continued)")) ++continued;
    Check(continued == r.continuationSlides, "continuation titles");
    // Every table cell arrives; the split cell in order.
    Text cells, wanted;
    std::set<Text> keys;
    for (const auto& block : read.blocks)
        for (const auto& row : block.rows)
            for (std::size_t c = 0; c < row.size(); ++c) {
                Text cell;
                for (const auto& run : row[c]) cell += run.text;
                if (cell.starts_with("cell") || (cells.size() && cells.size() < Dense(Words(1200, "cell")).size() && c == 1 && cell != "Text" && !cell.starts_with("value"))) cells += Dense(cell);
                keys.insert(cell);
            }
    Check(cells == Dense(Words(1200, "cell")), "split cell changed");
    for (int i = 0; i < 60; ++i) Check(keys.contains("k" + std::to_string(i)), "missing table row");
    for (int row = 0; row < 3; ++row)
        for (int c = 0; c < 45; ++c) Check(keys.contains("r" + std::to_string(row) + "c" + std::to_string(c)), "missing wide table cell");
    // Numbering goes on where the previous slide stopped.
    Text all;
    for (std::size_t slide = 1; slide <= r.slides; ++slide) all += SlideXml(result, slide);
    Check(all.find("startAt=\"") != Text::npos, "continued numbering");
    // A heading is never the last text of a full slide.
    for (int fill = 1; fill < 24; ++fill) {
        Document d;
        d.blocks = {H(2, "S")};
        for (int i = 0; i < fill; ++i) d.blocks.push_back(P("p"));
        d.blocks.push_back(H(4, "Sub"));
        for (int i = 0; i < 20; ++i) d.blocks.push_back(P("q"));
        const auto back = Reread(Encoded(d));
        for (std::size_t i = 0; i + 1 < back.blocks.size(); ++i)
            if (back.blocks[i].kind == BlockKind::paragraph && back.blocks[i].runs.front().text == "Sub")
                Check(back.blocks[i + 1].kind == BlockKind::paragraph, "heading at the foot of a slide");
    }
    // Text without any break opportunity, and lines of zero-width characters, still split.
    Text zero;
    for (int i = 0; i < 200000; ++i) zero += "\xcc\x81";
    for (const auto& text : {Text(20000, 'x'), Text(20000, 'W') + Text(20000, ' ') + "y", zero}) {
        const auto deck = Encoded(Document{{P(text), T({{"h"}, {text}})}});
        Check(deck.report.continuationSlides >= 1 && deck.report.tableRowsSplit >= 1, "unbreakable text");
        Check(BodyText(Reread(deck)) == Dense(text), "unbreakable text changed");
    }
}
// A heading, or a table's header row, is never the last thing on a slide that has other content.
void Company() {
    for (int before = 0; before <= 14; ++before)
        for (int after = 0; after < 5; ++after) {
            Document d;
            d.blocks.push_back(H(2, "Section"));
            for (int i = 0; i < before; ++i) d.blocks.push_back(P("p" + std::to_string(i)));
            d.blocks.push_back(H(3, "Outer"));
            d.blocks.push_back(H(4, "Inner"));
            if (after < 3) d.blocks.push_back(P("tail " + Words(after == 0 ? 80 : after == 1 ? 170 : 900)));
            else d.blocks.push_back(T({{"Head", "Text"}, {"k", Words(after == 3 ? 100 : 1200)}, {"l", "m"}}));
            const auto read = Reread(Encoded(d));
            Text heads;
            for (std::size_t i = 0; i < read.blocks.size(); ++i) {
                const auto& block = read.blocks[i];
                const bool last = i + 1 == read.blocks.size() || read.blocks[i + 1].kind == BlockKind::heading;
                if (block.kind == BlockKind::table) Check(block.rows.size() > 1, "a header row on its own");
                if (block.kind != BlockKind::paragraph || block.runs.empty() || !block.runs.front().bold) continue;
                heads += block.runs.front().text;
                Check(!last, "a heading at the foot of a slide");
            }
            Same(heads, "OuterInner", "headings moved with their text");
        }
}
void Links() {
    const auto one = [](const Text& target) {
        const auto result = Encoded(Document{{B(BlockKind::paragraph, {R("t", false, false, target)})}});
        Check(result.report.hyperlinks + result.report.linksDropped == 1, "link report");
        const auto read = Reread(result);
        Check(read.blocks.back().runs.front().text == "t", "link text");
        return read.blocks.back().runs.front().link;
    };
    const std::pair<const char*, const char*> cases[] = {{"HTTP://Example.com", "http://Example.com"}, {"https://example.com/a%20b%zz", "https://example.com/a%20b%25zz"},
        {"https://[::1]:8080/x[1]", "https://[::1]:8080/x%5B1%5D"}, {"http://example.com/#a#b", "http://example.com/#a%23b"},
        {"https://example.com/\xc3\xa9\"<>", "https://example.com/%C3%A9%22%3C%3E"}, {" https://example.com?x=1&y=2 ", "https://example.com?x=1&y=2"},
        {"MAILTO:a@b.c?subject=x y", "mailto:a@b.c?subject=x%20y"}, {"https://b\xc3\xbc" "cher.example/", "https://b\xc3\xbc" "cher.example/"},
        {"http://", ""}, {"https:///path", ""}, {"http://a b/", ""}, {"http://user:pw@host/", ""}, {"http://host:99999/", ""}, {"http://a..b/", ""}, {"http://\xff/", ""},
        {"mailto:", ""}, {"ftp://example.com/", ""}, {"#anchor", ""}, {"chapter.html", ""}, {"file:///etc/passwd", ""}, {"javascript:alert(1)", ""}, {"data:text/html,x", ""}};
    for (const auto& [target, expected] : cases) Same(one(target), expected, Text("link ") + target);
    Check(one("https://e.com/" + Text(2048 - 14, 'a')).size() == 2048 && one("https://e.com/" + Text(2049 - 14, 'a')).empty(), "link length boundary");
    // A link without text shows its address.
    const auto result = Encoded(Document{{B(BlockKind::paragraph, {R("", false, false, "mailto:a@b.c")})}});
    Check(Reread(result).blocks.back().runs.front().text == "a@b.c", "link without text");
    const auto blank = Encoded(Document{{B(BlockKind::paragraph, {R(" ", false, false, "https://e.com/x")})}});
    const auto kept = Reread(blank);
    Check(!kept.blocks.empty() && blank.report.emptyBlocksSkipped == 0 && !kept.blocks.back().runs.empty() && kept.blocks.back().runs.front().link == "https://e.com/x", "link of a blank paragraph");
}
void Characters() {
    auto result = Encoded(Document{{H(1, "a\x01" "b\xff"), P(Text("nul\0end", 7) + "\xef\xbf\xbf"), P("cr\r\nlf\rx")}});
    Check(result.report.charactersReplaced == 6, "replaced characters " + std::to_string(result.report.charactersReplaced)); // Title slide, repeated title, body.
    Check(Reread(result).blocks.back().runs.front().text == "cr\nlf\nx", "carriage returns");
    // A table that is left out does not end the list around it.
    Check(Encoded(Document{{L(0, true, "a"), T({{"", ""}}), L(0, true, "b")}}).bytes == Encoded(Document{{L(0, true, "a"), L(0, true, "b")}}).bytes, "numbering around an empty table");
    // Numbering beyond what the format can state.
    Document d;
    for (int i = 0; i < 40000; ++i) d.blocks.push_back(L(0, true, "i"));
    result = Encoded(d);
    Check(result.report.numberingClamped > 0, "clamped numbering");
}
void Limits() {
    const auto error = [](const Document& d, const pptxw::Options& options, const pptxw::Limits& limits) {
        const auto result = pptxw::Encode(d, options, limits);
        Check(result || result.bytes.empty(), "failure with bytes");
        return result.error;
    };
    using E = pptxw::Error;
    const auto d = Rich();
    const auto good = pptxw::Encode(d);
    pptxw::Limits limits;
    limits.maximumOutputBytes = good.bytes.size();
    Check(error(d, {}, limits) == E::none, "output limit too tight");
    --limits.maximumOutputBytes;
    Check(error(d, {}, limits) == E::output_limit, "output limit ignored");
    limits = {};
    limits.maximumSlides = 6;
    Check(error(d, {}, limits) == E::none, "slide limit too tight");
    limits.maximumSlides = 5;
    Check(error(d, {}, limits) == E::slide_limit, "slide limit ignored");
    // Text that needs more lines than all slides hold fails.
    limits.maximumSlides = 50;
    for (const char filler : {'\n', '\t', '1'}) {
        const Text filled = "1" + Text(1u << 20, filler) + "1";
        Check(error(Document{{P(filled)}}, {}, limits) == E::slide_limit, "endless paragraph");
        Check(error(Document{{T({{"h"}, {filled}})}}, {}, limits) == E::slide_limit, "endless cell");
    }
    limits.maximumSlides = 0;
    Check(error(d, {}, limits) == E::invalid_options, "zero slide limit");
    limits = {};
    limits.maximumBlocks = d.blocks.size();
    Check(error(d, {}, limits) == E::none, "block limit too tight");
    --limits.maximumBlocks;
    Check(error(d, {}, limits) == E::block_limit, "block limit ignored");
    limits = {};
    limits.maximumTableCells = 9;
    Check(error(d, {}, limits) == E::none, "cell limit too tight");
    limits.maximumTableCells = 8;
    Check(error(d, {}, limits) == E::table_limit, "cell limit ignored");
    std::uint64_t bytes = 0;
    for (const auto& block : d.blocks) {
        for (const auto& run : block.runs) bytes += run.text.size() + run.link.size();
        for (const auto& row : block.rows)
            for (const auto& cell : row)
                for (const auto& run : cell) bytes += run.text.size();
    }
    limits = {};
    limits.maximumTextBytes = bytes;
    Check(error(d, {}, limits) == E::none, "text limit too tight");
    --limits.maximumTextBytes;
    Check(error(d, {}, limits) == E::text_limit, "text limit ignored");
    limits = {};
    limits.maximumRuns = 10;
    Check(error(d, {}, limits) == E::block_limit, "run limit ignored");
    limits = {};
    limits.maximumExpandedBytes = 1000;
    Check(error(d, {}, limits) == E::output_limit, "expanded limit ignored");
    // A ragged table whose padding alone would be enormous.
    Block ragged = T({std::vector<Text>(3000, "x")});
    ragged.rows.resize(3000);
    Check(error(Document{{ragged}}, {}, {}) == E::table_limit, "padding not bounded");
    // The default slide limit.
    Document many;
    for (int i = 0; i < 10000; ++i) many.blocks.push_back(H(2, "s"));
    Check(error(many, {}, {}) == E::none, "10000 slides");
    many.blocks.push_back(H(2, "s"));
    Check(error(many, {}, {}) == E::slide_limit, "10001 slides");
    pptxw::Options options;
    for (const std::uint32_t split : {0u, 7u}) {
        options.splitLevel = split;
        Check(error(d, options, {}) == E::invalid_options, "split level out of range");
    }
    for (const auto& title : {Text(301, 'x'), Text("a\nb"), Text("  ")}) {
        options = {};
        options.title = title;
        Check(error(d, options, {}) == E::invalid_options, "invalid title accepted");
    }
    options.title = Text(300, 'x');
    Check(error(d, options, {}) == E::none, "300 character title rejected");
    Document bad{{P("x")}};
    bad.blocks[0].kind = static_cast<BlockKind>(99);
    Check(error(bad, {}, {}) == E::invalid_document, "unknown block kind accepted");
}
// Seeded random documents: always a valid package that the built-in reader accepts, with the text intact.
void Random(unsigned rounds) {
    std::uint64_t state = 0x9e3779b97f4a7c15ull;
    const auto pick = [&](std::uint64_t bound) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state % bound;
    };
    const Text pieces[] = {"a", "word ", "Longer words here ", "\n", "\t", " ", "&<>\"'", "\xff", "\x01", "\xe4\xbd\xa0\xe5\xa5\xbd", "\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb", "\xd7\xa9\xd7\x9c",
        "e\xcc\x81", "\r\n", "\xe2\x82", Text(300, 'x'), "", "-", Text(50, ' '), "]]>"};
    const Text links[] = {"", "", "", "", "https://example.com/x y", "mailto:a@b", "ftp://x", "http://[", "https://\xf0\x9f\x98\x80.example/%"};
    const auto run = [&] {
        Text text;
        for (auto n = pick(12); n > 0; --n) text += pieces[pick(std::size(pieces))];
        return R(text, pick(3) == 0, pick(3) == 0, links[pick(std::size(links))]);
    };
    const auto runs = [&] {
        std::vector<Run> out;
        for (auto n = pick(5); n > 0; --n) out.push_back(run());
        return out;
    };
    for (unsigned round = 0; round < rounds; ++round) {
        Document d;
        for (auto n = pick(40); n > 0; --n) {
            Block block = B(static_cast<BlockKind>(pick(7)), runs(), static_cast<std::uint8_t>(pick(12)), pick(2) == 0);
            if (block.kind == BlockKind::table || block.kind == BlockKind::thematic_break) block.runs.clear(); // As the model defines.
            if (block.kind == BlockKind::table)
                for (auto r = pick(20); r > 0; --r) {
                    document::Row row;
                    for (auto c = pick(pick(8) ? 7 : 50); c > 0; --c) row.push_back(runs());
                    block.rows.push_back(std::move(row));
                }
            d.blocks.push_back(std::move(block));
        }
        pptxw::Options options;
        options.splitLevel = static_cast<std::uint32_t>(1 + pick(6));
        options.aspect = pick(2) ? pptxw::Aspect::wide : pptxw::Aspect::standard;
        if (pick(4) == 0) options.title = "T\xffitle";
        const auto result = Encoded(d, options);
        Check(result.bytes == pptxw::Encode(d, options).bytes, "not deterministic");
        // All non-blank body text, in order (invalid bytes become U+FFFD; compare ASCII letters only).
        const auto letters = [](const Document& source) {
            Text out;
            for (const auto& block : source.blocks)
                if (block.kind != BlockKind::heading)
                    for (const auto& r : block.runs)
                        for (const char c : r.text)
                            if (c >= 'a' && c <= 'z') out.push_back(c);
            return out;
        };
        Document expected = d;
        expected.blocks.erase(std::remove_if(expected.blocks.begin(), expected.blocks.end(), [&](const Block& b) { return b.kind == BlockKind::heading || b.kind == BlockKind::thematic_break; }), expected.blocks.end());
        bool comparable = true; // Body headings and links shown for want of text would need the mapping itself.
        for (const auto& block : d.blocks) {
            if (block.kind == BlockKind::heading && (block.level > options.splitLevel || block.level == 0)) comparable = false;
            std::size_t bytes = 0;
            for (const auto& r : block.runs) {
                bytes += r.text.size();
                comparable = comparable && !(r.text.empty() && !r.link.empty());
            }
            comparable = comparable && !(block.kind == BlockKind::heading && bytes > 280);
        }
        if (comparable) Same(letters(Reread(result)), letters(expected), "text of random document " + std::to_string(round));
        else (void)Reread(result);
    }
}
void Registry() {
    registry::Registry formats;
    const auto stub = [&](const char* id, const char* extension) {
        registry::FormatInfo info;
        info.id = id;
        info.name = id;
        info.family = "document";
        info.extensions = {extension};
        info.mediaType = Text("application/x-") + id;
        formats.addFormat(std::move(info));
    };
    stub("pptx", "pptx"); // Built in; registered here only for the standalone test.
    stub("stub", "stub");
    registry::Decoder decoder;
    decoder.format = "stub";
    decoder.model = Text(registry::kind::document);
    decoder.run = [](registry::Bytes, const registry::Options&, const registry::Limits&) {
        registry::Decoded result;
        result.model = registry::MakeModel(registry::kind::document, Rich());
        return result;
    };
    formats.addDecoder(std::move(decoder));
    arken_fmt_pptxw_register(formats);
    Check(formats.formats().size() == 2 && formats.encoders().size() == 1 && formats.samples().empty(), "registration");
    const auto source = kit::AsBytes("x");
    const auto converted = formats.convert("stub", "pptx", source);
    Check(converted && converted.lossy && converted.route == "decode:document:encode" && converted.bytes == pptxw::Encode(Rich()).bytes, "registry route");
    Check(converted.report.front() == std::pair<Text, Text>("slides_written", "6"), "registry report");
    registry::Options options;
    options.set("title", "Deck");
    options.set("split_level", "3");
    options.set("aspect", "4:3");
    pptxw::Options same;
    same.title = "Deck";
    same.splitLevel = 3;
    same.aspect = pptxw::Aspect::standard;
    Check(formats.convert("stub", "pptx", source, options).bytes == pptxw::Encode(Rich(), same).bytes, "registry options");
    for (const auto& [name, value] : {std::pair<Text, Text>{"split_level", "0"}, {"split_level", "7"}, {"split_level", "x"}, {"aspect", "16:10"}, {"title", "a\nb"}, {"theme", "dark"}}) {
        registry::Options wrong;
        wrong.set(name, value);
        const auto failed = formats.convert("stub", "pptx", source, wrong);
        Check(!failed && failed.failure->code == "invalid_options", "accepted " + name + "=" + value);
    }
    registry::Limits limits;
    limits.maximumOutputBytes = 1000;
    Check(formats.convert("stub", "pptx", source, {}, limits).failure->code == "output_limit", "registry output limit");
    limits = {};
    limits.maximumItems = 3;
    Check(formats.convert("stub", "pptx", source, {}, limits).failure->code == "block_limit", "registry item limit");
}

// ---- Files for the oracle ----
void WriteFile(const std::filesystem::path& path, std::span<const std::byte> bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("cannot write " + path.string());
}
Text Json(const Text& text) { // Input is valid UTF-8 or replaced by the caller's XML rules; escapes bytes the parser forbids.
    Text out = "\"";
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (byte < 0x20) {
            char buffer[8];
            std::snprintf(buffer, sizeof buffer, "\\u%04x", byte);
            out += buffer;
        } else out += c;
    }
    return out + "\"";
}
Text Json(const std::vector<Run>& runs) {
    Text out = "[";
    for (const auto& r : runs)
        out += Text(out.size() > 1 ? "," : "") + "[" + Json(r.text) + "," + Json(r.link) + "," + (r.bold ? "true" : "false") + "," + (r.italic ? "true" : "false") + "]";
    return out + "]";
}
Text Json(const Document& d, const pptxw::Options& options, const pptxw::Report& report) {
    static constexpr const char* kinds[] = {"paragraph", "heading", "list_item", "table", "block_quote", "thematic_break", "code_block"};
    Text out = "{\"title\":" + Json(options.title) + ",\"rows_split\":" + std::to_string(report.tableRowsSplit) + ",\"slides\":" + std::to_string(report.slides) + ",\"blocks\":[";
    bool first = true;
    for (const auto& b : d.blocks) {
        out += Text(first ? "" : ",\n") + "{\"kind\":\"" + kinds[static_cast<std::size_t>(b.kind)] + "\",\"level\":" + std::to_string(b.level) + ",\"ordered\":" + (b.ordered ? "true" : "false") + ",\"runs\":" + Json(b.runs) + ",\"rows\":[";
        first = false;
        for (std::size_t r = 0; r < b.rows.size(); ++r) {
            out += r ? ",[" : "[";
            for (std::size_t c = 0; c < b.rows[r].size(); ++c) out += Text(c ? "," : "") + Json(b.rows[r][c]);
            out += "]";
        }
        out += "]}";
    }
    return out + "]}";
}
void Emit(const std::filesystem::path& base, const Document& d, const pptxw::Options& options) {
    const auto result = Encoded(d, options);
    (void)Reread(result);
    const auto json = Json(d, options, result.report);
    auto path = base;
    WriteFile(path += ".pptx", result.bytes);
    path = base;
    WriteFile(path += ".json", kit::AsBytes(json));
}
int Fixtures(const std::filesystem::path& directory) {
    pptxw::Options standard, titled, one;
    standard.aspect = pptxw::Aspect::standard;
    titled.title = "Option title";
    one.splitLevel = 1;
    Emit(directory / "rich", Rich(), {});
    Emit(directory / "rich-4x3", Rich(), standard);
    Emit(directory / "rich-titled", Rich(), titled);
    Emit(directory / "rich-split1", Rich(), one);
    Emit(directory / "long", Long(), {});
    Emit(directory / "long-4x3", Long(), standard);
    Emit(directory / "empty", Document{}, {});
    return 0;
}
// Converts one real file with the built-in readers. Exit 2: the reader refused the source.
int Convert(const Text& source, const std::filesystem::path& base) {
    std::ifstream in(source, std::ios::binary);
    const Text data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto bytes = kit::AsBytes(data);
    const auto extension = source.substr(source.rfind('.') + 1);
    Document d;
    document::TextDocumentOptions options;
    options.extract.maximumSourceBytes = 1ull << 28;
    options.extract.zip = kit::ZipLimitsFor(1ull << 28, 1ull << 30);
    if (extension == "docx" || extension == "rtf") {
        auto read = extension == "docx" ? document::ExtractDocx(bytes, options.extract) : document::ExtractRtf(bytes, options.extract);
        if (!read) return 2;
        d = std::move(read.document);
    } else {
        using F = document::TextDocumentFormat;
        auto read = document::ExtractTextDocument(extension == "pptx" ? F::pptx : extension == "odt" ? F::odt : extension == "odp" ? F::odp : F::epub, bytes, options);
        if (!read) return 2;
        d = std::move(read.document);
    }
    Emit(base, d, {});
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", Text(pptxw::revision).c_str()); return 0; }
    try {
        if (argc == 3 && !std::strcmp(argv[1], "--fixtures")) return Fixtures(argv[2]);
        if (argc == 4 && !std::strcmp(argv[1], "--convert")) return Convert(argv[2], argv[3]);
        Mapping();
        Structure();
        Continuation();
        Company();
        Links();
        Characters();
        Limits();
        Random(200);
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("PPTX writer checks passed: %u\n", checks);
    return 0;
}
