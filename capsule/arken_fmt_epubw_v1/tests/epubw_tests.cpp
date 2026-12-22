#include "arken_document_extraction_v1/kit.hpp"
#include "arken_document_extraction_v1/text_documents.hpp"
#include "arken_fmt_epubw_v1/epubw.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <string>

namespace {
namespace epubw = arken::fmt::epubw;
namespace registry = arken::file_conversion::v1::registry;
namespace document = arken::document::v1;
namespace kit = arken::document::v1::kit;
using document::Block;
using document::BlockKind;
using document::Document;
using document::Run;
using Runs = std::vector<Run>;
constexpr std::string_view xhtmlNs = "http://www.w3.org/1999/xhtml", opfNs = "http://www.idpf.org/2007/opf",
    dcNs = "http://purl.org/dc/elements/1.1/", ncxNs = "http://www.daisy.org/z3986/2005/ncx/", opsNs = "http://www.idpf.org/2007/ops";

unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
Block Make(BlockKind kind, Runs runs, unsigned level = 0, bool ordered = false) {
    Block block;
    block.kind = kind;
    block.level = static_cast<std::uint8_t>(level);
    block.ordered = ordered;
    block.runs = std::move(runs);
    return block;
}
Block H(unsigned level, std::string text) { return Make(BlockKind::heading, {Run{std::move(text), {}, false, false}}, level); }
Block P(std::string text) { return Make(BlockKind::paragraph, {Run{std::move(text), {}, false, false}}); }
Block Q(std::string text) { return Make(BlockKind::block_quote, {Run{std::move(text), {}, false, false}}); }
Block L(unsigned level, bool ordered, std::string text) { return Make(BlockKind::list_item, {Run{std::move(text), {}, false, false}}, level, ordered); }
Block Rule() { return Make(BlockKind::thematic_break, {}); }
Block C(std::string text, std::string language = {}) {
    auto block = Make(BlockKind::code_block, {Run{std::move(text), {}, false, false}});
    block.language = std::move(language);
    return block;
}
Block T(std::vector<std::vector<std::string>> cells) {
    Block block;
    block.kind = BlockKind::table;
    for (auto& row : cells) {
        document::Row out;
        for (auto& cell : row) {
            out.emplace_back();
            if (!cell.empty()) out.back().push_back(Run{std::move(cell), {}, false, false});
        }
        block.rows.push_back(std::move(out));
    }
    return block;
}

// ---- Model comparison ----
bool Same(const Runs& a, const Runs& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const Run& x, const Run& y) {
        return x.text == y.text && x.link == y.link && x.bold == y.bold && x.italic == y.italic;
    });
}
bool Same(const Block& a, const Block& b) {
    if (a.kind != b.kind || a.level != b.level || a.ordered != b.ordered || a.language != b.language || !Same(a.runs, b.runs)
        || a.rows.size() != b.rows.size()) return false;
    for (std::size_t r = 0; r < a.rows.size(); ++r) {
        if (a.rows[r].size() != b.rows[r].size()) return false;
        for (std::size_t c = 0; c < a.rows[r].size(); ++c)
            if (!Same(a.rows[r][c], b.rows[r][c])) return false;
    }
    return true;
}
bool Same(const Document& a, const Document& b) {
    return a.blocks.size() == b.blocks.size()
        && std::equal(a.blocks.begin(), a.blocks.end(), b.blocks.begin(), [](const Block& x, const Block& y) { return Same(x, y); });
}
std::string Difference(const Document& a, const Document& b) {
    for (std::size_t i = 0; i < std::max(a.blocks.size(), b.blocks.size()); ++i) {
        if (i < a.blocks.size() && i < b.blocks.size() && Same(a.blocks[i], b.blocks[i])) continue;
        const auto show = [&](const Document& d) {
            if (i >= d.blocks.size()) return std::string("(none)");
            const auto& block = d.blocks[i];
            std::string out = "kind " + std::to_string(int(block.kind)) + " level " + std::to_string(int(block.level)) + (block.ordered ? " ordered" : "");
            for (const auto& run : block.runs) out += " [" + run.text.substr(0, 200) + "|" + run.link + "|" + (run.bold ? "b" : "") + (run.italic ? "i" : "") + "]";
            return out;
        };
        return "block " + std::to_string(i) + ": " + show(a) + " <> " + show(b);
    }
    return "equal";
}
// The model a white-space-collapsing XHTML reader (the built-in one) can see: the documented
// equivalence between what was written and what is read back.
bool HasText(const Runs& runs) {
    return std::any_of(runs.begin(), runs.end(), [](const Run& r) { return r.text.find_first_not_of(" \t\r\n") != std::string::npos; });
}
Runs Collapse(const Runs& runs, bool code, bool keepBlank) {
    struct Unit { char c; const Run* run; };
    std::vector<Unit> units;
    static const Run plain;
    char previous = 0;
    for (const auto& run : runs)
        for (char c : run.text) {
            const bool pair = c == '\n' && previous == '\r';
            previous = c;
            if (pair) continue;
            if (c == '\r') c = '\n';
            if (!code) {
                if (c == '\t') c = ' ';
                if (c == ' ' && (units.empty() || units.back().c == ' ' || units.back().c == '\n')) continue;
                if (c == '\n' && !units.empty() && units.back().c == ' ') units.pop_back();
                if (c == '\n' && std::none_of(units.begin(), units.end(), [](const Unit& u) { return u.c != ' ' && u.c != '\n'; })) continue;
            }
            units.push_back(Unit{c, code ? &plain : &run});
        }
    if (!code && !units.empty() && units.back().c == ' ') units.pop_back();
    while (!units.empty() && units.back().c == '\n') units.pop_back();
    Runs out;
    for (const auto& unit : units) {
        if (out.empty() || out.back().bold != unit.run->bold || out.back().italic != unit.run->italic || out.back().link != unit.run->link)
            out.push_back(Run{{}, unit.run->link, unit.run->bold, unit.run->italic});
        out.back().text += unit.c;
    }
    if (!keepBlank && !HasText(out)) out.clear();
    return out;
}
Document Canonical(const Document& model) {
    Document out;
    for (const auto& source : model.blocks) {
        Block block = source;
        if (block.kind == BlockKind::table) {
            block.runs.clear();
            std::vector<document::Row> rows;
            for (auto& row : block.rows) {
                if (row.empty()) continue;
                for (auto& cell : row) cell = Collapse(cell, false, false);
                rows.push_back(row);
            }
            block.rows = std::move(rows);
            if (block.rows.empty()) continue;
        } else if (block.kind != BlockKind::thematic_break) {
            block.runs = Collapse(block.runs, block.kind == BlockKind::code_block, false);
            if (block.runs.empty()) continue;
        }
        out.blocks.push_back(std::move(block));
    }
    return out;
}
document::TextDocumentOptions ReadOptions() {
    document::TextDocumentOptions options;
    options.extract.maximumSourceBytes = 64u * 1024 * 1024;
    options.extract.maximumTextBytes = 256u * 1024 * 1024;
    options.extract.zip.maximumEntryCompressedBytes = 64u * 1024 * 1024;
    options.extract.zip.maximumTotalExpandedBytes = 512u * 1024 * 1024;
    return options;
}
Document Read(std::span<const std::byte> bytes) {
    auto read = document::ExtractTextDocument(document::TextDocumentFormat::epub, bytes, ReadOptions());
    Check(bool(read), "the EPUB extractor rejected a written book: " + std::string(document::ErrorCode(read.error)));
    Check(read.report.tocHeadings == 0, "the reader borrowed a heading from the navigation");
    return std::move(read.document);
}

