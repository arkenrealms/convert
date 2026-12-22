#include "arken_document_extraction_v1/kit.hpp"
#include "arken_document_extraction_v1/text_documents.hpp"
#include "arken_fmt_docxw_v1/docxw.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>

// Without arguments: every check. Two more modes serve tests/docxw_oracle.py:
//   --fixtures DIR       writes NAME.docx, NAME.txt (the plain-text writer's view) and NAME.json (structure)
//   --corpus IN OUT      re-writes every .docx/.rtf/.odt/.odp/.pptx/.epub below IN and compares the re-read model
namespace {
namespace fs = std::filesystem;
namespace docxw = arken::fmt::docxw;
namespace registry = arken::file_conversion::v1::registry;
namespace doc = arken::document::v1;
namespace kit = doc::kit;
using doc::Block;
using doc::BlockKind;
using doc::Document;
using doc::Run;
using Bytes = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}

// ---- Models ----
Run T(std::string text, bool bold = false, bool italic = false, std::string link = {}) { return {std::move(text), std::move(link), bold, italic}; }
Block B(BlockKind kind, std::vector<Run> runs, int level = 0, bool ordered = false) {
    Block block;
    block.kind = kind;
    block.level = static_cast<std::uint8_t>(level);
    block.ordered = ordered;
    block.runs = std::move(runs);
    return block;
}
Block P(std::string text) { return B(BlockKind::paragraph, {T(std::move(text))}); }
Block H(int level, std::string text) { return B(BlockKind::heading, {T(std::move(text))}, level); }
Block L(int level, bool ordered, std::string text) { return B(BlockKind::list_item, {T(std::move(text))}, level, ordered); }
Block Code(std::string text, std::string language = {}) {
    auto block = B(BlockKind::code_block, {T(std::move(text))});
    block.language = std::move(language);
    return block;
}
Block Table(std::vector<doc::Row> rows) {
    Block block;
    block.kind = BlockKind::table;
    block.rows = std::move(rows);
    return block;
}

std::string Clean(std::string_view text) { // line ends and characters XML cannot carry
    std::string breaks;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\r') { breaks.push_back(text[i]); continue; }
        breaks.push_back('\n');
        if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
    }
    std::string escaped;
    if (!kit::AppendXmlText(escaped, breaks)) return breaks;
    std::string root = "<t>" + escaped + "</t>";
    kit::XmlTree tree;
    Check(tree.Parse(root) == doc::Error::none, "replacement text is not XML");
    return tree.Root().Text();
}
void Merge(std::vector<Run>& out, Run run) {
    if (run.text.empty()) return;
    if (!out.empty() && out.back().bold == run.bold && out.back().italic == run.italic && out.back().link == run.link) out.back().text += run.text;
    else out.push_back(std::move(run));
}
std::vector<Run> ProjectRuns(const std::vector<Run>& runs) {
    std::vector<Run> out;
    for (std::size_t i = 0; i < runs.size();) {
        auto end = i;
        bool empty = true;
        const auto target = docxw::LinkTarget(runs[i].link);
        std::vector<Run> group;
        for (; end < runs.size() && runs[end].link == runs[i].link; ++end) {
            empty = empty && runs[end].text.empty();
            group.push_back({Clean(runs[end].text), target, runs[end].bold, runs[end].italic});
        }
        if (empty && !target.empty()) group = {T(target.substr(target[6] == ':' ? 7 : 0), false, false, target)};
        for (auto& run : group) Merge(out, std::move(run));
        i = end;
    }
    return out;
}
bool Visible(const std::vector<Run>& runs) {
    return std::any_of(runs.begin(), runs.end(), [](const Run& r) { return r.text.find_first_not_of(" \t\n\r") != std::string::npos; });
}
// The model the DOCX reader must return: quotes, code and breaks are styles it does not
// report, and it drops paragraphs without visible text.
Document Project(const Document& source) {
    Document out;
    for (const auto& block : source.blocks) {
        auto copy = block;
        copy.language.clear();
        if (block.kind == BlockKind::thematic_break) continue;
        if (block.kind == BlockKind::table) {
            std::size_t columns = 0;
            for (const auto& row : block.rows) columns = std::max(columns, row.size());
            for (std::size_t first = 0; first < columns; first += 63) {
                Block part = Table({});
                for (const auto& row : block.rows) {
                    if (row.empty()) continue;
                    doc::Row cells;
                    for (std::size_t c = first; c < std::min(row.size(), first + 63); ++c) {
                        auto cell = ProjectRuns(row[c]);
                        if (!Visible(cell)) cell.clear();
                        cells.push_back(std::move(cell));
                    }
                    if (cells.empty()) cells.emplace_back();
                    part.rows.push_back(std::move(cells));
                }
                out.blocks.push_back(std::move(part));
            }
            continue;
        }
        if (block.kind == BlockKind::code_block) {
            std::string joined;
            for (const auto& run : block.runs) joined += run.text;
            copy.runs = ProjectRuns({T(joined)});
            copy.kind = BlockKind::paragraph;
        } else {
            copy.runs = ProjectRuns(block.runs);
        }
        if (block.kind == BlockKind::block_quote) copy.kind = BlockKind::paragraph;
        if (block.kind == BlockKind::heading) copy.level = std::clamp<std::uint8_t>(block.level, 1, 6);
        else if (block.kind == BlockKind::list_item) copy.level = std::min<std::uint8_t>(block.level, 8);
        else copy.level = 0;
        if (block.kind != BlockKind::list_item) copy.ordered = false;
        if (Visible(copy.runs)) out.blocks.push_back(std::move(copy));
    }
    return out;
}
bool Same(const std::vector<Run>& a, const std::vector<Run>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Run& x, const Run& y) {
        return x.text == y.text && x.link == y.link && x.bold == y.bold && x.italic == y.italic;
    });
}
// Empty when equal, otherwise where the models part.
std::string Difference(const Document& a, const Document& b) {
    for (std::size_t i = 0; i < std::min(a.blocks.size(), b.blocks.size()); ++i) {
        const auto& x = a.blocks[i];
        const auto& y = b.blocks[i];
        bool same = x.kind == y.kind && x.level == y.level && x.ordered == y.ordered && Same(x.runs, y.runs) && x.rows.size() == y.rows.size();
        for (std::size_t r = 0; same && r < x.rows.size(); ++r)
            same = std::equal(x.rows[r].begin(), x.rows[r].end(), y.rows[r].begin(), y.rows[r].end(), Same);
        if (!same) return "block " + std::to_string(i) + " differs";
    }
    return a.blocks.size() == b.blocks.size() ? std::string()
        : std::to_string(a.blocks.size()) + " blocks expected, " + std::to_string(b.blocks.size()) + " read";
}

