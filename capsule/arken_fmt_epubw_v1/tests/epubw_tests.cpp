#include "arken_fmt_epubw_v1/epubw.hpp"
#include "arken_document_extraction_v1/kit.hpp"
#include "arken_document_extraction_v1/text_documents.hpp"
#include "../src/sha256.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <new>
#include <set>
#include <stdexcept>

// Without arguments: every check. --write DIR: fixtures for tests/epubw_oracle.py.
// --convert docx|rtf|pptx|odt|odp|epub IN OUT [name=value...]: corpus driver; converts through
// the registry, re-reads the book and compares the models.

namespace {
long allocationsLeft = -1; // Negative: never fail.
std::size_t allocatedBytes = 0; // Total ever requested.
void* Allocate(std::size_t size) {
    if (allocationsLeft == 0) throw std::bad_alloc();
    if (allocationsLeft > 0) --allocationsLeft;
    allocatedBytes += size;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
}
void* operator new(std::size_t size) { return Allocate(size); }
void* operator new[](std::size_t size) { return Allocate(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { try { return Allocate(size); } catch (...) { return nullptr; } }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { try { return Allocate(size); } catch (...) { return nullptr; } }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {
namespace epubw = arken::fmt::epubw;
namespace registry = arken::file_conversion::v1::registry;
namespace model = arken::document::v1;
namespace kit = model::kit;
using Kind = model::BlockKind;
using model::Block;
using model::Document;
using model::Run;
using Runs = std::vector<Run>;

unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}

// ---- Building models ----
Block Make(Kind kind, Runs runs = {}, int level = 0, bool ordered = false) {
    Block block;
    block.kind = kind;
    block.runs = std::move(runs);
    block.level = static_cast<std::uint8_t>(level);
    block.ordered = ordered;
    return block;
}
Run R(std::string text, bool bold = false, bool italic = false, std::string link = {}) { return Run{std::move(text), std::move(link), bold, italic}; }
Block P(std::string text) { return Make(Kind::paragraph, {R(std::move(text))}); }
Block H(int level, std::string text) { return Make(Kind::heading, {R(std::move(text))}, level); }
Block L(int level, std::string text, bool ordered = false) { return Make(Kind::list_item, {R(std::move(text))}, level, ordered); }
Block Q(std::string text) { return Make(Kind::block_quote, {R(std::move(text))}); }
Block Code(std::string text, std::string language = {}) {
    auto block = Make(Kind::code_block, {R(std::move(text))});
    block.language = std::move(language);
    return block;
}
Block T(std::vector<std::vector<std::string>> rows) {
    auto block = Make(Kind::table);
    for (auto& row : rows) {
        block.rows.emplace_back();
        for (auto& cell : row) block.rows.back().push_back(cell.empty() ? Runs{} : Runs{R(std::move(cell))});
    }
    return block;
}

// ---- What the built-in extractor must return for a model ----
bool Space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
bool HasText(const Runs& runs) {
    for (const auto& run : runs)
        for (const char c : run.text)
            if (!Space(c) && c != '\n') return true;
    return false;
}
bool KeptLink(std::string link) {
    for (auto& c : link) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return link.starts_with("http://") || link.starts_with("https://") || link.starts_with("mailto:");
}
// HTML white space rules: runs of blanks collapse, blanks at the ends of lines and leading or trailing breaks vanish.
Runs Collapse(const Runs& runs) {
    Runs out;
    bool lastSpace = false;
    const auto put = [&](char c, const Run& f) {
        const auto link = KeptLink(f.link) ? f.link : std::string();
        if (out.empty() || out.back().bold != f.bold || out.back().italic != f.italic || out.back().link != link)
            out.push_back(Run{{}, link, f.bold, f.italic});
        out.back().text.push_back(c);
    };
    const auto trim = [&](char c) {
        while (!out.empty() && out.back().text.back() == c) {
            out.back().text.pop_back();
            if (out.back().text.empty()) out.pop_back();
            if (c == ' ') return;
        }
    };
    for (const auto& run : runs)
        for (const char c : run.text) {
            if (Space(c)) {
                if (!lastSpace && !out.empty() && out.back().text.back() != '\n') { put(' ', run); lastSpace = true; }
            } else if (c == '\n') {
                if (lastSpace) trim(' ');
                lastSpace = false;
                if (!out.empty()) put('\n', run);
            } else {
                put(c, run);
                lastSpace = false;
            }
        }
    if (lastSpace) trim(' ');
    trim('\n');
    return out;
}
Document Expected(const Document& source) {
    Document out;
    for (const auto& block : source.blocks) {
        Block b;
        b.kind = block.kind;
        if (block.kind == Kind::table) {
            for (const auto& row : block.rows) {
                if (row.empty()) continue;
                b.rows.emplace_back();
                for (const auto& cell : row) b.rows.back().push_back(Collapse(cell));
            }
            if (b.rows.empty()) continue;
        } else if (block.kind != Kind::thematic_break) {
            if (!HasText(block.runs)) continue;
            if (block.kind == Kind::code_block) {
                std::string text;
                for (const auto& run : block.runs) text += run.text;
                while (text.back() == '\n') text.pop_back();
                b.runs = {R(text)};
                b.language = block.language;
            } else {
                b.runs = Collapse(block.runs);
            }
            if (block.kind == Kind::heading) b.level = std::clamp<std::uint8_t>(block.level, 1, 6);
            if (block.kind == Kind::list_item) { b.level = std::min<std::uint8_t>(block.level, 8); b.ordered = block.ordered; }
        }
        out.blocks.push_back(std::move(b));
    }
    return out;
}
bool Same(const Runs& a, const Runs& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Run& x, const Run& y) {
        return x.text == y.text && x.link == y.link && x.bold == y.bold && x.italic == y.italic;
    });
}
std::string Difference(const Document& expected, const Document& actual) {
    for (std::size_t i = 0; i < std::min(expected.blocks.size(), actual.blocks.size()); ++i) {
        const auto &x = expected.blocks[i], &y = actual.blocks[i];
        const bool rows = std::equal(x.rows.begin(), x.rows.end(), y.rows.begin(), y.rows.end(), [](const auto& r, const auto& s) {
            return std::equal(r.begin(), r.end(), s.begin(), s.end(), Same);
        });
        if (x.kind != y.kind || x.level != y.level || x.ordered != y.ordered || x.language != y.language || !rows || !Same(x.runs, y.runs))
            return "block " + std::to_string(i) + " differs (kind " + std::to_string(int(x.kind)) + "/" + std::to_string(int(y.kind)) + ")";
    }
    if (expected.blocks.size() != actual.blocks.size())
        return std::to_string(expected.blocks.size()) + " blocks became " + std::to_string(actual.blocks.size());
    return {};
}
model::TextDocumentExtractResult Read(std::span<const std::byte> bytes) {
    model::TextDocumentOptions options;
    options.extract.maximumSourceBytes = 256ull << 20;
    options.extract.maximumTextBytes = 256ull << 20;
    options.extract.zip = kit::ZipLimitsFor(256ull << 20, 512ull << 20);
    return model::ExtractTextDocument(model::TextDocumentFormat::epub, bytes, options);
}
void RoundTrip(const Document& source, const epubw::Options& options, const std::string& what) {
    const auto encoded = epubw::Encode(source, options);
    Check(bool(encoded), what + ": " + std::string(epubw::ErrorCode(encoded.error)));
    const auto read = Read(encoded.bytes);
    Check(bool(read), what + ": re-read failed: " + std::string(model::ErrorCode(read.error)));
    const auto difference = Difference(Expected(source), read.document);
    Check(difference.empty(), what + ": " + difference);
    Check(read.report.chapters == encoded.report.chapters && read.report.tocHeadings == 0, what + ": chapter count");
    Check(epubw::Encode(source, options).bytes == encoded.bytes, what + ": not deterministic");
}
std::string Part(const std::vector<std::byte>& epub, std::string_view name) {
    kit::ZipReader zip;
    Check(zip.Open(epub, kit::ZipLimitsFor(256ull << 20, 512ull << 20)) == model::Error::none, "output is not a ZIP archive");
    const auto* member = zip.Find(name);
    Check(member != nullptr, "missing member " + std::string(name));
    auto text = zip.ReadText(*member);
    Check(bool(text), "unreadable member");
    return text.text;
}
bool Has(const std::string& text, std::string_view piece) { return text.find(piece) != std::string::npos; }
void Contains(const std::string& text, std::string_view piece) { Check(Has(text, piece), "missing \"" + std::string(piece) + "\" in: " + text.substr(0, 3000)); }

// ---- Fixtures shared with the Python oracle ----
struct Fixture {
    std::string name;
    Document document;
    epubw::Options options;
};
std::vector<Fixture> Fixtures() {
    std::vector<Fixture> all;
    {
        Document d;
        d.blocks = {P("Front matter before any heading."), H(1, "Chapter & <one>"),
            Make(Kind::paragraph, {R("Plain "), R("bold", true), R(" "), R("both", true, true), R(" & "), R("site", false, true, "https://example.org/a?b=1&c=2"),
                R(" mail", false, false, "mailto:a@example.org")}),
            H(2, "Section 1.1"), P("Line one\nline two\n\nafter a gap"), H(3, "Deep"), H(4, "Deeper than the contents"), P("text"), H(2, "Section 1.2"),
            H(1, "Chapter two"), L(0, "one", true), L(1, "nested bullet"), L(2, "third level", true), L(1, "back"), L(0, "two", true), L(0, "bullet"),
            P("between"), L(3, "starts deep"), L(0, "then shallow"), L(8, "deepest", true),
            H(1, "Chapter three"), Q("Quote one"), Q("Quote two\nsecond line"), P("x"), Q("Another"), Code("int main() {\n\treturn 0; // <&>\n}\n", "c++"),
            Code("\n\n  leading breaks and  spaces"), Make(Kind::thematic_break), T({{"a", "b"}, {"1", ""}, {"ragged"}, {"x\ny", "2", "3"}}),
            P("tab\there  two spaces trailing "), P("\xc3\xa9 \xe6\xbc\xa2\xe5\xad\x97 \xf0\x9f\x98\x80 \xc2\xa0nbsp")};
        epubw::Options o;
        o.title = "Everything & \"more\"";
        o.author = "Ada Lovelace; Charles <Babbage>";
        o.language = "en-GB";
        o.modified = "2024-02-29T23:59:59Z";
        all.push_back({"everything", d, o});
        o.splitLevel = 3;
        o.tocDepth = 6;
        o.tableHeader = true;
        all.push_back({"everything-split3", d, o});
        o.splitLevel = 2;
        o.tocDepth = 1;
        all.push_back({"everything-toc1", std::move(d), o});
    }
    all.push_back({"no-heading", Document{{P("Only a paragraph."), T({{"1"}})}}, {}});
    all.push_back({"only-rule", Document{{Make(Kind::thematic_break)}}, {}});
    all.push_back({"levels-out-of-order", Document{{H(3, "three"), H(2, "two"), H(1, "one"), H(3, "three again"), H(2, "two again"), H(6, "six"), H(1, "last")}}, {}});
    {
        epubw::Options o;
        o.language = "ar";
        all.push_back({"right-to-left", Document{{H(1, "\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7"), P("\xd8\xb9\xd8\xa7\xd9\x84\xd9\x85")}}, o});
    }
    {
        Document d;
        for (int i = 0; i < 2100; ++i) { d.blocks.push_back(H(1, "Chapter " + std::to_string(i))); d.blocks.push_back(P("Body " + std::to_string(i))); }
        all.push_back({"many-chapters", std::move(d), {}});
    }
    {
        Document d;
        d.blocks.push_back(P("No headings at all, but long."));
        for (int i = 0; i < 6000; ++i) d.blocks.push_back(i % 7 ? P("Paragraph " + std::to_string(i) + std::string(200, 'x')) : L(i % 3, "item"));
        all.push_back({"long-chapter", std::move(d), {}});
    }
    {
        Document d;
        d.blocks = {H(1, std::string(5000, 'w')), H(1, "\xc2\xa0"), P("Links: relative and script"), Make(Kind::paragraph, {R("rel", false, false, "chapter.html"),
            R("js", false, false, "javascript:alert(1)"), R("spaces", false, false, "http://example.org/a b[1]{2}#x#y"), R("ftp", false, false, "ftp://example.org/f")})};
        all.push_back({"labels-and-links", std::move(d), {}});
    }
    return all;
}

// ---- Checks ----
void Hashing() {
    const auto hex = [](std::string_view text) {
        epubw::detail::Sha256 hash;
        for (std::size_t i = 0; i < text.size(); i += 7) hash.update(kit::AsBytes(text.substr(i, 7)));
        std::string out;
        for (const auto b : hash.finish()) { char piece[3]; std::snprintf(piece, sizeof piece, "%02x", b); out += piece; }
        return out;
    };
    Check(hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "SHA-256 of nothing");
    Check(hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 of abc");
    Check(hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", "SHA-256 of 56 bytes");
}
void Exact() {
    const auto fixtures = Fixtures();
    for (const auto& f : fixtures) if (f.name != "labels-and-links") RoundTrip(f.document, f.options, f.name);

    const auto& everything = fixtures[0];
    const auto encoded = epubw::Encode(everything.document, everything.options);
    const auto& r = encoded.report;
    Check(r.chapters == 4 && r.headings == 7 && r.tocEntries == 7 && r.listItems == 9 && r.tables == 1 && r.quotes == 3 && r.codeBlocks == 2 && r.breaks == 1
        && r.links == 2 && r.listLevelsBridged == 10 && r.whitespaceRuns == 3 && !r.lossy(), "report of the full fixture");
    const std::string head(reinterpret_cast<const char*>(encoded.bytes.data()), 58);
    Check(head.substr(0, 4) == "PK\x03\x04" && head.substr(30) == "mimetypeapplication/epub+zip", "mimetype is not first and stored");
    const auto opf = Part(encoded.bytes, "EPUB/package.opf");
    for (const auto piece : {"<dc:title>Everything &amp; &quot;more&quot;</dc:title>", "<dc:creator id=\"creator-2\">Charles &lt;Babbage&gt;</dc:creator>", "<dc:language>en-GB</dc:language>",
             "<meta property=\"dcterms:modified\">2024-02-29T23:59:59Z</meta>", "<itemref idref=\"chapter-0004\"/>", "<spine toc=\"ncx\">"})
        Contains(opf, piece);
    const auto one = Part(encoded.bytes, "EPUB/chapter-0002.xhtml");
    Contains(one, "<h1 id=\"heading-1\">Chapter &amp; &lt;one&gt;</h1>\n<p>Plain <strong>bold</strong> <strong><em>both</em></strong> &amp; "
        "<a href=\"https://example.org/a?b=1&amp;c=2\"><em>site</em></a><a href=\"mailto:a@example.org\"> mail</a></p>");
    Contains(one, "<p>Line one<br/>line two<br/><br/>after a gap</p>");
    Contains(Part(encoded.bytes, "EPUB/chapter-0001.xhtml"), "<h1 hidden=\"hidden\">Everything &amp; &quot;more&quot;</h1>\n<p>Front matter");
    const auto two = Part(encoded.bytes, "EPUB/chapter-0003.xhtml");
    Contains(two, "<ol>\n<li>one<ul>\n<li>nested bullet<ol>\n<li>third level</li>\n</ol>\n</li>\n<li>back</li>\n</ul>\n</li>\n<li>two</li>\n</ol>\n<ul>\n<li>bullet</li>\n</ul>\n<p>between</p>");
    const auto three = Part(encoded.bytes, "EPUB/chapter-0004.xhtml");
    Contains(three, "<blockquote>\n<p>Quote one</p>\n<p>Quote two<br/>second line</p>\n</blockquote>\n<p>x</p>");
    Contains(three, "<pre><code class=\"language-c++\">int main() {\n\treturn 0; // &lt;&amp;&gt;\n}\n</code></pre>");
    Contains(three, "<pre><code><span></span>\n\n  leading breaks and  spaces</code></pre>");
    Contains(three, "<tr><td>1</td><td></td></tr>\n<tr><td>ragged</td></tr>");
    Contains(three, "tab<span class=\"ws\">\t</span>here<span class=\"ws\">  </span>two spaces trailing<span class=\"ws\"> </span></p>");
    const auto nav = Part(encoded.bytes, "EPUB/nav.xhtml");
    Contains(nav, "<ol>\n<li><a href=\"chapter-0001.xhtml\">Everything &amp; &quot;more&quot;</a></li>\n<li><a href=\"chapter-0002.xhtml\">Chapter &amp; &lt;one&gt;</a>\n<ol>\n"
        "<li><a href=\"chapter-0002.xhtml#heading-2\">Section 1.1</a>\n<ol>\n<li><a href=\"chapter-0002.xhtml#heading-3\">Deep</a></li>\n</ol>\n</li>\n");
    Contains(Part(encoded.bytes, "EPUB/toc.ncx"), "<navPoint id=\"point-7\" playOrder=\"7\"><navLabel><text>Chapter three</text></navLabel><content src=\"chapter-0004.xhtml\"/></navPoint>");
    const auto split = epubw::Encode(fixtures[1].document, fixtures[1].options);
    Check(split.report.chapters == 7 && split.report.tocEntries == 8, "split level 3");
    Contains(Part(split.bytes, "EPUB/chapter-0007.xhtml"), "<thead>\n<tr><th scope=\"col\">a</th><th scope=\"col\">b</th></tr>\n</thead>\n<tbody>\n");

    // An item added where the depth jumps does not use up a number of an ordered list.
    const auto jump = epubw::Encode(Document{{L(2, "deep", true), L(1, "middle", true), L(0, "first", true), P("x"), L(1, "bullet")}});
    Contains(Part(jump.bytes, "EPUB/chapter-0001.xhtml"), "<ol>\n<li class=\"gap\" value=\"0\"><ol>\n<li class=\"gap\" value=\"0\"><ol>\n<li>deep</li>\n</ol>\n</li>\n<li>middle</li>\n</ol>\n</li>\n"
        "<li>first</li>\n</ol>\n<p>x</p>\n<ul>\n<li class=\"gap\"><ul>\n<li>bullet</li>");

    // Automatic titles.
    Contains(Part(epubw::Encode(fixtures[3].document).bytes, "EPUB/package.opf"), "<dc:title>Untitled document</dc:title>");
    Contains(Part(epubw::Encode(fixtures[5].document).bytes, "EPUB/package.opf"), "<dc:title>one</dc:title>");
    const auto rtl = Part(epubw::Encode(fixtures[6].document, fixtures[6].options).bytes, "EPUB/package.opf");
    Contains(rtl, "page-progression-direction=\"rtl\"");
    Contains(rtl, "xml:lang=\"ar\" dir=\"rtl\"");

    const auto many = epubw::Encode(fixtures[7].document);
    Check(many.report.chapters == 1050 && many.report.sectionsPerChapter == 2 && many.report.tocEntries == 2100, "chapter cap");
    const auto large = epubw::Encode(fixtures[8].document);
    Check(large.report.chapters > 2 && large.report.continuations == large.report.chapters - 1 && large.report.tocEntries == 1, "long chapters continue");

    const auto links = epubw::Encode(fixtures[9].document);
    Check(links.report.links == 2 && links.report.linksDropped == 2 && links.report.linksNormalized == 1 && links.report.tocLabelsShortened == 1 && links.report.lossy(), "link policy counts");
    Contains(Part(links.bytes, "EPUB/chapter-0002.xhtml"), "<p>reljs<a href=\"http://example.org/a%20b%5B1%5D%7B2%7D#x%23y\">spaces</a><a href=\"ftp://example.org/f\">ftp</a></p>");
    Contains(Part(links.bytes, "EPUB/nav.xhtml"), ">Section 2</a>");
    Contains(Part(links.bytes, "EPUB/nav.xhtml"), ">" + std::string(256, 'w') + "\xe2\x80\xa6</a>");
}
void Links() {
    const auto written = [](std::string link) {
        const auto out = epubw::Encode(Document{{Make(Kind::paragraph, {R("x", false, false, std::move(link))})}});
        Check(bool(out) && out.report.links + out.report.linksDropped == 1, "a link is neither written nor counted");
        return out.report.links == 1;
    };
    for (const auto good : {"http://a", "HTTPS://A.example:8080/x", "http://user:pw@host/", "http://[::1]:80/", "mailto:x@y", "tel:+123", " https://example.org \n", "http://b\xc3\xbc" "cher.example/\xc3\xbc",
             "http://a/%zz", "http://a?q", "http://a_b.example/"})
        Check(written(good), std::string("link refused: ") + good);
    for (const auto bad : {"http:", "http://", "http:///x", "http:a", "https://:80/", "http://a b/", "http://a:99999/", "http://a:x/", "http://[::1/", "http://[]/", "mailto:", "data:text/html,x",
             "file:///etc/passwd", "javascript:x", "#anchor", "../x.html", "//host/x", "www.example.org", "http://a/\x01", "http://a/\xff", "http://a/\nb", "http://.a/", "http://a..b/", "vbscript:x", ":", "http://a<b/"})
        Check(!written(bad), std::string("link admitted: ") + bad);
    Check(!written("http://a/" + std::string(9000, 'x')), "an endless link was admitted");
}
void Failures() {
    using epubw::Error;
    const Document small{{H(1, "A"), P("b"), T({{"1", "2"}, {"3", "4"}, {"5"}})}};
    const auto fails = [&](const Document& d, const epubw::Options& o, const epubw::Limits& l, Error error, const std::string& what) {
        const auto out = epubw::Encode(d, o, l);
        Check(out.error == error && out.bytes.empty(), what + ": " + std::string(epubw::ErrorCode(out.error)));
    };
    fails({}, {}, {}, Error::empty_document, "no blocks");
    fails({{P(" \t\n"), H(1, ""), T({{}, {}}), T({})}}, {}, {}, Error::empty_document, "only empty blocks");
    fails({{P("x"), Make(static_cast<Kind>(99), {R("y")})}}, {}, {}, Error::invalid_model, "unknown kind");
    const auto option = [&](const std::string& what, const std::function<void(epubw::Options&)>& change, bool good = false) {
        epubw::Options o;
        change(o);
        const auto out = epubw::Encode(small, o);
        Check(good ? bool(out) : out.error == Error::invalid_options, "option: " + what);
    };
    option("split 0", [](auto& o) { o.splitLevel = 0; });
    option("split 4", [](auto& o) { o.splitLevel = 4; });
    option("toc 0", [](auto& o) { o.tocDepth = 0; });
    option("toc 7", [](auto& o) { o.tocDepth = 7; });
    option("blank title", [](auto& o) { o.title = " \n"; });
    option("control character", [](auto& o) { o.title = "a\x01"; });
    option("title encoding", [](auto& o) { o.title = "a\xff"; });
    option("long title", [](auto& o) { o.title = std::string(1025, 'x'); });
    option("longest title", [](auto& o) { o.title = std::string(1024, 'x'); }, true);
    option("empty author", [](auto& o) { o.author = "a;;b"; });
    option("authors", [](auto& o) { o.author = "a; b"; }, true);
    for (const auto good : {"en", "pt-BR", "zh-Hant-TW", "de-CH-1996", "gsw", "az-Arab", "en-x-test", "es-419"}) option(good, [&](auto& o) { o.language = good; }, true);
    for (const auto bad : {"", "e", "english", "en_US", "en-", "-en", "e1", "en--US", "en-\"", "en-abcdefghi", "en-x"}) option(bad, [&](auto& o) { o.language = bad; });
    for (const auto good : {"2000-02-29T00:00:00Z", "9999-12-31T23:59:59Z"}) option(good, [&](auto& o) { o.modified = good; }, true);
    for (const auto bad : {"", "2023-02-29T00:00:00Z", "1900-02-29T00:00:00Z", "2023-13-01T00:00:00Z", "2023-01-01T24:00:00Z", "2023-01-01", "2023-01-01T00:00:00+0", "2023-01-0xT00:00:00Z", "0000-01-01T00:00:00Z"})
        option(bad, [&](auto& o) { o.modified = bad; });

    epubw::Limits l;
    l.maximumBlocks = 3; Check(bool(epubw::Encode(small, {}, l)), "block limit boundary");
    l.maximumBlocks = 2; fails(small, {}, l, Error::block_limit, "block limit");
    l = {}; l.maximumTableCells = 5; Check(bool(epubw::Encode(small, {}, l)), "cell limit boundary");
    l.maximumTableCells = 4; fails(small, {}, l, Error::cell_limit, "cell limit");
    l = {}; l.maximumTableCells = 2; fails({{T({{"1"}, {}, {}})}}, {}, l, Error::cell_limit, "row limit");
    l = {}; l.maximumChapters = 0; fails(small, {}, l, Error::invalid_options, "zero limit");
    const auto whole = epubw::Encode(small);
    l = {}; l.maximumOutputBytes = whole.bytes.size(); Check(epubw::Encode(small, {}, l).bytes == whole.bytes, "output limit boundary");
    --l.maximumOutputBytes; fails(small, {}, l, Error::output_limit, "output limit");
    kit::ZipReader zip;
    Check(zip.Open(whole.bytes) == model::Error::none, "own archive");
    std::uint64_t expanded = 0;
    for (const auto& member : zip.Members()) if (member.name != "mimetype") expanded += member.expandedBytes;
    l = {}; l.maximumExpandedBytes = expanded; Check(epubw::Encode(small, {}, l).bytes == whole.bytes, "content limit boundary");
    for (std::uint64_t cut = 1; cut < expanded; cut += 13) { l.maximumExpandedBytes = expanded - cut; fails(small, {}, l, Error::content_limit, "content limit"); }

    // More members than a ZIP archive holds is a content limit, not an internal failure.
    Document wide;
    wide.blocks.assign(66000, P("x"));
    l = {}; l.splitChapterBytes = 1;
    fails(wide, {}, l, Error::content_limit, "member limit");
    // Escaped contents labels can outgrow the text; they stop at the content budget as well.
    Document quotes;
    quotes.blocks.assign(8000, H(2, std::string(256, '"')));
    l = {}; l.maximumExpandedBytes = 3'000'000;
    const auto before = allocatedBytes;
    fails(quotes, {}, l, Error::content_limit, "label budget");
    // 17 to 21 MB with either standard library's string growth; about 90 MB without the budget.
    Check(allocatedBytes - before < 30'000'000, "labels grew past the content budget: " + std::to_string(allocatedBytes - before));

    bool succeeded = false;
    const epubw::Options plain; // Built outside the sweep: only the writer's own allocations fail.
    for (long n = 0; n < 5000 && !succeeded; ++n) { // Every allocation of a small book fails once.
        allocationsLeft = n;
        const auto out = epubw::Encode(small, plain);
        allocationsLeft = -1;
        succeeded = bool(out);
        Check(succeeded ? out.bytes == whole.bytes : out.error == Error::allocation_failed && out.bytes.empty(), "allocation failure " + std::to_string(n));
    }
    Check(succeeded, "allocation sweep did not finish");
    for (int e = 0; e <= int(Error::internal); ++e)
        Check(!epubw::ErrorCode(static_cast<Error>(e)).empty() && !epubw::ErrorMessage(static_cast<Error>(e)).empty(), "error text");
}
void Replacement() {
    Document d{{H(1, "bad \x01 title \xff"), P("nul \x02 surrogate \xed\xa0\x80 end"), Code("\x1b[0m", "two words"), H(9, "level"), L(12, "deep"), Block{}}};
    const auto out = epubw::Encode(d);
    Check(bool(out) && out.report.charactersReplaced == 7 && out.report.codeLanguagesDropped == 1 && out.report.levelsClamped == 2 && out.report.emptyBlocksSkipped == 1 && out.report.lossy(),
        "replacement counts " + std::to_string(out.report.charactersReplaced));
    const auto read = Read(out.bytes);
    Check(bool(read) && read.document.blocks.size() == 5 && read.document.blocks[2].runs[0].text == "\xef\xbf\xbd[0m", "replaced text");
    Contains(Part(out.bytes, "EPUB/nav.xhtml"), ">bad \xef\xbf\xbd title \xef\xbf\xbd</a>");
    // Long text is escaped in pieces: no character may be cut by a piece boundary.
    for (int shift = 0; shift < 4; ++shift) {
        std::string text(static_cast<std::size_t>(65533 + shift), 'a');
        for (int i = 0; i < 20000; ++i) text += "\xf0\x9f\x98\x80";
        const Document big{{P(text)}};
        Check(epubw::Encode(big).report.charactersReplaced == 0, "a character was cut");
        RoundTrip(big, {}, "piece boundary");
    }
    // The identity follows content and description, not the modification time.
    const auto id = [](const Document& doc, const epubw::Options& o) {
        const auto opf = Part(epubw::Encode(doc, o).bytes, "EPUB/package.opf");
        const auto at = opf.find("urn:uuid:");
        const auto value = opf.substr(at, 45);
        Check(Has(Part(epubw::Encode(doc, o).bytes, "EPUB/toc.ncx"), value), "NCX identifier");
        return value;
    };
    epubw::Options a, b, c;
    b.modified = "2020-01-01T00:00:00Z";
    c.author = "Someone";
    const Document x{{P("x")}}, y{{P("y")}};
    Check(id(x, a) == id(x, b) && id(x, a) != id(x, c) && id(x, a) != id(y, a), "identifier derivation");
}
struct Random {
    std::uint32_t state;
    std::uint32_t operator()(std::uint32_t n) { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state % n; }
};
Document RandomDocument(Random& random, bool hostile) {
    static const std::vector<std::string> pieces{"a", "word", " ", "  ", "\t", "\n", "\r", "&", "<", ">", "\"", "'", "]]>", "\xc3\xa9", "\xe6\xbc\xa2", "\xf0\x9f\x98\x80", "\xc2\xa0", "-- ", "<!--", "&amp;", "\n\n"};
    static const std::vector<std::string> links{"", "", "", "https://example.org/", "http://example.org/?a=1&b=2", "mailto:x@example.org", "relative.html", "javascript:x", "ftp://example.org/"};
    static const std::vector<std::string> bad{std::string(1, '\0'), "\x01", "\xff", "\xc3", "\x80", "\xed\xa0\x80", "\xef\xbf\xbf", "\xf4\x90\x80\x80", "\x0b"};
    const auto runs = [&] {
        Runs out;
        for (auto n = random(5); n--;) {
            Run run;
            for (auto k = random(6); k--;) run.text += hostile && !random(3) ? bad[random(std::uint32_t(bad.size()))] : pieces[random(std::uint32_t(pieces.size()))];
            run.bold = !random(3);
            run.italic = !random(3);
            run.link = links[random(std::uint32_t(links.size()))];
            if (hostile && !random(4)) run.link += bad[random(std::uint32_t(bad.size()))];
            out.push_back(std::move(run));
        }
        return out;
    };
    Document d;
    for (auto n = random(24) + 1; n--;) {
        Block b = Make(static_cast<Kind>(random(hostile ? 8 : 7)), runs());
        b.level = static_cast<std::uint8_t>(hostile ? random(256) : b.kind == Kind::heading ? random(6) + 1 : b.kind == Kind::list_item ? random(9) : 0);
        b.ordered = b.kind == Kind::list_item && random(2);
        if (b.kind == Kind::code_block && random(2)) b.language = hostile ? "a\"><b" : "c++";
        if (b.kind == Kind::table)
            for (auto r = random(4); r--;) { b.rows.emplace_back(); for (auto c = random(4); c--;) b.rows.back().push_back(runs()); }
        d.blocks.push_back(std::move(b));
    }
    return d;
}
void Sweeps() {
    unsigned written = 0, rejected = 0;
    for (std::uint32_t seed = 1; seed <= 6000; ++seed) {
        Random random{seed * 2654435761u | 1};
        const bool hostile = seed % 3 == 0;
        const auto d = RandomDocument(random, hostile);
        epubw::Options o;
        o.splitLevel = random(3) + 1;
        o.tocDepth = random(6) + 1;
        o.tableHeader = random(2);
        epubw::Limits l;
        l.splitChapterBytes = random(2) ? 200 : l.splitChapterBytes;
        l.maximumChapters = random(2) ? 2 : l.maximumChapters;
        const auto out = epubw::Encode(d, o, l);
        if (!out) {
            Check(out.bytes.empty() && (out.error == epubw::Error::empty_document || (hostile && out.error == epubw::Error::invalid_model)), "unexpected failure for seed " + std::to_string(seed));
            ++rejected;
            continue;
        }
        const auto read = Read(out.bytes);
        Check(bool(read) && read.report.tocHeadings == 0, "unreadable book for seed " + std::to_string(seed));
        if (!hostile) {
            const auto difference = Difference(Expected(d), read.document);
            Check(difference.empty(), "seed " + std::to_string(seed) + ": " + difference);
        }
        kit::ZipReader zip;
        Check(zip.Open(out.bytes) == model::Error::none, "archive");
        for (const auto& member : zip.Members()) {
            const auto text = zip.ReadText(member);
            kit::XmlTree tree;
            if (member.name.ends_with(".opf") || member.name.ends_with(".ncx")) Check(bool(text) && tree.Parse(text.text) == model::Error::none, "malformed " + member.name);
        }
        ++written;
    }
    Check(written > 4000 && rejected > 100, "sweep balance " + std::to_string(written) + "/" + std::to_string(rejected));
}

// ---- Registry ----
// The converter owns the epub format id and its reader; the same shape stands in for them here.
void AddReaders(registry::Registry& target) {
    const auto add = [&](std::string id, std::string family, std::function<registry::Decoded(registry::Bytes)> run) {
        target.addFormat({id, id, std::move(family), {id}, id == "epub" ? "application/epub+zip" : "application/x-" + id, {}});
        target.addDecoder({id, std::string(registry::kind::document), {}, [run = std::move(run)](registry::Bytes bytes, const registry::Options&, const registry::Limits&) { return run(bytes); }, {}});
    };
    const auto finish = [](auto extracted) {
        if (!extracted) return registry::DecodeFailure(std::string(model::ErrorCode(extracted.error)), std::string(model::ErrorMessage(extracted.error)));
        registry::Decoded out;
        out.model = registry::MakeModel(registry::kind::document, std::move(extracted.document));
        return out;
    };
    for (const auto format : {model::TextDocumentFormat::pptx, model::TextDocumentFormat::odt, model::TextDocumentFormat::odp, model::TextDocumentFormat::epub})
        add(std::string(model::FormatName(format)), "document", [=](registry::Bytes bytes) {
            model::TextDocumentOptions o;
            o.extract.maximumSourceBytes = 64ull << 20;
            o.extract.zip = kit::ZipLimitsFor(64ull << 20, 256ull << 20);
            return finish(model::ExtractTextDocument(format, bytes, o));
        });
    model::ExtractOptions o;
    o.maximumSourceBytes = 64ull << 20;
    o.zip = kit::ZipLimitsFor(64ull << 20, 256ull << 20);
    add("docx", "document", [=](registry::Bytes bytes) { return finish(model::ExtractDocx(bytes, o)); });
    add("rtf", "document", [=](registry::Bytes bytes) { return finish(model::ExtractRtf(bytes, o)); });
}
void Registry() {
    registry::Registry formats;
    AddReaders(formats);
    const auto owned = formats.formats().size();
    arken_fmt_epubw_register(formats);
    Check(formats.formats().size() == owned && formats.encoders().size() == 1 && formats.samples().size() == 1, "registration");
    Check(formats.canConvert("docx", "epub") && formats.canConvert("epub", "epub"), "route missing");
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert(sample.format, "epub", sample.bytes);
        Check(bool(converted) && converted.bytes == sample.bytes && converted.mediaType == "application/epub+zip" && converted.route == "decode:document:encode" && !converted.lossy, "sample is not a fixed point");
        for (std::size_t cut = 0; cut < sample.bytes.size(); ++cut)
            Check(!formats.convert("epub", "epub", std::span(sample.bytes).first(cut)), "truncated sample accepted");
        const auto convert = [&](std::string name, std::string value) {
            registry::Options o;
            o.set(std::move(name), std::move(value));
            return formats.convert("epub", "epub", sample.bytes, o);
        };
        for (const auto& [name, value] : std::initializer_list<std::pair<const char*, const char*>>{{"title", "T"}, {"author", "A"}, {"language", "fr"}, {"modified", "2024-01-01T00:00:00Z"},
                 {"table_header", "true"}}) {
            const auto out = convert(name, value);
            Check(bool(out) && out.bytes != sample.bytes, std::string("option without effect: ") + name);
        }
        for (const auto& [name, value] : std::initializer_list<std::pair<const char*, const char*>>{{"split_level", "3"}, {"toc_depth", "6"}}) Check(bool(convert(name, value)), name);
        for (const auto& [name, value] : std::initializer_list<std::pair<const char*, const char*>>{{"split_level", "4"}, {"toc_depth", "0"}, {"table_header", "yes"}, {"language", "english"},
                 {"modified", "yesterday"}, {"title", "\x01"}, {"quality", "5"}}) {
            const auto out = convert(name, value);
            Check(out.failure && out.failure->code == "invalid_options", std::string("bad option accepted: ") + name);
        }
        registry::Limits limits;
        limits.maximumOutputBytes = 1000;
        Check(formats.convert("epub", "epub", sample.bytes, {}, limits).failure->code == "output_limit", "registry output limit");
        limits = {};
        limits.maximumItems = 3;
        Check(formats.convert("epub", "epub", sample.bytes, {}, limits).failure->code == "block_limit", "registry item limit");
        // Seeded corruption: a typed failure or a complete book.
        Random random{12345};
        for (int i = 0; i < 4000; ++i) {
            auto bytes = sample.bytes;
            for (auto n = random(3) + 1; n--;) bytes[random(std::uint32_t(bytes.size()))] ^= std::byte(1u << random(8));
            const auto out = formats.convert("epub", "epub", bytes);
            Check(out ? bool(Read(out.bytes)) : !out.failure->code.empty() && out.failure->code != "internal_failure", "mutated sample");
        }
    }
}

// ---- Tools ----
void Save(const std::string& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("cannot write " + path);
}
// NAME.epub plus NAME.txt: the text of every block and cell in order, each ended by U+001E.
void WriteFixtures(const std::string& directory) {
    for (const auto& f : Fixtures()) {
        const auto out = epubw::Encode(f.document, f.options);
        Check(bool(out), f.name);
        Save(directory + "/" + f.name + ".epub", kit::AsText(out.bytes));
        std::string text;
        const auto add = [&](const Runs& runs) { for (const auto& run : runs) text += run.text; text += '\x1e'; };
        for (const auto& block : f.document.blocks) {
            if (block.kind == Kind::table) { for (const auto& row : block.rows) for (const auto& cell : row) add(cell); }
            else if (block.kind != Kind::thematic_break) add(block.runs);
        }
        Save(directory + "/" + f.name + ".txt", text);
    }
}
int Convert(int argc, char** argv) {
    registry::Registry formats;
    AddReaders(formats);
    arken_fmt_epubw_register(formats);
    std::ifstream in(argv[3], std::ios::binary);
    const std::string data((std::istreambuf_iterator<char>(in)), {});
    registry::Options options;
    for (int i = 5; i < argc; ++i) {
        const std::string pair(argv[i]);
        options.set(pair.substr(0, pair.find('=')), pair.substr(pair.find('=') + 1));
    }
    const auto out = formats.convert(argv[2], "epub", kit::AsBytes(data), options);
    if (!out) { std::printf("REJECTED %s\n", out.failure->code.c_str()); return 0; }
    Save(argv[4], kit::AsText(out.bytes));
    const auto decoder = std::find_if(formats.decoders().begin(), formats.decoders().end(), [&](const auto& d) { return d.format == argv[2]; });
    const auto source = decoder->run(kit::AsBytes(data), {}, {});
    const auto read = Read(out.bytes);
    if (!read) { std::printf("UNREADABLE %s\n", std::string(model::ErrorCode(read.error)).c_str()); return 1; }
    auto expected = Expected(registry::ModelAs<Document>(source.model));
    const auto difference = Difference(expected, read.document);
    std::printf("%s", difference.empty() ? "EQUAL" : ("DIFFERENT " + difference).c_str());
    for (const auto& [name, value] : out.report) std::printf(" %s=%s", name.c_str(), value.c_str());
    std::printf("\n");
    return difference.empty() ? 0 : 1;
}
}
int main(int argc, char** argv) {
    try {
        if (argc > 1 && !std::strcmp(argv[1], "--version")) { std::printf("%s\n", std::string(epubw::revision).c_str()); return 0; }
        if (argc == 3 && !std::strcmp(argv[1], "--write")) { WriteFixtures(argv[2]); return 0; }
        if (argc >= 5 && !std::strcmp(argv[1], "--convert")) return Convert(argc, argv);
        Hashing(); Exact(); Links(); Failures(); Replacement(); Sweeps(); Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("EPUB writer checks passed: %u\n", checks);
    return 0;
}