// ---- Structural validation, independent of the writer ----
struct Book {
    std::map<std::string, std::string> parts;
    std::vector<std::string> order;
};
bool Token(std::string_view list, std::string_view token) {
    for (std::size_t at = 0; at < list.size();) {
        const auto end = std::min(list.find(' ', at), list.size());
        if (list.substr(at, end - at) == token) return true;
        at = end + 1;
    }
    return false;
}
void Walk(const kit::XmlElement& element, const std::function<void(const kit::XmlElement&)>& visit) {
    visit(element);
    for (const auto& child : element.Children()) Walk(child, visit);
}
std::string Attr(const kit::XmlElement& element, std::string_view name) { return std::string(element.Attribute(name, "").value_or("")); }
std::string Resolve(const std::string& from, std::string_view href) {
    std::string path = from.substr(0, from.rfind('/') + 1);
    while (href.substr(0, 3) == "../") {
        path.pop_back();
        path.resize(path.rfind('/') + 1);
        href.remove_prefix(3);
    }
    return path + std::string(href.substr(0, href.find('#')));
}
Book Validate(std::span<const std::byte> bytes) {
    const auto text = kit::AsText(bytes);
    Check(text.substr(30, 28) == "mimetypeapplication/epub+zip" && text[8] == 0 && text[9] == 0 && text[28] == 0 && text[29] == 0,
        "mimetype is not the stored first member at byte 38");
    kit::ZipReader zip;
    Check(zip.Open(bytes, kit::ZipLimitsFor(bytes.size(), 1ull << 30)) == document::Error::none, "archive does not open");
    Book book;
    for (const auto& member : zip.Members()) {
        auto content = zip.ReadText(member);
        Check(bool(content), "member does not read");
        book.order.push_back(member.name);
        book.parts.emplace(member.name, std::move(content.text));
    }
    std::map<std::string, std::set<std::string>> ids;
    std::map<std::string, kit::XmlTree> trees;
    for (auto& [name, part] : book.parts) {
        if (name == "mimetype" || name.ends_with(".css")) continue;
        std::string xml = part;
        constexpr std::string_view doctype = "<!DOCTYPE html>";
        if (const auto at = xml.find(doctype); at != std::string::npos) xml.erase(at, doctype.size());
        kit::XmlTree tree;
        document::XmlLimits limits;
        limits.maximumNodes = 20'000'000;
        limits.maximumTokenBytes = limits.maximumTextBytes = 1u << 28;
        Check(tree.Parse(xml, limits) == document::Error::none, name + " is not well-formed");
        Walk(tree.Root(), [&](const kit::XmlElement& e) {
            if (const auto id = e.Attribute("id", "")) Check(!id->empty() && ids[name].insert(std::string(*id)).second, "duplicate id in " + name);
        });
        trees.emplace(name, std::move(tree));
    }
    const auto resolves = [&](const std::string& from, const std::string& href) {
        const auto target = Resolve(from, href);
        const auto hash = href.find('#');
        return book.parts.count(target) == 1 && (hash == std::string::npos || ids[target].count(href.substr(hash + 1)) == 1);
    };
    const auto container = trees.at("META-INF/container.xml").Root();
    const std::string package = Attr(container.Child("rootfiles").Child("rootfile"), "full-path");
    Check(package == "EPUB/package.opf" && trees.count(package) == 1, "container does not name the package");
    const auto opf = trees.at(package).Root();
    Check(opf.Is("package", opfNs) && Attr(opf, "version") == "3.0", "package version");
    const auto metadata = opf.Child("metadata", opfNs);
    std::string identifier;
    for (const auto& e : metadata.Children("identifier", dcNs))
        if (Attr(e, "id") == Attr(opf, "unique-identifier")) identifier = e.Text();
    Check(!identifier.empty() && !metadata.Child("title", dcNs).Text().empty() && !metadata.Child("language", dcNs).Text().empty(), "required metadata");
    unsigned modified = 0;
    for (const auto& e : metadata.Children("meta", opfNs)) modified += Attr(e, "property") == "dcterms:modified" ? 1 : 0;
    Check(modified == 1, "dcterms:modified must appear once");
    std::map<std::string, std::string> manifest;
    std::set<std::string> listed;
    std::string nav;
    for (const auto& item : opf.Child("manifest", opfNs).Children("item", opfNs)) {
        const auto path = Resolve(package, Attr(item, "href"));
        Check(book.parts.count(path) == 1 && listed.insert(path).second && manifest.emplace(Attr(item, "id"), path).second, "manifest item");
        const auto type = Attr(item, "media-type");
        Check(type == (path.ends_with(".xhtml") ? "application/xhtml+xml" : path.ends_with(".css") ? "text/css" : "application/x-dtbncx+xml"), "media type");
        if (Token(Attr(item, "properties"), "nav")) { Check(nav.empty(), "one nav"); nav = path; }
    }
    for (const auto& [name, part] : book.parts)
        Check(listed.count(name) == 1 || name == "mimetype" || name == package || name == "META-INF/container.xml", name + " is not in the manifest");
    std::vector<std::string> spine;
    const auto spineElement = opf.Child("spine", opfNs);
    for (const auto& item : spineElement.Children("itemref", opfNs)) {
        Check(manifest.count(Attr(item, "idref")) == 1, "itemref");
        spine.push_back(manifest.at(Attr(item, "idref")));
    }
    Check(!spine.empty() && spine.size() + 3 == listed.size() && std::set<std::string>(spine.begin(), spine.end()).size() == spine.size(), "spine");
    const auto ncxPath = manifest.at(Attr(spineElement, "toc"));

    // Content: only elements with a known place, no nested links, resolvable references.
    static const std::map<std::string, std::set<std::string>, std::less<>> parents{
        {"li", {"ol", "ul"}}, {"tr", {"tbody", "thead"}}, {"td", {"tr"}}, {"th", {"tr"}}, {"tbody", {"table"}}, {"thead", {"table"}},
        {"p", {"body", "blockquote"}}, {"table", {"body"}}, {"pre", {"body"}}, {"hr", {"body"}}, {"blockquote", {"body"}},
        {"ul", {"body", "li"}}, {"ol", {"body", "li", "nav"}}, {"h1", {"body", "nav"}}, {"h2", {"body"}}, {"h3", {"body"}},
        {"h4", {"body"}}, {"h5", {"body"}}, {"h6", {"body"}}, {"code", {"pre"}}, {"br", {}}, {"strong", {}}, {"em", {}}, {"a", {}}, {"span", {}},
        {"html", {""}}, {"head", {"html"}}, {"body", {"html"}}, {"title", {"head"}}, {"link", {"head"}}, {"nav", {"body"}}};
    static const std::set<std::string, std::less<>> structure{"html", "head", "body", "ul", "ol", "table", "tbody", "thead", "tr", "blockquote"};
    for (const auto& [name, tree] : trees) {
        if (!name.ends_with(".xhtml")) continue;
        Check(tree.Root().Is("html", xhtmlNs), name + " is not XHTML");
        Walk(tree.Root(), [&, &name = name](const kit::XmlElement& e) {
            const auto rule = parents.find(e.Name());
            Check(rule != parents.end() && e.Namespace() == xhtmlNs, "unexpected element " + std::string(e.Name()));
            Check(rule->second.empty() || rule->second.count(std::string(e.Parent().Name())) == 1,
                std::string(e.Name()) + " inside " + std::string(e.Parent().Name()));
            if (structure.count(std::string(e.Name())) == 1)
                Check(e.Text().find_first_not_of(" \n") == std::string::npos, "text directly inside " + std::string(e.Name()));
            if (e.Is("title")) Check(!e.Text().empty(), "empty title");
            if (e.Is("a")) {
                for (auto up = e.Parent(); up; up = up.Parent()) Check(!up.Is("a"), "nested link");
                const auto href = Attr(e, "href");
                const bool external = href.find(':') != std::string::npos;
                Check(name == nav ? !external && resolves(name, href) : external, "link target " + href);
                for (const char c : href) Check(static_cast<std::uint8_t>(c) > 0x20 && std::strchr("<>\"\\^`{|}", c) == nullptr, "invalid URL character");
            }
            if (e.Is("link")) Check(resolves(name, Attr(e, "href")), "stylesheet reference");
        });
    }
    // Navigation: the nav list and the NCX agree, follow the spine and reach every chapter start.
    std::vector<std::pair<std::string, std::string>> fromNav, fromNcx;
    Walk(trees.at(nav).Root(), [&](const kit::XmlElement& e) {
        if (e.Is("nav")) Check(e.Attribute("type", opsNs).value_or("") == "toc", "nav type");
        if (e.Is("ol")) Check(!e.Children("li").empty(), "empty nav list");
        if (e.Is("a")) fromNav.emplace_back(Attr(e, "href"), e.Text());
    });
    const auto ncx = trees.at(ncxPath).Root();
    Check(ncx.Is("ncx", ncxNs), "NCX root");
    for (const auto& meta : ncx.Child("head").Children("meta"))
        if (Attr(meta, "name") == "dtb:uid") Check(Attr(meta, "content") == identifier, "dtb:uid differs from the identifier");
    Walk(ncx, [&](const kit::XmlElement& e) {
        if (!e.Is("navPoint")) return;
        fromNcx.emplace_back(Attr(e.Child("content"), "src"), e.Child("navLabel").Child("text").Text());
        Check(Attr(e, "playOrder") == std::to_string(fromNcx.size()), "playOrder");
        Check(resolves(ncxPath, fromNcx.back().first), "NCX target");
    });
    Check(!fromNav.empty() && fromNav == fromNcx, "nav and NCX differ");
    std::size_t at = 0;
    for (const auto& [href, label] : fromNav) {
        Check(!label.empty(), "empty label");
        const auto target = Resolve(nav, href);
        while (at < spine.size() && spine[at] != target) ++at;
        Check(at < spine.size(), "navigation is not in reading order");
    }
    return book;
}
epubw::Result Written(const Document& model, const epubw::Options& options = {}, const epubw::Limits& limits = {}) {
    auto result = epubw::Write(model, options, limits);
    Check(bool(result), "write failed: " + std::string(epubw::ErrorCode(result.error)) + " " + result.option);
    return result;
}
epubw::Result RoundTrip(const Document& model, const epubw::Options& options = {}, const epubw::Limits& limits = {}) {
    auto result = Written(model, options, limits);
    (void)Validate(result.bytes);
    const auto read = Read(result.bytes), expected = Canonical(model);
    Check(Same(read, expected), "round trip changed the document: " + Difference(expected, read));
    return result;
}
std::string Chapter(const Book& book, unsigned number) {
    auto digits = std::to_string(number);
    digits.insert(0, 4 - digits.size(), '0');
    return book.parts.at("EPUB/text/chapter-" + digits + ".xhtml");
}
bool Contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