// ---- Package ----
std::map<std::string, std::string> Parts(const Bytes& bytes) {
    kit::ZipReader reader;
    Check(reader.Open(bytes, kit::ZipLimitsFor(bytes.size(), 1ull << 30)) == doc::Error::none, "the package is not a valid ZIP");
    std::map<std::string, std::string> parts;
    for (const auto& member : reader.Members()) {
        auto text = reader.ReadText(member);
        Check(bool(text), "unreadable member " + member.name);
        parts[member.name] = std::move(text.text);
    }
    Check(reader.Members().front().name == "[Content_Types].xml", "content types are not first");
    return parts;
}
// Well-formed parts, typed parts, resolving relationships, defined styles and numbering.
void VerifyPackage(const Bytes& bytes) {
    const auto parts = Parts(bytes);
    const std::set<std::string> names{"[Content_Types].xml", "_rels/.rels", "docProps/core.xml", "word/_rels/document.xml.rels",
        "word/document.xml", "word/numbering.xml", "word/settings.xml", "word/styles.xml"};
    std::map<std::string, kit::XmlTree> trees;
    for (const auto& [name, text] : parts) {
        Check(names.contains(name), "unexpected part " + name);
        doc::XmlLimits limits;
        limits.maximumNodes = 1u << 28;
        limits.maximumTextBytes = 1ull << 30;
        Check(trees[name].Parse(text, limits) == doc::Error::none, name + " is not well-formed");
    }
    Check(parts.size() == names.size(), "a part is missing");
    std::set<std::string> typed;
    for (const auto& e : trees["[Content_Types].xml"].Root().Children("Override")) typed.insert(std::string(*e.Attribute("PartName")));
    std::map<std::string, std::string> links;
    for (const auto& [owner, directory] : {std::pair<std::string, std::string>{"_rels/.rels", ""}, {"word/_rels/document.xml.rels", "word/"}}) {
        std::set<std::string> ids;
        for (const auto& e : trees[owner].Root().Children("Relationship")) {
            const std::string id(*e.Attribute("Id")), target(*e.Attribute("Target"));
            Check(ids.insert(id).second, "duplicate relationship id");
            if (e.Attribute("TargetMode").value_or("") == "External") {
                Check(docxw::LinkTarget(target) == target, "external target is not an admitted link");
                links[id] = target;
                continue;
            }
            Check(parts.contains(directory + target), "dangling relationship " + target);
            Check(typed.erase("/" + directory + target) == 1, "part without its own content type: " + target);
        }
    }
    Check(typed.empty(), "content type for an absent part");
    std::set<std::string> styles, numbers, usedLinks;
    for (const auto& e : trees["word/styles.xml"].Root().Children("style"))
        Check(styles.insert(std::string(*e.Attribute("styleId"))).second, "duplicate style");
    for (const auto& e : trees["word/styles.xml"].Root().Children("style"))
        for (const char* reference : {"basedOn", "next"})
            if (const auto r = e.Child(reference)) Check(styles.contains(std::string(*r.Attribute("val"))), "undefined base style");
    for (const auto& e : trees["word/numbering.xml"].Root().Children("num")) Check(numbers.insert(std::string(*e.Attribute("numId"))).second, "duplicate numbering id");
    std::vector<kit::XmlElement> open{trees["word/document.xml"].Root()};
    while (!open.empty()) {
        const auto e = open.back();
        open.pop_back();
        const auto value = [&] { return std::string(e.Attribute("val").value_or("")); };
        if (e.Is("pStyle") || e.Is("rStyle") || e.Is("tblStyle")) Check(styles.contains(value()), "undefined style " + value());
        if (e.Is("numId")) Check(numbers.contains(value()), "undefined numbering " + value());
        if (e.Is("hyperlink")) {
            const std::string id(*e.Attribute("id"));
            Check(links.contains(id), "dangling hyperlink");
            usedLinks.insert(id);
        }
        if (e.Is("tc")) Check(bool(e.Child("p")), "cell without a paragraph");
        if (e.Is("tr")) Check(bool(e.Child("tc")), "row without a cell");
        if (e.Is("tbl")) Check(e.Child("tblGrid").Children("gridCol").size() <= 63, "table wider than Word admits");
        if (e.Is("body")) {
            const auto blocks = e.Children();
            for (std::size_t i = 0; i + 1 < blocks.size(); ++i)
                if (blocks[i].Is("tbl")) Check(blocks[i + 1].Is("p"), "table without a following paragraph");
            Check(blocks.size() > 1 && blocks.back().Is("sectPr"), "section properties are not last");
        }
        for (const auto& child : e.Children()) open.push_back(child);
    }
    Check(usedLinks.size() == links.size(), "unused hyperlink relationship");
}
doc::ExtractOptions Wide() {
    doc::ExtractOptions options;
    options.maximumSourceBytes = 1u << 28;
    options.maximumTextBytes = 1u << 29;
    options.maximumBlocks = 1u << 24;
    options.zip = kit::ZipLimitsFor(1u << 28, 1u << 29);
    options.xml.maximumNodes = 1u << 26;
    options.xml.maximumTextBytes = 1u << 29;
    return options;
}
docxw::EncodeResult RoundTrip(const Document& document, const std::string& what, const docxw::Options& options = {}) {
    auto encoded = docxw::Encode(document, options);
    Check(bool(encoded), what + ": " + std::string(docxw::ErrorCode(encoded.error)));
    VerifyPackage(encoded.bytes);
    const auto read = doc::ExtractDocx(encoded.bytes, Wide());
    Check(bool(read), what + ": the reader refuses the output: " + std::string(doc::ErrorCode(read.error)));
    const auto difference = Difference(Project(document), read.document);
    Check(difference.empty(), what + ": " + difference);
    Check(docxw::Encode(document, options).bytes == encoded.bytes, what + ": encoding is not deterministic");
    return encoded;
}