Document Showcase() {
    Document d;
    d.blocks = {P("Before any heading."), H(1, "One & <Two>"), P("Plain \xc3\xa9\xe4\xb8\xad\xf0\x9f\x98\x80 \"quoted\" ]]> text"),
        Make(BlockKind::paragraph, {Run{"a ", {}, false, false}, Run{"bold", {}, true, false}, Run{" and ", {}, false, false},
            Run{"both", {}, true, true}, Run{" link", "https://example.org/?a=1&b=2#f", false, false},
            Run{" more", "https://example.org/?a=1&b=2#f", true, false}, Run{"\nnext line", {}, false, true}}),
        L(0, false, "bullet"), L(1, true, "first"), L(1, true, "second"), L(2, false, "deep"), L(0, false, "again"), L(0, true, "numbered"),
        H(2, "Section"), Q("First quoted."), Q("Second quoted."), Rule(), C("int main() {\n\treturn 0;  // <&>\n\n}", "c++"), C("\n  leading newline"),
        T({{"a", "b"}, {"1", ""}, {"only"}}), H(3, "Sub"), P("x"), H(1, "Three"), L(2, true, "jumps in"), L(1, false, "back"), L(0, true, "out"), H(6, "Tiny"), P("End.")};
    return d;
}

void Structure() {
    const auto model = Showcase();
    auto result = RoundTrip(model);
    Check(Same(Canonical(model), model), "the showcase must survive exactly");
    Check(result.report.chapters == 3 && result.report.title == "One & <Two>" && result.report.blocks == model.blocks.size(), "report counts");
    Check(result.report.listLevelGaps == 2 && result.report.links == 1 && !result.report.lossy(), "gaps and links");
    auto book = Validate(result.bytes);
    Check(book.order[0] == "mimetype" && book.order[1] == "META-INF/container.xml", "member order");
    Check(Contains(Chapter(book, 1), "<h1 hidden=\"hidden\">Front matter</h1>"), "front matter title");
    Check(Contains(Chapter(book, 2), "<h1 id=\"h1\">One &amp; &lt;Two&gt;</h1>"), "heading markup");
    Check(Contains(Chapter(book, 2), "<li>bullet\n<ol>\n<li>first</li>\n<li>second\n<ul>\n<li>deep</li>\n</ul>\n</li>\n</ol>\n</li>\n<li>again</li>\n</ul>\n\n<ol>\n<li>numbered</li>\n</ol>\n"), "list nesting");
    Check(Contains(Chapter(book, 2), "<blockquote>\n<p>First quoted.</p>\n<p>Second quoted.</p>\n</blockquote>\n<hr/>\n<pre><code class=\"language-c++\">"), "quote, rule and code");
    Check(Contains(Chapter(book, 2), "<a href=\"https://example.org/?a=1&amp;b=2#f\"> link<strong> more</strong></a>"), "neighbouring runs share a link");
    Check(Contains(book.parts.at("EPUB/nav.xhtml"), "<li><a href=\"text/chapter-0002.xhtml#h1\">One &amp; &lt;Two&gt;</a>\n<ol>\n<li><a href=\"text/chapter-0002.xhtml#h2\">Section</a>\n<ol>\n<li><a href=\"text/chapter-0002.xhtml#h3\">Sub</a></li>\n</ol>\n</li>\n</ol>\n</li>\n"), "nav nesting");

    // Chapter splitting.
    for (const unsigned level : {1u, 2u, 3u}) {
        epubw::Options options;
        options.splitLevel = level;
        Check(RoundTrip(model, options).report.chapters == 2 + level, "split level");
        options.tocDepth = 1;
        Check(RoundTrip(model, options).report.tocEntries == 2 + level, "chapters are always listed");
    }
    epubw::Options deep;
    deep.tocDepth = 6;
    Check(RoundTrip(model, deep).report.tocEntries == 6, "full depth");
    Document d;
    d.blocks = {P("No heading at all.")};
    Check(RoundTrip(d).report.title == "Untitled", "untitled book");
    d.blocks = {Rule()};
    (void)RoundTrip(d);
    d.blocks = {H(5, "Low first"), P("x"), H(4, "Higher"), P("y"), H(1, "Top")};
    result = RoundTrip(d);
    Check(result.report.chapters == 2 && result.report.tocEntries == 2, "a leading low heading titles the first file");
    d.blocks = {P("intro"), H(2, "A"), H(2, "B")};
    Check(Contains(Validate(RoundTrip(d).bytes).parts.at("EPUB/nav.xhtml"), "Front matter</a></li>\n<li>"), "front matter is a sibling");
    d.blocks = {H(1, "\xc2\xa0"), P("blank label")};
    Check(Contains(Validate(RoundTrip(d).bytes).parts.at("EPUB/nav.xhtml"), ">Untitled</a>"), "invisible label");
    // Every pair of consecutive list shapes.
    for (unsigned a = 0; a < 18; ++a)
        for (unsigned b = 0; b < 18; ++b)
            for (unsigned c = 0; c < 18; c += 5) {
                d.blocks = {H(1, "L"), L(a / 2, a % 2 != 0, "a"), L(b / 2, b % 2 != 0, "b"), L(c / 2, c % 2 != 0, "c"), P("after")};
                (void)RoundTrip(d);
            }
    // Every pair of block kinds, also without a heading.
    const std::vector<Block> kinds{P("p"), H(1, "h"), H(2, "h2"), L(0, true, "l"), T({{"t"}}), Q("q"), Rule(), C("c")};
    for (const auto& a : kinds)
        for (const auto& b : kinds)
            for (const auto& c : kinds) {
                d.blocks = {a, b, c};
                (void)RoundTrip(d);
            }
}

void Content() {
    // White space: kept in the file, collapsed by readers that do not apply the style sheet.
    Document d;
    d.blocks = {H(1, "W"), P("a  b"), P("\ttab"), P(" lead"), P("x\n y"), P("plain text "), T({{"a  b", "c"}})};
    auto result = RoundTrip(d);
    Check(result.report.preservedWhitespace == 5, "preserved white space count");
    Check(Contains(Chapter(Validate(result.bytes), 1), "<p><span class=\"ws\">a  b</span></p>"), "white space markup");
    // Line ends.
    d.blocks = {P("a\r\nb\rc\nd"), Make(BlockKind::paragraph, {Run{"e\r", {}, false, false}, Run{"\nf", {}, true, false}}), C("x\r\ny\rz")};
    result = RoundTrip(d);
    Check(result.report.carriageReturnsNormalized == 5, "carriage returns");
    Check(Contains(Chapter(Validate(result.bytes), 1), "<p>a<br/>b<br/>c<br/>d</p>\n<p>e<br/><strong>f</strong></p>\n<pre><code>x\ny\nz</code></pre>"), "line breaks");
    // Characters XML cannot carry.
    d.blocks = {P(std::string("a\0b\x01\x0c", 5) + "\xff\xc3"), H(1, "bad\x02")};
    result = Written(d);
    (void)Validate(result.bytes);
    Check(result.report.replacedCharacters == 6 && result.report.lossy(), "replacement count " + std::to_string(result.report.replacedCharacters));
    // Empty blocks.
    d.blocks = {P(""), P(" \n"), H(1, ""), Q("\t"), C("\n"), T({}), T({{}, {}}), L(0, true, "one"), L(0, true, ""), L(0, true, "three"), T({{""}})};
    result = RoundTrip(d);
    Check(result.report.emptyBlocksDropped == 7 && result.report.blocks == 4, "empty blocks");
    Check(Contains(Chapter(Validate(result.bytes), 1), "<li>one</li>\n<li></li>\n<li>three</li>"), "an empty item keeps its number");
    // Code languages.
    d.blocks = {C("a", "x y"), C("b", "a\"<&"), C("c", std::string(300, 'l')), C("d", "\x01")};
    result = Written(d);
    Check(result.report.codeLanguagesDropped == 3 && Contains(Chapter(Validate(result.bytes), 1), "class=\"language-a&quot;&lt;&amp;\""), "code languages");
    // Table headers.
    d.blocks = {T({{"A", "B"}, {"1", "2"}}), T({{"Only"}})};
    epubw::Options options;
    options.tableHeader = true;
    result = RoundTrip(d, options);
    Check(Contains(Chapter(Validate(result.bytes), 1), "<table>\n<thead>\n<tr><th scope=\"col\">A</th><th scope=\"col\">B</th></tr>\n</thead>\n<tbody>\n<tr><td>1</td><td>2</td></tr>\n</tbody>\n</table>"), "table header");

    // Links: {target, written href or "" when dropped}.
    const std::pair<const char*, const char*> links[] = {
        {"http://example.org", "http://example.org"}, {"HTTPS://Example.org/A%20b", "HTTPS://Example.org/A%20b"},
        {"http://u:p@h.example:8080/x?y#z", "http://u:p@h.example:8080/x?y#z"}, {"http://[2001:db8::1]:80/", "http://[2001:db8::1]:80/"},
        {"https://ja.example/\xe6\x97\xa5", "https://ja.example/\xe6\x97\xa5"}, {"mailto:a@b.example", "mailto:a@b.example"},
        {"tel:+123", "tel:+123"}, {"ftp://h/f", "ftp://h/f"},
        {" https://h/a b ", "https://h/a%20b"}, {"https://h/<\"\\^`{|}>", "https://h/%3C%22%5C%5E%60%7B%7C%7D%3E"}, {"https://h/100%", "https://h/100%25"},
        {"https://h/#a#b", "https://h/#a%23b"}, {"https://h/[1]", "https://h/%5B1%5D"}, {"https://h/\xff\n", "https://h/%FF"}, {"https://h/a\nb", "https://h/a%0Ab"},
        {"javascript:alert(1)", ""}, {"JaVaScRiPt:x", ""}, {"data:text/html,x", ""}, {"file:///etc/passwd", ""}, {"#anchor", ""}, {"page.html", ""},
        {"http:", ""}, {"http://", ""}, {"http:///x", ""}, {"http://a b/", ""}, {"http://h:99999/", ""}, {"http://h:x/", ""}, {"http://[::1/", ""},
        {"http://h\"onclick/", ""}, {"mailto:", ""}, {"//h/x", ""}, {"java\nscript:x", ""},
        // Hosts that are not valid in a URL (EPUBCheck RSC-020).
        {"http://127.0.0.1/", "http://127.0.0.1/"}, {"http://a.example./", "http://a.example./"}, {"http://[::]/", "http://[::]/"},
        {"http://[1:2:3:4:5:6:7:8]/", "http://[1:2:3:4:5:6:7:8]/"}, {"http://[::ffff:1.2.3.4]/", "http://[::ffff:1.2.3.4]/"}, {"http://[1::]/", "http://[1::]/"},
        {"http://b\xc3\xbc" "cher.example/", "http://b\xc3\xbc" "cher.example/"}, {"http://\xe6\x97\xa5\xe6\x9c\xac.example/", "http://\xe6\x97\xa5\xe6\x9c\xac.example/"},
        {"http://[:::]/", ""}, {"http://[1:2]/", ""}, {"http://[1::2::3]/", ""}, {"http://[1:2:3:4:5:6:7:8:9]/", ""}, {"http://[1:2:3:4:5:6:7:]/", ""},
        {"http://[::1.2.3]/", ""}, {"http://[]/", ""}, {"http://[12345::]/", ""}, {"http://a..b/", ""}, {"http://./", ""}, {"http://xn--/", ""},
        {"http://1.2.3.999/", ""}, {"http://1.2.3.4.5/", ""}, {"http://h.1/", ""}, {"http://\xe2\x92\x88/", ""}, {"http://a\xef\xbc\x8f" "b/", ""},
        {"http://\xcc\x81" "a/", ""}};
    std::uint64_t kept = 0, escaped = 0, dropped = 0;
    d.blocks.clear();
    std::string expected;
    for (const auto& [target, href] : links) {
        d.blocks.push_back(Make(BlockKind::paragraph, {Run{"t", target, false, false}}));
        if (!*href) { ++dropped; continue; }
        ++kept;
        if (std::strcmp(target, href) != 0) ++escaped;
    }
    result = Written(d);
    Check(result.report.links == kept && result.report.linksEscaped == escaped && result.report.linksDropped == dropped, "link counts");
    kit::XmlTree tree;
    auto page = Chapter(Validate(result.bytes), 1);
    page.erase(page.find("<!DOCTYPE html>"), 15);
    Check(tree.Parse(page) == document::Error::none, "chapter parses");
    const auto paragraphs = tree.Root().Child("body").Children("p");
    Check(paragraphs.size() == std::size(links), "one paragraph per link");
    for (std::size_t i = 0; i < paragraphs.size(); ++i)
        Check(Attr(paragraphs[i].Child("a"), "href") == links[i].second && paragraphs[i].DeepText() == "t", std::string("link ") + links[i].first);
    // A link without text cannot be shown: counted, in a paragraph and in an otherwise empty item or cell.
    d.blocks = {Make(BlockKind::paragraph, {Run{"a", {}, false, false}, Run{"", "https://h/1", false, false}, Run{"", "https://h/1", true, false}, Run{"b", {}, false, false}}),
        Make(BlockKind::list_item, {Run{" ", "https://h/2", false, false}})};
    result = Written(d);
    Check(result.report.linksDropped == 2 && result.report.links == 0 && result.report.lossy(), "links without text are counted");
}