Document Everything() {
    Document d;
    auto& b = d.blocks;
    for (int level = 1; level <= 6; ++level) b.push_back(H(level, "Heading level " + std::to_string(level)));
    b.push_back(B(BlockKind::paragraph, {T("Plain, "), T("bold", true), T(", "), T("italic", false, true), T(" and "), T("both", true, true), T(".")}));
    b.push_back(B(BlockKind::paragraph, {T("  Leading and trailing spaces, a\ttab,\ta line\nbreak and <&>\"' markup.  ")}));
    b.push_back(P("Gr\u00fc\u00dfe, \u4f60\u597d, \u0645\u0631\u062d\u0628\u0627, \u05e9\u05dc\u05d5\u05dd, \U0001f600, no\u00a0break, soft\u00adhyphen, non\u2011breaking, zero\u200dwidth."));
    b.push_back(B(BlockKind::paragraph, {T("See "), T("the ", false, false, "https://example.com/a?b=1&c=2#d"), T("site", true, false, "https://example.com/a?b=1&c=2#d"),
        T(" or "), T("write", false, true, "mailto:someone@example.com?subject=Hi"), T(", again "), T("here", false, false, "https://example.com/a?b=1&c=2#d"), T(".")}));
    for (const auto& [level, ordered, text] : std::initializer_list<std::tuple<int, bool, const char*>>{{0, true, "one"}, {1, true, "one one"}, {1, true, "one two"},
             {0, true, "two"}, {1, true, "two one"}, {1, false, "bullet"}, {1, true, "restarted one"}, {2, true, "deep one"}, {0, true, "three"}, {1, false, "bullet"},
             {2, true, "under bullet one"}, {2, true, "under bullet two"}, {1, false, "bullet"}, {2, true, "under next bullet one"}, {0, false, "bullet"}, {0, true, "after bullet one"}})
        b.push_back(L(level, ordered, text));
    b.push_back(P("A paragraph ends the list."));
    for (int level = 0; level < 9; ++level) b.push_back(L(level, true, "Depth " + std::to_string(level)));
    b.push_back(P("Bullets."));
    for (int level = 0; level < 9; ++level) b.push_back(L(level, false, "Depth " + std::to_string(level)));
    b.push_back(L(0, false, "Two\nlines"));
    b.push_back(H(2, "Table"));
    b.push_back(Table({{{T("Item")}, {T("Quantity")}, {T("Note")}}, {{T("bolt", true)}, {T("12")}, {T("see "), T("site", false, false, "https://example.org/")}},
        {{T("nut")}, {}, {T("two\nlines")}}, {{T("short row")}}}));
    b.push_back(Table({{{T("adjacent")}, {T("table")}}}));
    b.push_back(B(BlockKind::block_quote, {T("Quoted "), T("text", false, true)}));
    b.push_back(B(BlockKind::block_quote, {T("Second quoted paragraph")}));
    b.push_back(B(BlockKind::thematic_break, {}));
    b.push_back(Code("int main() {\n\treturn 0;   // spaces\n}\n\n  indented", "cpp"));
    b.push_back(L(0, true, "first of a new list"));
    b.push_back(Table({{{T("Last")}}}));
    return d;
}