void OptionsAndIdentity() {
    const auto model = Showcase();
    epubw::Options options;
    options.title = "T & \"t\"";
    options.author = "A <a>";
    options.language = "pt-BR";
    options.modified = "2024-02-29T23:59:59Z";
    options.identifier = "urn:isbn:9780000000000";
    auto result = RoundTrip(model, options);
    auto opf = Validate(result.bytes).parts.at("EPUB/package.opf");
    for (const std::string_view part : {"<dc:title>T &amp; \"t\"</dc:title>", "A &lt;a&gt;</dc:creator>", "<dc:language>pt-BR</dc:language>",
             "2024-02-29T23:59:59Z</meta>", "<dc:identifier id=\"pub-id\">urn:isbn:9780000000000</dc:identifier>"})
        Check(Contains(opf, part), "metadata " + std::string(part));
    Check(Contains(Chapter(Validate(result.bytes), 1), "<h1 hidden=\"hidden\">T &amp;"), "a given title names the front matter");
    options.language = "he-IL";
    result = RoundTrip(model, options);
    const auto rtl = Validate(result.bytes);
    Check(result.report.direction == "rtl" && Contains(rtl.parts.at("EPUB/package.opf"), "page-progression-direction=\"rtl\"") && Contains(Chapter(rtl, 1), "dir=\"rtl\""), "right-to-left");
    const auto rejected = [&](std::string_view name, const std::function<void(epubw::Options&)>& change) {
        epubw::Options bad;
        change(bad);
        const auto r = epubw::Write(model, bad);
        Check(r.error == epubw::Error::invalid_options && r.option == name && r.bytes.empty(), "invalid " + std::string(name) + " was admitted");
    };
    for (const char* v : {" ", "a\x01", "\xff", "\xe2\x80\x8b"}) {
        rejected("title", [&](auto& o) { o.title = v; });
        rejected("author", [&](auto& o) { o.author = v; });
        rejected("identifier", [&](auto& o) { o.identifier = v; });
    }
    rejected("title", [](auto& o) { o.title = std::string(1025, 'x'); });
    rejected("identifier", [](auto& o) { o.identifier = "a b"; });
    for (const char* v : {"es-419", "zh-Hant-TW", "zh-cmn-Hans-CN", "de-CH-1996", "sl-rozaj-biske", "en-u-co-phonebk", "de-a-bb-x-y", "x-own", "i-klingon", "sgn-BE-FR", "EN-gb-OED"}) {
        epubw::Options accepted;
        accepted.language = v;
        Check(bool(Written(Document{{P("text")}}, accepted)), std::string("language ") + v);
    }
    for (const char* v : {"", "e", "en_US", "1a", "en-", "-en", "en--US", "toolonglang", "en US", "x",
             "en-a", "en-12", "en-u", "en-x", "en-US-US", "a-b", "i-foo", "en-US-Latn", "en-a-x-b", "de-abcd-efgh"}) rejected("language", [&](auto& o) { o.language = v; });
    for (const char* v : {"", "2024-01-01", "2023-02-29T00:00:00Z", "1900-02-29T00:00:00Z", "2024-13-01T00:00:00Z", "2024-00-01T00:00:00Z", "2024-01-00T00:00:00Z",
             "2024-04-31T00:00:00Z", "2024-01-01T24:00:00Z", "2024-01-01T00:60:00Z", "2024-01-01T00:00:60Z", "2024-01-01T00:00:00+", "0000-01-01T00:00:00Z"})
        rejected("modified", [&](auto& o) { o.modified = v; });
    for (const unsigned v : {0u, 4u}) rejected("split_level", [&](auto& o) { o.splitLevel = v; });
    for (const unsigned v : {0u, 7u}) rejected("toc_depth", [&](auto& o) { o.tocDepth = v; });

    // Identity: the same content gives the same bytes, any change another identifier.
    const auto first = Written(model), second = Written(model);
    Check(first.bytes == second.bytes && first.report.identifier == second.report.identifier, "not deterministic");
    Check(first.report.identifier == "urn:uuid:db1f4b87-682d-8168-a239-04c20093f11c", "pinned identifier: " + first.report.identifier);
    std::set<std::string> seen{first.report.identifier};
    for (std::size_t i = 0; i < model.blocks.size(); ++i) {
        auto changed = model;
        auto& block = changed.blocks[i];
        if (block.kind == BlockKind::table) block.rows[0][0][0].text += "!";
        else if (block.kind == BlockKind::thematic_break) block = P("!");
        else block.runs[0].bold = !block.runs[0].bold;
        Check(seen.insert(Written(changed).report.identifier).second, "identifier ignores a change");
    }
    epubw::Options author;
    author.author = "Someone";
    Check(seen.insert(Written(model, author).report.identifier).second, "identifier ignores the author");
}

void LimitsAtTheirBoundary() {
    const auto model = Showcase();
    const auto fails = [](const Document& d, const epubw::Limits& limits, epubw::Error error) {
        const auto r = epubw::Write(d, {}, limits);
        Check(r.error == error && r.bytes.empty(), "expected " + std::string(epubw::ErrorCode(error)) + ", got " + std::string(epubw::ErrorCode(r.error)));
    };
    const auto whole = Written(model);
    epubw::Limits limits;
    limits.maximumOutputBytes = whole.bytes.size();
    Check(Written(model, {}, limits).bytes == whole.bytes, "exact output limit");
    limits.maximumOutputBytes = whole.bytes.size() - 1;
    fails(model, limits, epubw::Error::output_limit);
    std::uint64_t expanded = 0;
    for (const auto& [name, part] : Validate(whole.bytes).parts) expanded += name == "mimetype" ? 0 : part.size();
    limits = {};
    limits.maximumExpandedBytes = expanded;
    Check(Written(model, {}, limits).bytes == whole.bytes, "exact expanded limit");
    for (std::uint64_t cut = 0; cut < expanded; cut += 13) {
        limits.maximumExpandedBytes = cut;
        fails(model, limits, epubw::Error::expanded_limit);
    }
    limits.maximumExpandedBytes = expanded - 1;
    fails(model, limits, epubw::Error::expanded_limit);
    limits = {};
    limits.maximumBlocks = model.blocks.size();
    (void)Written(model, {}, limits);
    limits.maximumBlocks = model.blocks.size() - 1;
    fails(model, limits, epubw::Error::block_limit);
    // Invalid models.
    fails({}, {}, epubw::Error::empty_document);
    Document d;
    d.blocks = {P(" "), L(0, false, ""), T({{}})};
    fails(d, {}, epubw::Error::empty_document);
    for (const auto& block : {Make(BlockKind::heading, {Run{"x", {}, false, false}}, 0), Make(BlockKind::heading, {Run{"x", {}, false, false}}, 7),
             Make(BlockKind::list_item, {Run{"x", {}, false, false}}, 9), Make(static_cast<BlockKind>(7), {Run{"x", {}, false, false}})}) {
        d.blocks = {P("ok"), block};
        fails(d, {}, epubw::Error::invalid_document);
    }
    // More chapters than files: neighbours share one, every heading stays listed.
    d.blocks.clear();
    for (int i = 0; i < 25; ++i) {
        d.blocks.push_back(H(1, "C" + std::to_string(i)));
        d.blocks.push_back(P("text"));
    }
    limits = {};
    limits.maximumChapters = 25;
    Check(RoundTrip(d, {}, limits).report.chapters == 25, "chapter limit");
    limits.maximumChapters = 24;
    auto result = RoundTrip(d, {}, limits);
    Check(result.report.chapters == 13 && result.report.chaptersMerged == 12 && result.report.tocEntries == 25, "merged chapters");
    d.blocks.clear();
    for (int i = 0; i < 7000; ++i) d.blocks.push_back(H(1, "C" + std::to_string(i)));
    result = RoundTrip(d);
    Check(result.report.chapters <= 3072 && result.report.tocEntries == 7000, "many chapters");
    // Oversized chapters continue at a block boundary, never inside a list or a quotation.
    d.blocks = {H(1, "Big")};
    for (int i = 0; i < 40; ++i) {
        d.blocks.push_back(P(std::string(100, 'p')));
        d.blocks.push_back(Q(std::string(100, 'q')));
        d.blocks.push_back(Q("tail"));
        d.blocks.push_back(L(0, true, std::string(100, 'l')));
        d.blocks.push_back(L(1, true, "tail"));
    }
    limits = {};
    limits.softChapterBytes = 150;
    result = RoundTrip(d, {}, limits);
    Check(result.report.chapterContinuations + 1 == result.report.chapters && result.report.chapters > 40 && result.report.tocEntries == 1, "continuations");
    for (unsigned i = 1; i <= result.report.chapters; ++i) {
        const auto page = Chapter(Validate(result.bytes), i);
        Check(!Contains(page, "<body>\n<blockquote>\n<p>tail"), "quotation was split");
        if (i % 10 == 0) break;
    }
    // Table of contents bound: chapters are always listed.
    d.blocks = {H(1, "A"), H(2, "B"), H(2, "C"), H(1, "D"), H(2, "E")};
    limits = {};
    limits.maximumTocEntries = 2;
    result = RoundTrip(d, {}, limits);
    Check(result.report.tocEntries == 3 && result.report.tocEntriesOmitted == 2, "omitted entries");
    // Long headings are clipped in labels only, at a character boundary.
    for (std::size_t pad = 0; pad < 4; ++pad) {
        std::string heading(pad, 'a');
        while (heading.size() < 3000) heading += "\xf0\x9f\x98\x80";
        d.blocks = {H(1, heading)};
        result = RoundTrip(d);
        Check(result.report.labelsClipped != 0 && result.report.title.size() <= 1003 && result.report.replacedCharacters == 0
            && kit::EscapeXmlText(result.report.title), "clipped label");
    }
}