// ---- Checks ----
void Structures() {
    const auto all = RoundTrip(Everything(), "everything");
    Check(all.report.hyperlinks == 4 && all.report.codeLanguagesDropped == 1 && all.report.linksAsText == 0, "report of everything");
    RoundTrip({}, "empty document");
    RoundTrip({{P("one")}}, "one paragraph");
    RoundTrip({{B(BlockKind::paragraph, {}), P(" \t\n"), B(BlockKind::heading, {}, 1), B(BlockKind::list_item, {}, 0, true), Code("")}}, "blank blocks");
    RoundTrip({{Table({{{}}})}}, "one empty cell");
    // Table shapes: ragged rows, rows without cells, no cells, the column limit and one past it.
    for (const std::size_t columns : {1u, 2u, 62u, 63u, 64u, 126u, 127u, 500u}) {
        std::vector<doc::Row> rows(4);
        for (std::size_t c = 0; c < columns; ++c) {
            rows[0].push_back({T("h" + std::to_string(c))});
            rows[1].push_back({T(std::to_string(c * 7))});
        }
        rows[3].push_back({T("short")}); // rows[2] has no cells
        const auto result = RoundTrip({{Table(rows)}}, std::to_string(columns) + " columns");
        Check(result.report.emptyRowsDropped == 1 && result.report.tablesSplit == (columns > 63) && result.report.lossy(), "table report");
    }
    const auto none = RoundTrip({{Table({}), Table({{}, {}}), P("x")}}, "tables without cells");
    Check(none.report.emptyTablesDropped == 2 && none.report.emptyRowsDropped == 2, "empty table report");
    // Levels outside the model's range.
    const auto levels = RoundTrip({{H(0, "zero"), H(7, "seven"), H(255, "many"), L(9, true, "nine"), L(255, false, "many"), H(1, "in"), L(8, true, "in")}}, "levels");
    Check(levels.report.levelsClamped == 5, "clamped levels");
    auto unknown = P("x");
    unknown.kind = static_cast<BlockKind>(200);
    const auto refused = docxw::Encode({{P("kept"), unknown}});
    Check(refused.error == docxw::Error::invalid_document && refused.bytes.empty() && refused.report.hyperlinks == 0, "unknown block kind accepted");
}
void Text() {
    // Characters XML cannot carry, bytes that are not UTF-8, and line ends.
    const auto odd = RoundTrip({{P(std::string("nul\0bell\a", 9)), P("bad \xff\xc3(\xed\xa0\x80 utf"), P("nonchar \xef\xbf\xbe"), P("a\r\nb\rc\n\rd")}}, "odd text");
    Check(odd.report.charactersReplaced == 2 + 5 + 1 && odd.report.carriageReturns == 3 && odd.report.lossy(), "odd text report");
    const auto text = doc::ExtractDocx(odd.bytes).document;
    Check(text.blocks[0].runs[0].text == "nul\ufffdbell\ufffd" && text.blocks[3].runs[0].text == "a\nb\nc\n\nd", "odd text content");
    // Text pieces: multi-byte characters across every internal boundary.
    for (const std::size_t shift : {0u, 1u, 2u, 3u}) {
        std::string big(shift, 'x');
        while (big.size() < 2'200'000) big += "\U0001f600";
        const auto result = RoundTrip({{P(big), Code(big)}}, "large text");
        Check(result.report.charactersReplaced == 0, "a character was cut");
    }
    // Code keeps everything; formatting and language are counted.
    auto code = Code("a\r", "py");
    code.runs.push_back(T("\n b", true));
    code.runs.push_back(T("c", false, false, "https://example.com/"));
    const auto kept = RoundTrip({{code}}, "code");
    Check(kept.report.codeFormattingDropped == 2 && kept.report.carriageReturns == 1 && kept.report.hyperlinks == 0
        && doc::ExtractDocx(kept.bytes).document.blocks[0].runs[0].text == "a\n bc", "code content");
}
void Links() {
    const std::pair<std::string, std::string> cases[] = {
        {"http://a", "http://a"}, {"HTTPS://Example.COM:8080/x", "HTTPS://Example.COM:8080/x"}, {"mailto:a@b.c", "mailto:a@b.c"}, {"MailTo:a@b.c", "MailTo:a@b.c"},
        {"mailto:?subject=x", "mailto:?subject=x"}, {"https://u:p@h/", "https://u:p@h/"}, {"http://[::1]:80/", "http://[::1]:80/"},
        {"https://m\u00fcller.de/stra\u00dfe", "https://m\u00fcller.de/stra\u00dfe"}, {"https://h/a[]=1", "https://h/a[]=1"}, {"https://h/%41", "https://h/%41"},
        {"https://h/a b\"<c>\\", "https://h/a%20b%22%3Cc%3E%5C"}, {"https://h/100%", "https://h/100%25"}, {"https://h/%4", "https://h/%254"},
        {"https://h/%zz", "https://h/%25zz"}, {"https://h/#a#b", "https://h/#a%23b"}, {"https://h/\n\t", "https://h/%0A%09"}, {"https://h/\xff\xc3\xa9", "https://h/%FF%C3%A9"},
        {"https://h/\xc2\x85x", "https://h/%C2%85x"}, {"https://h/\xef\xbf\xbf", "https://h/%EF%BF%BF"}, {"https://h.", "https://h."},
        {"", ""}, {"http://", ""}, {"https://", ""}, {"mailto:", ""}, {"http:/x", ""}, {"ftp://h/", ""}, {"javascript:alert(1)", ""}, {"file:///etc/passwd", ""}, {"#top", ""}, {"page.html", ""},
        {" https://h/", ""}, {"https:///path", ""}, {"https://?q", ""}, {"https://a b/", ""}, {"https://h:99999/", ""}, {"https://h:x/", ""}, {"https://a..b/", ""}, {"https://.a/", ""},
        {"https://[::1/", ""}, {"https://[]/", ""}, {"https://[x]/", ""}, {"https://a[b]/", ""}, {"https://a@b@c/", ""}, {"https://h%41/", ""},
        // IPv6 literals and label lengths: one invalid host can make a consumer refuse the whole file.
        {"http://[::]/", "http://[::]/"}, {"http://[2001:db8::1]/", "http://[2001:db8::1]/"}, {"http://[1:2:3:4:5:6:7:8]/", "http://[1:2:3:4:5:6:7:8]/"},
        {"http://[1:2:3:4:5:6:7::]/", "http://[1:2:3:4:5:6:7::]/"}, {"http://[::ffff:1.2.3.4]/", "http://[::ffff:1.2.3.4]/"}, {"http://[1:2:3:4:5:6:1.2.3.4]/", "http://[1:2:3:4:5:6:1.2.3.4]/"},
        {"http://[1:2:3]/", ""}, {"http://[:]/", ""}, {"http://[:1::]/", ""}, {"http://[1:]/", ""}, {"http://[1::2:]/", ""}, {"http://[:::::]/", ""}, {"http://[:::]/", ""}, {"http://[1::2::3]/", ""},
        {"http://[12345::]/", ""}, {"http://[1:2:3:4:5:6:7:8:9]/", ""}, {"http://[1:2:3:4:5:6:7:8::]/", ""}, {"http://[::1.2.3]/", ""}, {"http://[::1.2.3.256]/", ""}, {"http://[::1.2.3.4.5]/", ""},
        {"http://[::1.2.3.4:5]/", ""}, {"http://[1.2.3.4]/", ""}, {"http://[::g]/", ""},
        {"https://a." + std::string(63, 'b') + "/", "https://a." + std::string(63, 'b') + "/"}, {"https://a." + std::string(64, 'b') + "/", ""},
        {"https://h/" + std::string(2083 - 10, 'a'), "https://h/" + std::string(2083 - 10, 'a')}, {"https://h/" + std::string(2084 - 10, 'a'), ""}, {"https://h/" + std::string(1000, ' '), ""}};
    std::uint64_t expected = 0, plain = 0, normalized = 0;
    Document document;
    for (const auto& [link, target] : cases) {
        Check(docxw::LinkTarget(link) == target, "link target of " + link.substr(0, 40));
        if (!target.empty()) Check(docxw::LinkTarget(target) == target, "link target is not stable");
        if (link.empty()) continue;
        ++(target.empty() ? plain : expected);
        normalized += !target.empty() && target != link;
        document.blocks.push_back(B(BlockKind::paragraph, {T("text ", false, false, link), T("bold", true, false, link)}));
    }
    auto result = RoundTrip(document, "links");
    Check(result.report.hyperlinks == expected && result.report.linksAsText == plain && result.report.linksNormalized == normalized, "link report");
    const auto once = document.blocks;
    document.blocks.insert(document.blocks.end(), once.begin(), once.end());
    result = RoundTrip(document, "links twice");
    Check(result.report.linksNormalized == 2 * normalized, "repeated links are counted");
    // A link without text shows its address; an unsupported one without text has nothing to show.
    result = RoundTrip({{B(BlockKind::paragraph, {T("", false, false, "mailto:a@b.c")}), B(BlockKind::paragraph, {T("x"), T("", false, false, "https://h/")}),
        B(BlockKind::heading, {T("y"), T("", false, false, "ftp://h/")}, 1)}}, "links without text");
    const auto read = doc::ExtractDocx(result.bytes).document;
    Check(read.blocks[0].runs[0].text == "a@b.c" && read.blocks[1].runs[1].text == "https://h/" && result.report.linksAsText == 1, "address is not shown");
}
void Settings() {
    docxw::Options options;
    options.pageSize = docxw::PageSize::letter;
    options.font = "Noto Sans & \u660e\u671d";
    options.fontSize = 14;
    options.title = "Q1 <report> & \"plan\"";
    options.author = "J\u00f6rg";
    auto parts = Parts(RoundTrip(Everything(), "options", options).bytes);
    Check(parts["word/document.xml"].find("<w:pgSz w:w=\"12240\" w:h=\"15840\"/>") != std::string::npos, "letter size");
    Check(parts["word/styles.xml"].find("w:ascii=\"Noto Sans &amp; \u660e\u671d\"") != std::string::npos, "font");
    Check(parts["word/styles.xml"].find("<w:sz w:val=\"28\"/>") != std::string::npos, "font size");
    Check(parts["docProps/core.xml"].find("<dc:title>Q1 &lt;report&gt; &amp; \"plan\"</dc:title><dc:creator>J\u00f6rg</dc:creator>") != std::string::npos, "properties");
    parts = Parts(docxw::Encode({}).bytes);
    Check(parts["word/document.xml"].find("<w:pgSz w:w=\"11906\" w:h=\"16838\"/>") != std::string::npos, "A4 size");
    Check(parts["docProps/core.xml"].find("dc:title") == std::string::npos && parts["docProps/core.xml"].find("dcterms") == std::string::npos, "default properties");
    const auto rejects = [](auto change, docxw::Error error) {
        docxw::Options bad;
        change(bad);
        const auto result = docxw::Encode({{P("x")}}, bad);
        Check(result.error == error && result.bytes.empty() && docxw::ErrorCode(error) == "invalid_options", "bad option accepted");
    };
    for (const std::string font : {"", "A, B", "A;B", " A", "A ", "A\nB", "\xff", "12345678901234567890123456789012"})
        rejects([&](auto& o) { o.font = font; }, docxw::Error::invalid_font);
    for (const std::uint32_t size : {0u, 5u, 73u, 4000000000u}) rejects([&](auto& o) { o.fontSize = size; }, docxw::Error::invalid_font_size);
    for (const std::string& text : {std::string("a\nb"), std::string("\x01"), std::string("\xff"), std::string(1025, 'a')}) {
        rejects([&](auto& o) { o.title = text; }, docxw::Error::invalid_title);
        rejects([&](auto& o) { o.author = text; }, docxw::Error::invalid_author);
    }
    for (const std::uint32_t size : {6u, 72u}) {
        options.fontSize = size;
        options.font = std::string(31, 'F');
        options.title = std::string(1024, 't');
        Check(bool(docxw::Encode({{P("x")}}, options)), "option boundary rejected");
    }
}
void LimitChecks() {
    const auto document = Everything();
    const auto full = docxw::Encode(document);
    docxw::Limits limits;
    const auto error = [&](const Document& d) { const auto r = docxw::Encode(d, {}, limits); Check(bool(r) != r.bytes.empty(), "partial result"); return r.error; };
    limits.maximumOutputBytes = full.bytes.size();
    Check(error(document) == docxw::Error::none, "exact output limit refused");
    for (std::uint64_t bytes = 0; bytes < full.bytes.size(); bytes += 97) {
        limits.maximumOutputBytes = bytes;
        Check(error(document) == docxw::Error::output_limit, "output limit ignored");
    }
    limits = {};
    limits.maximumOutputBytes = full.bytes.size() - 1;
    Check(error(document) == docxw::Error::output_limit, "output limit ignored");
    limits = {};
    limits.maximumBlocks = document.blocks.size();
    Check(error(document) == docxw::Error::none, "exact block limit refused");
    --limits.maximumBlocks;
    Check(error(document) == docxw::Error::block_limit, "block limit ignored");
    limits = {};
    std::size_t largest = 0;
    for (const auto& [name, text] : Parts(full.bytes)) largest = std::max(largest, text.size());
    limits.maximumPartBytes = largest;
    Check(error(document) == docxw::Error::none, "exact part limit refused");
    for (std::uint64_t bytes = largest; bytes-- > largest - 200;) {
        limits.maximumPartBytes = bytes;
        Check(error(document) == docxw::Error::part_limit, "part limit ignored");
    }
    limits.maximumPartBytes = 100'000;
    Check(error({{P(std::string(100'000, '&'))}}) == docxw::Error::part_limit && error({{Code(std::string(100'001, 'x'))}}) == docxw::Error::part_limit, "expansion is not bounded");
    // One very wide row over many short ones multiplies when the table is split.
    std::vector<doc::Row> rows(2000, doc::Row(1));
    rows[0].resize(20'000);
    limits.maximumPartBytes = 4'000'000;
    Check(error({{Table(rows)}}) == docxw::Error::part_limit, "split table is not bounded");
    // Rows without cells write nothing, so no budget sees them: they must not be visited once
    // per part of a split table. Measured against the same table without them.
    const auto timed = [](const Document& d, std::uint64_t dropped) {
        const auto started = std::clock();
        const auto result = docxw::Encode(d);
        Check(bool(result) && result.report.emptyRowsDropped == dropped, "sparse table");
        return std::clock() - started;
    };
    rows.assign(1, doc::Row(500'000));
    const auto dense = timed({{Table(rows)}}, 0);
    rows.insert(rows.begin(), 300'000, doc::Row{});
    Check(timed({{Table(rows)}}, 300'000) < 5 * dense + CLOCKS_PER_SEC, "rows without cells multiply the work of a split table");
    limits = {};
    limits.maximumLinks = 3;
    Document links;
    for (int i = 0; i < 3; ++i) links.blocks.push_back(B(BlockKind::paragraph, {T("x", false, false, "https://h/" + std::to_string(i)), T("y"), T("x", false, false, "https://h/0")}));
    Check(error(links) == docxw::Error::none, "exact link limit refused");
    links.blocks.push_back(B(BlockKind::paragraph, {T("x", false, false, "https://h/3")}));
    Check(error(links) == docxw::Error::link_limit, "link limit ignored");
}

// ---- Generated documents and damaged packages ----
class Random {
public:
    explicit Random(std::uint64_t seed) : state_(seed * 0x9e3779b97f4a7c15ull + 1) {}
    std::uint64_t operator()(std::uint64_t below) {
        state_ ^= state_ << 13; state_ ^= state_ >> 7; state_ ^= state_ << 17;
        return (state_ >> 11) % below;
    }
private:
    std::uint64_t state_;
};
std::vector<Run> RandomRuns(Random& random) {
    static const std::string pieces[] = {"word", " ", "  ", "\t", "\n", "&", "<w:p>", "]]>", "\u00e9", "\U0001f680", "\r\n", "\r", "\x02", "\xf0\x9f", "\"", "%", "\u2028", "&#13;", "\u00a0", "\xe2\x80"};
    static const std::string links[] = {"https://h/a", "http://h/ b", "mailto:x@y", "ftp://no", "https://h/a", "#x", "https://", "https://h/\xff"};
    std::vector<Run> runs(random(5));
    for (auto& run : runs) {
        for (auto n = random(6); n; --n) run.text += pieces[random(std::size(pieces))];
        run.bold = random(3) == 0;
        run.italic = random(3) == 0;
        if (random(3) == 0) run.link = links[random(std::size(links))];
    }
    return runs;
}
Document RandomDocument(std::uint64_t seed) {
    Random random(seed);
    Document document;
    for (auto n = random(24); n; --n) {
        auto block = B(static_cast<BlockKind>(random(7)), RandomRuns(random), static_cast<int>(random(5)), random(2));
        if (random(3) == 0) block.kind = BlockKind::list_item;
        if (block.kind == BlockKind::table)
            for (auto rows = random(5); rows; --rows) {
                doc::Row row(random(random(9) ? 5 : 80));
                for (auto& cell : row) cell = RandomRuns(random);
                block.rows.push_back(std::move(row));
            }
        if (random(4) == 0) block.language = "x";
        document.blocks.push_back(std::move(block));
    }
    return document;
}
void Generated() {
    for (std::uint64_t seed = 0; seed < 800; ++seed) RoundTrip(RandomDocument(seed), "generated document " + std::to_string(seed));
}
void Damaged() {
    const auto bytes = docxw::Encode(Everything()).bytes;
    for (std::size_t cut = 0; cut < bytes.size(); cut += cut < 200 ? 1 : 13) {
        const auto read = doc::ExtractDocx(std::span(bytes).first(cut));
        Check(!read && read.document.blocks.empty(), "truncated package accepted");
    }
    Random random(7);
    unsigned accepted = 0;
    // Damage the document part itself, repack it, and write again whatever still reads.
    const auto parts = Parts(bytes);
    for (unsigned round = 0; round < 800; ++round) {
        auto damaged = parts;
        for (auto n = 1 + random(3); n; --n) {
            auto& part = random(4) ? damaged["word/document.xml"] : damaged["word/_rels/document.xml.rels"];
            const auto at = random(part.size());
            const auto length = std::min<std::size_t>(1 + random(40), part.size() - at);
            switch (random(3)) {
                case 0: part[at] = static_cast<char>(random(256)); break;
                case 1: part.erase(at, length); break;
                default: part.insert(random(part.size()), std::string(part, at, length)); break;
            }
        }
        kit::ZipWriter writer;
        for (const auto& [name, text] : damaged) (void)writer.Add(name, text);
        const auto packed = writer.Finish();
        const auto read = doc::ExtractDocx(packed.bytes, Wide());
        if (!read) continue;
        ++accepted;
        RoundTrip(read.document, "re-written damaged document " + std::to_string(round));
    }
    Check(accepted > 20, "the mutation sweep never reached the writer");
}

registry::Registry Formats() {
    registry::Registry formats;
    registry::FormatInfo info; // stand-ins for the built-in registration
    info.id = "docx"; info.name = "Word document"; info.family = "document"; info.extensions = {"docx"};
    info.mediaType = "application/vnd.openxmlformats-officedocument.wordprocessingml.document";
    formats.addFormat(std::move(info));
    registry::Decoder decoder;
    decoder.format = "docx"; decoder.model = std::string(registry::kind::document);
    decoder.run = [](registry::Bytes source, const registry::Options&, const registry::Limits&) {
        auto read = doc::ExtractDocx(source);
        if (!read) return registry::DecodeFailure(std::string(doc::ErrorCode(read.error)), std::string(doc::ErrorMessage(read.error)));
        registry::Decoded result;
        result.model = registry::MakeModel(registry::kind::document, std::move(read.document));
        return result;
    };
    formats.addDecoder(std::move(decoder));
    arken_fmt_docxw_register(formats);
    return formats;
}
void Registry() {
    const auto formats = Formats();
    Check(formats.formats().size() == 1 && formats.encoders().size() == 1 && formats.canConvert("docx", "docx"), "registration");
    Check(!formats.samples().empty(), "no sample");
    const auto& sample = formats.samples().front().bytes;
    for (const auto& s : formats.samples()) {
        const auto converted = formats.convert(s.format, "docx", s.bytes);
        Check(bool(converted) && converted.bytes == s.bytes && !converted.lossy && converted.route == "decode:document:encode", "sample did not round trip");
        VerifyPackage(converted.bytes);
    }
    const auto with = [&](const char* name, const char* value) {
        registry::Options options;
        options.set(name, value);
        return formats.convert("docx", "docx", sample, options);
    };
    for (const auto& [name, value] : {std::pair{"page_size", "letter"}, {"font", "Arial"}, {"font_size", "6"}, {"font_size", "72"}, {"title", "2024"}, {"author", "Me"}})
        Check(bool(with(name, value)) && with(name, value).bytes != sample, std::string("option without effect: ") + name);
    for (const auto& [name, value] : {std::pair{"page_size", "a4"}, {"font", "Calibri"}, {"font_size", "11"}, {"title", ""}, {"author", ""}})
        Check(with(name, value).bytes == sample, std::string("wrong default: ") + name);
    for (const auto& [name, value] : {std::pair{"page_size", "a3"}, {"page_size", ""}, {"font", ""}, {"font_size", "5"}, {"font_size", "73"}, {"font_size", "11.5"}, {"font_size", ""},
             {"title", "a\nb"}, {"author", "\x01"}, {"margin", "1"}}) {
        const auto refused = with(name, value);
        Check(!refused && refused.failure->code == "invalid_options" && refused.bytes.empty(), std::string("bad value accepted: ") + name);
    }
    registry::Limits limits;
    limits.maximumOutputBytes = sample.size() - 1;
    Check(formats.convert("docx", "docx", sample, {}, limits).failure->code == "output_limit", "output limit ignored");
    limits = {};
    limits.maximumItems = 2;
    Check(formats.convert("docx", "docx", sample, {}, limits).failure->code == "block_limit", "item limit ignored");
    limits = {};
    limits.maximumModelBytes = 1000;
    Check(formats.convert("docx", "docx", sample, {}, limits).failure->code == "part_limit", "model limit ignored");
    // Losses reach the report.
    const auto model = registry::MakeModel(registry::kind::document, Document{{B(BlockKind::paragraph, {T("x", false, false, "ftp://h")}), Code("y", "c")}});
    const auto encoded = formats.encoders().front().run(model, {}, {});
    const registry::Report expected{{"hyperlinks", "0"}, {"links_as_text", "1"}, {"code_languages_dropped", "1"}, {"lossy_output", "true"}};
    Check(bool(encoded) && encoded.report == expected, "report entries");
}

// ---- Oracle modes ----
Bytes Load(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    const auto bytes = kit::AsBytes(text);
    return {bytes.begin(), bytes.end()};
}
void Save(const fs::path& path, kit::Bytes bytes) {
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}
std::string Quote(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        char buffer[8];
        if (static_cast<unsigned char>(c) < 0x20 || c == '"' || c == '\\') { std::snprintf(buffer, sizeof buffer, "\\u%04x", static_cast<unsigned>(c)); out += buffer; }
        else out.push_back(c);
    }
    return out + "\"";
}
std::string RunsJson(const std::vector<Run>& runs) {
    std::string out = "[";
    for (const auto& r : ProjectRuns(runs))
        out += (out.size() > 1 ? "," : "") + ("[" + Quote(r.text)) + "," + (r.bold ? "true" : "false") + "," + (r.italic ? "true" : "false") + "," + Quote(r.link) + "]";
    return out + "]";
}
// Every block in order, with the style each must carry.
std::string Json(const Document& document) {
    std::string out = "[";
    for (auto b : document.blocks) {
        if (b.kind == BlockKind::thematic_break) b.runs.clear();
        if (b.kind == BlockKind::code_block) {
            std::string joined;
            for (const auto& run : b.runs) joined += run.text;
            b.runs = {T(joined)};
        }
        if (b.kind != BlockKind::table) b.rows.clear();
        const char* kinds[] = {"Normal", "Heading", "ListParagraph", "table", "Quote", "HorizontalRule", "SourceCode"};
        out += (out.size() > 1 ? ",\n" : "\n") + ("{\"style\":" + Quote(b.kind == BlockKind::heading ? "Heading" + std::to_string(std::clamp<int>(b.level, 1, 6)) : kinds[static_cast<int>(b.kind)]));
        out += ",\"level\":" + std::to_string(std::min<int>(b.level, 8)) + ",\"ordered\":" + (b.ordered ? "true" : "false") + ",\"runs\":" + RunsJson(b.runs) + ",\"rows\":[";
        for (std::size_t r = 0; r < b.rows.size(); ++r) {
            out += r ? ",[" : "[";
            for (std::size_t c = 0; c < b.rows[r].size(); ++c) out += (c ? "," : "") + RunsJson(b.rows[r][c]);
            out += "]";
        }
        out += "]}";
    }
    return out + "\n]\n";
}
void WriteFixture(const fs::path& directory, const std::string& name, const Document& document) {
    const auto encoded = docxw::Encode(document);
    Check(bool(encoded), name);
    Save(directory / (name + ".docx"), encoded.bytes);
    Save(directory / (name + ".txt"), kit::AsBytes(doc::SerializeText(document).text));
    Save(directory / (name + ".json"), kit::AsBytes(Json(document)));
}
void Fixtures(const fs::path& directory) {
    fs::create_directories(directory);
    WriteFixture(directory, "everything", Everything());
    WriteFixture(directory, "empty", {});
    for (std::uint64_t seed = 0; seed < 40; ++seed) { // list structure alone, for numbering
        Random random(seed + 1000);
        Document lists;
        for (int i = 0; i < 40; ++i)
            lists.blocks.push_back(random(9) ? L(static_cast<int>(random(4)), random(3) != 0, "item " + std::to_string(i)) : P("break " + std::to_string(i)));
        WriteFixture(directory, "lists-" + std::to_string(seed), lists);
    }
    for (std::uint64_t seed = 0; seed < 60; ++seed) WriteFixture(directory, "random-" + std::to_string(seed), RandomDocument(seed));
}
int Corpus(const fs::path& in, const fs::path& out) {
    fs::create_directories(out);
    using F = doc::TextDocumentFormat;
    const std::map<std::string, F> others{{".odt", F::odt}, {".odp", F::odp}, {".pptx", F::pptx}, {".epub", F::epub}};
    std::map<std::string, unsigned> read, refused;
    unsigned failures = 0, index = 0;
    std::vector<fs::path> files;
    for (const auto& entry : fs::recursive_directory_iterator(in)) if (entry.is_regular_file()) files.push_back(entry.path());
    std::sort(files.begin(), files.end());
    for (const auto& path : files) {
        const auto extension = path.extension().string();
        const auto other = others.find(extension);
        if (extension != ".docx" && extension != ".rtf" && other == others.end()) continue;
        const auto source = Load(path);
        Document document;
        if (other != others.end()) {
            doc::TextDocumentOptions options;
            options.extract = Wide();
            auto result = doc::ExtractTextDocument(other->second, source, options);
            if (!result) { ++refused[extension]; continue; }
            document = std::move(result.document);
        } else {
            auto result = extension == ".rtf" ? doc::ExtractRtf(source, Wide()) : doc::ExtractDocx(source, Wide());
            if (!result) { ++refused[extension]; continue; }
            document = std::move(result.document);
        }
        ++read[extension];
        try {
            RoundTrip(document, path.string());
            WriteFixture(out, std::to_string(index++) + "-" + path.stem().string() + extension.substr(1), document);
        } catch (const std::exception& error) {
            ++failures;
            std::printf("FAILED %s\n", error.what());
        }
    }
    for (const auto& [extension, count] : read) std::printf("%s: %u rewritten, %u refused by the reader\n", extension.c_str(), count, refused[extension]);
    std::printf("corpus failures: %u\n", failures);
    return failures != 0;
}
}
int main(int argc, char** argv) {
    try {
        for (int i = 1; i < argc; ++i) {
            if (!std::strcmp(argv[i], "--version")) {
                std::printf("%s\n", std::string(docxw::revision).c_str());
                return 0;
            }
            if (!std::strcmp(argv[i], "--fixtures") && i + 1 < argc) {
                Fixtures(argv[i + 1]);
                return 0;
            }
            if (!std::strcmp(argv[i], "--corpus") && i + 2 < argc) return Corpus(argv[i + 1], argv[i + 2]);
        }
        Structures();
        Text();
        Links();
        Settings();
        LimitChecks();
        Generated();
        Damaged();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("DOCX writer checks passed: %u\n", checks);
    return 0;
}