std::uint32_t Next(std::uint32_t& seed) { return seed = seed * 1664525u + 1013904223u, (seed >> 8); }
std::string Words(std::uint32_t& seed, bool wild) {
    static const char* const clean[] = {"alpha", " beta ", "\n", "<b>", "&amp;", "]]>", "\xc3\xa9", " ", "x", "\xf0\x9f\x98\x80", "\xc2\xa0", "\"q\"", "--"};
    static const char* const dirty[] = {"\t", "  ", "\r", "\r\n", "\n\n ", "\n"};
    std::string out;
    for (auto n = Next(seed) % 6; n > 0; --n)
        out += wild && Next(seed) % 3 == 0 ? dirty[Next(seed) % std::size(dirty)] : clean[Next(seed) % std::size(clean)];
    return out;
}
Runs RandomRuns(std::uint32_t& seed, bool wild) {
    static const char* const targets[] = {"", "", "", "http://a.example/", "https://b.example/?x=1&y=2", "mailto:c@d.example"};
    Runs runs;
    for (auto n = Next(seed) % 5; n > 0; --n)
        runs.push_back(Run{Words(seed, wild), targets[Next(seed) % std::size(targets)], Next(seed) % 3 == 0, Next(seed) % 3 == 0});
    return runs;
}
Document RandomDocument(std::uint32_t& seed) {
    Document d;
    for (auto n = 1 + Next(seed) % 14; n > 0; --n) {
        const auto kind = static_cast<BlockKind>(Next(seed) % 7);
        Block block = Make(kind, {}, kind == BlockKind::heading ? 1 + Next(seed) % 6 : kind == BlockKind::list_item ? Next(seed) % 9 : 0,
            kind == BlockKind::list_item && Next(seed) % 2 == 0);
        if (kind == BlockKind::table) {
            for (auto r = Next(seed) % 4; r > 0; --r) {
                block.rows.emplace_back();
                for (auto c = Next(seed) % 4; c > 0; --c) block.rows.back().push_back(RandomRuns(seed, true));
            }
        } else if (kind != BlockKind::thematic_break) {
            block.runs = RandomRuns(seed, true);
            if (kind == BlockKind::code_block && Next(seed) % 2 == 0) block.language = "sh";
        }
        d.blocks.push_back(std::move(block));
    }
    return d;
}
void RandomModels() {
    std::uint32_t seed = 20261222;
    unsigned written = 0;
    for (int round = 0; round < 3000; ++round) {
        const auto model = RandomDocument(seed);
        epubw::Options options;
        options.splitLevel = 1 + Next(seed) % 3;
        options.tocDepth = 1 + Next(seed) % 6;
        options.tableHeader = Next(seed) % 2 == 0;
        epubw::Limits limits;
        if (Next(seed) % 2 == 0) limits.softChapterBytes = Next(seed) % 400;
        const auto probe = epubw::Write(model, options, limits);
        if (probe.error == epubw::Error::empty_document) { Check(Canonical(model).blocks.empty(), "a document with content was called empty"); continue; }
        ++written;
        (void)RoundTrip(model, options, limits);
        // The stable part of the format: what was read back writes and reads back unchanged.
        const auto once = Read(probe.bytes);
        if (round % 4 == 0) Check(Same(Read(Written(once, options).bytes), once), "the second trip changed the document");
    }
    Check(written > 2500, "too few random documents had content");
    // Damaged models: arbitrary bytes in every string must give a valid book or a typed failure.
    for (int round = 0; round < 3000; ++round) {
        auto model = RandomDocument(seed);
        for (auto& block : model.blocks) {
            const auto damage = [&](std::string& text) {
                for (auto n = Next(seed) % 4; n > 0 && !text.empty(); --n) text[Next(seed) % text.size()] = static_cast<char>(Next(seed) & 0xff);
            };
            for (auto& run : block.runs) { damage(run.text); damage(run.link); }
            for (auto& row : block.rows)
                for (auto& cell : row)
                    for (auto& run : cell) { damage(run.text); damage(run.link); }
            damage(block.language);
            if (Next(seed) % 40 == 0) block.level = static_cast<std::uint8_t>(Next(seed));
        }
        const auto result = epubw::Write(model);
        if (result) { (void)Validate(result.bytes); (void)Read(result.bytes); }
        else Check(result.bytes.empty() && (result.error == epubw::Error::empty_document || result.error == epubw::Error::invalid_document), "damaged model failure");
    }
}

// The built-in readers and writers as the converter registers them, reduced to what the routes need.
registry::Registry Routes() {
    registry::Registry target;
    const auto add = [&](std::string id, std::string family, std::string extension, std::string media) {
        registry::FormatInfo info;
        info.id = id; info.name = id; info.family = std::move(family); info.extensions = {std::move(extension)}; info.mediaType = std::move(media);
        target.addFormat(std::move(info));
    };
    add("epub", "ebook", "epub", "application/epub+zip");
    add("lines", "document", "lines", "text/plain");
    registry::Decoder decoder;
    decoder.format = "epub"; decoder.model = std::string(registry::kind::document);
    decoder.run = [](registry::Bytes source, const registry::Options&, const registry::Limits&) {
        auto read = document::ExtractTextDocument(document::TextDocumentFormat::epub, source, ReadOptions());
        if (!read) return registry::DecodeFailure(std::string(document::ErrorCode(read.error)), std::string(document::ErrorMessage(read.error)));
        registry::Decoded result;
        result.model = registry::MakeModel(registry::kind::document, std::move(read.document));
        return result;
    };
    target.addDecoder(decoder);
    decoder.format = "lines";
    decoder.run = [](registry::Bytes source, const registry::Options&, const registry::Limits&) {
        Document d;
        std::string line;
        for (const char c : kit::AsText(source)) {
            if (c != '\n') { line += c; continue; }
            d.blocks.push_back(line.starts_with("# ") ? H(1, line.substr(2)) : P(line));
            line.clear();
        }
        registry::Decoded result;
        result.model = registry::MakeModel(registry::kind::document, std::move(d));
        return result;
    };
    target.addDecoder(decoder);
    arken_fmt_epubw_register(target);
    return target;
}
void RegistryRoute() {
    const auto target = Routes();
    Check(target.formats().size() == 2 && target.encoders().size() == 1 && target.samples().size() == 1, "registration");
    Check(target.encoders()[0].format == "epub" && target.encoders()[0].options.size() == 8, "encoder");
    for (const auto& sample : target.samples()) {
        (void)Validate(sample.bytes);
        const auto once = target.convert("epub", "epub", sample.bytes);
        Check(bool(once) && once.route == "decode:document:encode" && once.mediaType == "application/epub+zip" && !once.lossy, "sample route");
        Check(once.bytes == sample.bytes, "the sample is a fixed point of the writer");
        for (const auto& [name, value] : std::map<std::string, std::string>{{"title", "Other"}, {"author", "A"}, {"language", "de"}, {"identifier", "urn:x:1"},
                 {"modified", "2025-01-01T00:00:00Z"}, {"split_level", "2"}, {"toc_depth", "1"}, {"table_header", "true"}}) {
            registry::Options options;
            options.set(name, value);
            const auto other = target.convert("epub", "epub", sample.bytes, options);
            Check(bool(other), "option " + name);
            (void)Validate(other.bytes);
            Check(Same(Read(other.bytes), Read(sample.bytes)), "option changed the text");
        }
        for (const auto& [name, value] : std::map<std::string, std::string>{{"title", ""}, {"author", "\x01"}, {"language", "??"}, {"identifier", ""},
                 {"modified", "now"}, {"split_level", "4"}, {"toc_depth", "0"}, {"table_header", "yes"}, {"unknown", "1"}}) {
            registry::Options options;
            options.set(name, value);
            const auto other = target.convert("epub", "epub", sample.bytes, options);
            Check(!other && other.failure->code == "invalid_options" && Contains(other.failure->message, name), "invalid option " + name);
        }
        // Truncation and mutation of the container: typed failure or a valid book.
        for (std::size_t cut = 0; cut < sample.bytes.size(); cut += 3)
            Check(!target.convert("epub", "epub", std::span(sample.bytes).first(cut)), "a truncated book was admitted");
        std::uint32_t seed = 7;
        for (int round = 0; round < 2000; ++round) {
            auto bytes = sample.bytes;
            for (int i = 0; i < 1 + round % 3; ++i) bytes[Next(seed) % bytes.size()] = static_cast<std::byte>(Next(seed) & 0xff);
            const auto other = target.convert("epub", "epub", bytes);
            if (other) (void)Validate(other.bytes);
            else Check(!other.failure->code.empty(), "untyped failure");
        }
    }
    const std::string source = "# Title\nBody\n# Next\nMore\n";
    const auto made = target.convert("lines", "epub", kit::AsBytes(source));
    Check(bool(made) && Read(made.bytes).blocks.size() == 4, "other source");
    const std::string blank = "\n\n";
    const auto empty = target.convert("lines", "epub", kit::AsBytes(blank));
    Check(!empty && empty.failure->code == "empty_document", "empty document");
    registry::Limits limits;
    limits.maximumOutputBytes = 1000;
    const auto small = target.convert("lines", "epub", kit::AsBytes(source), {}, limits);
    Check(!small && small.failure->code == "output_limit", "output limit");
    const auto wrong = target.encoders()[0].run(registry::Model{"table", nullptr}, {}, {});
    Check(!wrong && wrong.failure->code == "invalid_model", "wrong model");
}

void Save(const std::string& path, std::span<const std::byte> bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("cannot write " + path);
}
// --emit <directory>: books for the Python oracle.
void Emit(const std::string& directory) {
    Save(directory + "/showcase.epub", Written(Showcase()).bytes);
    epubw::Options options;
    options.title = "Livre & <titre>"; options.author = "\xd7\x90 B"; options.language = "he"; options.splitLevel = 3; options.tocDepth = 6; options.tableHeader = true;
    Save(directory + "/options.epub", Written(Showcase(), options).bytes);
    std::uint32_t seed = 99;
    for (int i = 0; i < 200; ++i) {
        epubw::Limits limits;
        if (i % 2 == 0) limits.softChapterBytes = 200;
        const auto result = epubw::Write(RandomDocument(seed), {}, limits);
        if (result) Save(directory + "/random-" + std::to_string(i) + ".epub", result.bytes);
    }
}
// --corpus <output directory> <files...>: real documents through the built-in readers.
int Corpus(int argc, char** argv) {
    const std::string directory = argv[2];
    unsigned read = 0, exact = 0, rejected = 0, empty = 0;
    std::map<std::string, std::uint64_t> totals;
    for (int i = 3; i < argc; ++i) {
        const std::string path = argv[i];
        std::ifstream in(path, std::ios::binary);
        const std::string content((std::istreambuf_iterator<char>(in)), {});
        const auto bytes = kit::AsBytes(content);
        const auto extension = path.substr(path.rfind('.') + 1);
        Document model;
        bool ok = false;
        if (extension == "docx" || extension == "rtf") {
            document::ExtractOptions options = ReadOptions().extract;
            auto r = extension == "docx" ? document::ExtractDocx(bytes, options) : document::ExtractRtf(bytes, options);
            ok = bool(r);
            model = std::move(r.document);
        } else {
            const auto format = extension == "pptx" ? document::TextDocumentFormat::pptx : extension == "odt" ? document::TextDocumentFormat::odt
                : extension == "odp" ? document::TextDocumentFormat::odp : document::TextDocumentFormat::epub;
            auto r = document::ExtractTextDocument(format, bytes, ReadOptions());
            ok = bool(r);
            model = std::move(r.document);
        }
        if (!ok) { ++rejected; continue; }
        ++read;
        const auto result = epubw::Write(model);
        if (result.error == epubw::Error::empty_document) { ++empty; continue; }
        if (!result) { std::fprintf(stderr, "%s: %s\n", path.c_str(), std::string(epubw::ErrorCode(result.error)).c_str()); return 1; }
        try {
            (void)Validate(result.bytes);
            // Targets the book cannot carry as authored are the reported difference.
            auto expected = Canonical(model);
            const auto again = Read(result.bytes);
            if (result.report.lossy()) {
                const auto plain = [](Document d) {
                    for (auto& block : d.blocks) {
                        for (auto& run : block.runs) run.link.clear();
                        for (auto& row : block.rows)
                            for (auto& cell : row)
                                for (auto& run : cell) run.link.clear();
                    }
                    return Canonical(d);
                };
                Check(Same(plain(again), plain(expected)), "text changed: " + Difference(plain(expected), plain(again)));
            } else {
                Check(Same(again, expected), "document changed: " + Difference(expected, again));
            }
            if (Same(again, model)) ++exact;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s: %s\n", path.c_str(), e.what());
            return 1;
        }
        const auto& r = result.report;
        totals["chapters"] += r.chapters; totals["blocks"] += r.blocks; totals["links"] += r.links; totals["links_escaped"] += r.linksEscaped;
        totals["links_dropped"] += r.linksDropped; totals["replaced"] += r.replacedCharacters; totals["gaps"] += r.listLevelGaps;
        totals["continuations"] += r.chapterContinuations; totals["empty_blocks_dropped"] += r.emptyBlocksDropped; totals["bytes"] += result.bytes.size();
        Save(directory + "/" + std::to_string(i) + ".epub", result.bytes);
    }
    std::printf("read %u, rejected by the reader %u, without text %u, exactly equal %u\n", read, rejected, empty, exact);
    for (const auto& [name, value] : totals) std::printf("%s %llu\n", name.c_str(), static_cast<unsigned long long>(value));
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::string_view(argv[1]) == "--version") {
        std::printf("%s\n", std::string(epubw::revision).c_str());
        return 0;
    }
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--emit") { Emit(argv[2]); return 0; }
        if (argc > 3 && std::string_view(argv[1]) == "--corpus") return Corpus(argc, argv);
        Structure();
        Content();
        OptionsAndIdentity();
        LimitsAtTheirBoundary();
        RandomModels();
        RegistryRoute();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAILED after %u checks: %s\n", checks, e.what());
        return 1;
    }
    std::printf("%u checks passed\n", checks);
    return 0;
}
