#include "arken_fmt_markupw_v1/markupw.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include "expected.inc"

namespace {
namespace mw = arken::fmt::markupw;
namespace doc = arken::document::v1;
namespace registry = arken::file_conversion::v1::registry;
using Kind = doc::BlockKind;
using mw::Syntax;
constexpr Syntax syntaxes[] = {Syntax::rst, Syntax::asciidoc, Syntax::org, Syntax::mediawiki, Syntax::textile, Syntax::dokuwiki, Syntax::jira, Syntax::bbcode};
constexpr const char* names[] = {"rst", "asciidoc", "org", "mediawiki", "textile", "dokuwiki", "jira", "bbcode"};
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
void Equal(const std::string& got, const std::string& want, const std::string& what) {
    ++checks;
    if (got != want) throw std::runtime_error(what + "\n--- want\n" + want + "\n--- got\n" + got + "\n---");
}

doc::Run R(std::string text, bool bold = false, bool italic = false, std::string link = {}) {
    doc::Run run;
    run.text = std::move(text); run.link = std::move(link); run.bold = bold; run.italic = italic;
    return run;
}
doc::Block B(Kind kind, std::vector<doc::Run> runs, unsigned level = 0, bool ordered = false, std::string language = {}) {
    doc::Block block;
    block.kind = kind; block.level = static_cast<std::uint8_t>(level); block.ordered = ordered;
    block.runs = std::move(runs); block.language = std::move(language);
    return block;
}
doc::Block T(std::vector<doc::Row> rows) {
    doc::Block block;
    block.kind = Kind::table; block.rows = std::move(rows);
    return block;
}
doc::Block P(std::string text) { return B(Kind::paragraph, {R(std::move(text))}); }
doc::Document D(std::vector<doc::Block> blocks) { doc::Document d; d.blocks = std::move(blocks); return d; }

doc::Document Tour() {
    return D({B(Kind::heading, {R("Tour & more")}, 1),
        B(Kind::paragraph, {R("Plain "), R("bold", true), R(", "), R("italic", false, true), R(" and "), R("both", true, true), R(" with mid"), R("wo", true),
            R("rd, a "), R("site", false, false, "https://example.org/a_b?x=1&y=2"), R(" and "), R("mail", false, false, "mailto:me@example.org"), R(".\nSecond line.")}),
        B(Kind::heading, {R("Lists")}, 2),
        B(Kind::list_item, {R("one")}), B(Kind::list_item, {R("one a")}, 1, true), B(Kind::list_item, {R("one b")}, 1, true), B(Kind::list_item, {R("deep")}, 2),
        B(Kind::list_item, {R("two")}), B(Kind::list_item, {R("first")}, 0, true), B(Kind::list_item, {R("second")}, 0, true),
        B(Kind::block_quote, {R("Quoted one.")}), B(Kind::block_quote, {R("Quoted "), R("two", false, true), R(".")}),
        B(Kind::code_block, {R("if a < b:\n    print(\"*x*\")\n\nend")}, 0, false, "python"),
        T({{{R("Name")}, {R("Value")}}, {{R("a|b")}, {R("1", true)}}, {{}, {R("x\ny")}}}),
        B(Kind::code_block, {R("  raw\n\n  text")}),
        B(Kind::thematic_break, {}),
        P("End.")});
}
doc::Document Literal() {
    return D({P("*b* _i_ `c` **x** a_b [l](u) {m} <t> & &amp; http://x.org me@x.org"), P("1. one"), P("- dash"), P("# hash"), P("= eq ="), P("| a | b |"), P("----"), P("> quote"),
        P("h1. head"), P("[b]no[/b] [[w]] {{t}} ''q'' //s// ~~d~~ %%n%% $x$ \\alpha C:\\dir (c) -> ...")});
}

void Exact() {
    for (std::size_t i = 0; i < 8; ++i) {
        const auto tour = mw::Encode(syntaxes[i], Tour());
        Check(bool(tour), "tour failed");
        Equal(tour.text, expectedTour[i], std::string(names[i]) + " tour");
        const auto literal = mw::Encode(syntaxes[i], Literal());
        Check(bool(literal), "literal failed");
        Equal(literal.text, expectedLiteral[i], std::string(names[i]) + " literal");
        const auto& c = tour.counts;
        Check(c.headings == 2 && c.paragraphs == 2 && c.listItems == 7 && c.blockQuotes == 2 && c.codeBlocks == 2 && c.tables == 1
            && c.thematicBreaks == 1 && c.links == 2 && !c.emptyBlocksDropped && !c.linksDropped, "tour counts");
    }
}
std::string One(Syntax syntax, doc::Block block, const mw::Settings& settings = {}) {
    std::vector<doc::Block> blocks;
    blocks.push_back(std::move(block));
    auto result = mw::Encode(syntax, D(std::move(blocks)), settings);
    Check(bool(result), "encode failed");
    return result.text;
}
void Hazards() {
    using K = Kind;
    // reStructuredText
    Equal(One(Syntax::rst, P("text::")), "text\\:\\:\n", "rst literal block mark");
    Equal(One(Syntax::rst, P("\\\\")), "\\ \\\\\\\\\n", "rst backslash line");
    Equal(One(Syntax::rst, B(K::block_quote, {R("\xE2\x80\x94 me")})), "   \\\xE2\x80\x94 me\n", "rst attribution");
    Equal(One(Syntax::rst, B(K::heading, {R("\xE6\x97\xA5\xE6\x9C\xAC")}, 3)), "\xE6\x97\xA5\xE6\x9C\xAC\n====\n", "rst wide heading");
    Equal(One(Syntax::rst, B(K::paragraph, {R("a", true), R("b", false, true)})), "**a**\\ *b*\n", "rst adjacent markup");
    Equal(One(Syntax::rst, B(K::code_block, {R("\tx")})), ".. code-block::\n   :class: code\n\n           x\n", "rst tab");
    // AsciiDoc
    Equal(One(Syntax::asciidoc, B(K::code_block, {R("a <1>\n----\ninclude::x[]")}, 0, false, "c++")),
        "[source,c++,subs=specialchars]\n-----\na <1>\n----\n\\include::x[]\n-----\n", "asciidoc listing");
    Equal(One(Syntax::asciidoc, B(K::paragraph, {R("l", false, false, "http://a.b"), R("x", true)})), "link:http://a.b[l]{empty}**x**\n", "asciidoc role");
    Equal(One(Syntax::asciidoc, P("NOTE: don't")), "NOTE&#58; don\\'t\n", "asciidoc admonition");
    // Org
    Equal(One(Syntax::org, B(K::code_block, {R("* a\n#+x\n,* b")})), "#+begin_example\n,* a\n,#+x\n,,* b\n#+end_example\n", "org comma escape");
    Equal(One(Syntax::org, B(K::heading, {R("TODO x")}, 1)), "* \xE2\x80\x8BTODO x\n", "org keyword");
    Equal(One(Syntax::org, B(K::heading, {R("deep")}, 5)), "#+OPTIONS: H:5\n\n***** deep\n", "org deep heading");
    // MediaWiki
    Equal(One(Syntax::mediawiki, B(K::paragraph, {R("a", true, true), R("b", false, true)})), "'''''a'''''<nowiki/>''b''\n", "mediawiki quotes");
    Equal(One(Syntax::mediawiki, B(K::code_block, {R("</SyntaxHighlight> </pre> &lt;")}, 0, false, "xml")), "<pre>\n</SyntaxHighlight> &lt;/pre> &amp;lt;\n</pre>\n", "mediawiki code end");
    Equal(One(Syntax::mediawiki, P("RFC 1234")), "RFC &#49;234\n", "mediawiki magic link");
    // Textile
    Equal(One(Syntax::textile, B(K::code_block, {R("a\n\np. b")})), "bc.. a\n\n\xE2\x80\x8Bp. b\n", "textile signature in code");
    const auto list = mw::Encode(Syntax::textile, D({B(K::code_block, {R("a\n\nb")}), B(K::list_item, {R("x")})}));
    Equal(list.text, "bc.. a\n\nb\n\np. <!-- -->\n\n* x\n", "textile extended block end");
    // DokuWiki
    Equal(One(Syntax::dokuwiki, B(K::heading, {R("a **b** "), R("c", true)}, 6)), "== a **b** c ==\n", "dokuwiki heading");
    Equal(One(Syntax::dokuwiki, P("100%% x")), "100<nowiki>%%</nowiki> x\n", "dokuwiki percent");
    Equal(One(Syntax::dokuwiki, B(K::code_block, {R("</code>")}, 0, false, "xml")), "<file xml>\n</code>\n</file>\n", "dokuwiki file");
    Equal(One(Syntax::dokuwiki, B(K::code_block, {R("</code></file>")})), "<code>\n</\xE2\x80\x8B" "code></file>\n</code>\n", "dokuwiki both end tags");
    Equal(One(Syntax::dokuwiki, B(K::paragraph, {R("t", true, false, "http://a.b")})), "**[[http://a.b|t]]**\n", "dokuwiki styled link");
    // Jira
    Equal(One(Syntax::jira, B(K::code_block, {R("{noformat} {code}")})), "{code}\n{noformat} {\xE2\x80\x8B" "code}\n{code}\n", "jira both macros");
    Equal(One(Syntax::jira, P("a \\ (y) :)")), "a &#92; &#40;y) \\:)\n", "jira escapes");
    // Found in books: "la!\u2014Mistress!\u2014" is not an image.
    Equal(One(Syntax::jira, P("la!x y!z!")), "la\\!x y\\!z!\n", "jira exclamation marks");
    Equal(One(Syntax::textile, P("la!x y!z! A&M")), "la&#33;x y&#33;z! A&M\n", "textile exclamation marks");
    // BBCode
    mw::Settings settings;
    settings.bbcodeEscape = mw::BbcodeEscape::noparse;
    settings.bbcodeHeading = mw::BbcodeHeading::bold;
    Equal(One(Syntax::bbcode, B(K::heading, {R("x "), R("[b]", true)}, 2), settings), "[b]x [noparse][[/noparse]b][/b]\n", "bbcode noparse");
    settings.bbcodeEscape = mw::BbcodeEscape::plain;
    settings.bbcodeHeading = mw::BbcodeHeading::heading_tag;
    Equal(One(Syntax::bbcode, B(K::heading, {R("[/b] [1]")}, 2), settings), "[heading=2][plain][[/plain]/b] [1][/heading]\n", "bbcode plain");
    settings.bbcodeEscape = mw::BbcodeEscape::entity;
    Equal(One(Syntax::bbcode, P("[*]"), settings), "&#91;*]\n", "bbcode entity");
    Equal(One(Syntax::bbcode, B(K::code_block, {R("[/CODE]")})), "[code]\n[\xE2\x80\x8B/CODE]\n[/code]\n", "bbcode code end");
    // Header switch, for every syntax.
    settings = {};
    settings.tableHeader = false;
    for (const auto syntax : syntaxes) {
        const auto table = T({{{R("a")}}, {{R("b")}}});
        Check(One(syntax, table) != One(syntax, table, settings), "table_header has no effect");
    }
}
// Defects found in review, each confirmed with a reader of the syntax or by measurement.
void Review() {
    using K = Kind;
    const std::string zero = "\xE2\x80\x8B";
    // A blank level-1 heading is dropped, so it must not turn a later one into a document title.
    const auto late = mw::Encode(Syntax::asciidoc, D({B(K::heading, {R(" ")}, 1), P("x"), B(K::heading, {R("h")}, 2)}));
    Equal(late.text, "x\n\n== h\n", "asciidoc blank title");
    const auto early = mw::Encode(Syntax::asciidoc, D({P(" "), B(K::heading, {R("t")}, 1), B(K::heading, {R("")}, 1), B(K::heading, {R("h")}, 2)}));
    Equal(early.text, "= t\n\n== h\n", "asciidoc title after blank paragraph");
    // List marks right after an opening mark.
    Equal(One(Syntax::jira, B(K::paragraph, {R("# x", true)})), "*\\# x*\n", "jira bold list mark");
    Equal(One(Syntax::jira, B(K::paragraph, {R("x^2", false, false, "http://a.b")})), "[x&#94;2|http://a.b]\n", "jira caret in link");
    Equal(One(Syntax::textile, B(K::paragraph, {R("# x", true)})), "*&#35; x*\n", "textile bold list mark");
    Equal(One(Syntax::textile, B(K::paragraph, {R("(a) b", true)})), "*&#40;a) b*\n", "textile class attribute");
    Equal(One(Syntax::textile, B(K::paragraph, {R("a]", true), R("b [c] - d")})), "[*a&#93;*]b &#91;c] &#45; d\n", "textile brackets and dash");
    Equal(One(Syntax::textile, B(K::paragraph, {R("a", true, false, "http://a.b"), R("b", false, false, "http://a.b")})),
        "\"<strong>a</strong>b\":http://a.b\n", "textile language attribute in link");
    Equal(One(Syntax::textile, B(K::paragraph, {R("a", true), R("/b")})), "[*a*]&#47;b\n", "textile alias");
    // Org: a zero width space after an opening mark disables it, and "** " at a line start is a headline.
    Equal(One(Syntax::org, B(K::paragraph, {R("a_b "), R("/", false, true), R("a_b"), R("$x", true)})),
        "#+OPTIONS: ^:{}\n\na_b ///" + zero + "a_b" + zero + "*\\dollar{}x*\n", "org entity after mark");
    Equal(One(Syntax::org, B(K::paragraph, {R("* x", true)})), zero + "** x*\n", "org bold headline");
    // A link without text removes only its own white space.
    Equal(One(Syntax::bbcode, B(K::paragraph, {R("x", false, false, "http://a.b"), R(" ", false, false, "http://a.b"), R("y"), R(" ", false, false, "http://a.b")})),
        "[url=http://a.b]x[/url] y[url=http://a.b]http://a.b[/url]\n", "white space of an earlier link");
    std::vector<doc::Run> links;
    for (int i = 0; i < 200'000; ++i) links.push_back(R(" ", false, false, i % 2 ? "http://a.b" : "http://c.d"));
    Check(mw::Encode(Syntax::bbcode, D({B(K::paragraph, std::move(links))})).counts.links == 200'000, "links without text"); // quadratic before
    // Blank last lines of code are reported; the line end of the last line is not a loss.
    Check(mw::Encode(Syntax::rst, D({B(K::code_block, {R("x\n")})})).counts.codeLayoutAdjusted == 0, "code line end counted");
    Check(mw::Encode(Syntax::rst, D({B(K::code_block, {R("x\n\n")})})).counts.codeLayoutAdjusted == 1, "blank last code line not counted");
    // Lines are bounded like items: a line needs far more memory than its bytes.
    mw::Limits limits;
    limits.maximumItems = 5;
    const std::string five = "a\nb\r\nc\xE2\x80\xA8" "d\xC2\x85" "e\vf";
    for (const auto kind : {K::paragraph, K::code_block}) {
        Check(bool(mw::Encode(Syntax::rst, D({B(kind, {R(five)})}), {}, limits)), "line limit too tight");
        Check(mw::Encode(Syntax::rst, D({B(kind, {R(five + "\n")})}), {}, limits).error == mw::Error::item_limit, "line limit ignored");
    }
}
void Reports() {
    const auto broken = D({B(Kind::thematic_break, {}), P(" \t\n"), T({}), T({{{R(" ")}}}),
        B(Kind::heading, {R("H2")}, 2), B(Kind::heading, {R("H6\nx")}, 6), B(Kind::list_item, {R("deep")}, 7), B(Kind::list_item, {R("next")}, 200),
        B(Kind::list_item, {R("next")}, 1, true),
        B(Kind::paragraph, {R("rel", false, false, "chapter.xhtml"), R("js", false, false, "javascript:x"), R(" ", false, false, ""), R("", false, false, "https://e.org/")}),
        T({{{R("a")}, {R("b")}, {R("c")}}, {{R("d")}}}),
        B(Kind::code_block, {R("\n\nx\n\n")}, 0, false, "not a label"), P("c\x01\x7F\xC2\x81\xEF\xBB\xBF" "d\r\ne\xE2\x80\xA8" "f"),
        B(Kind::thematic_break, {}), B(Kind::thematic_break, {})});
    for (std::size_t i = 0; i < 8; ++i) {
        const auto result = mw::Encode(syntaxes[i], broken);
        Check(bool(result), "report document failed");
        const auto& c = result.counts;
        Check(c.emptyBlocksDropped == 3, "empty blocks");
        Check(c.thematicBreaksDropped == 3 && c.thematicBreaks == 0, "thematic breaks");
        Check(c.linksDropped == 2 && c.links == 1, "links");
        Check(c.listLevelsAdjusted == 2, "list levels");
        Check(c.tableCellsPadded == 2, "padded cells");
        Check(c.controlCharactersDropped == 4, "controls");
        Check(c.codeLanguagesDropped == 1 && c.codeLayoutAdjusted >= 1, "code");
        Check(c.lineBreaksFlattened >= 1, "flattened");
        Check(result.text.find("https://e.org/") != std::string::npos, "target shown for a link without text");
        Check(result.text.find("javascript") == std::string::npos && result.text.find("chapter.xhtml") == std::string::npos, "unsafe target written");
        Check((c.listKindsAdjusted == 1) == (syntaxes[i] == Syntax::asciidoc || syntaxes[i] == Syntax::org || syntaxes[i] == Syntax::textile), "list kinds");
    }
    const auto nested = D({B(Kind::paragraph, {R("x", true, true), R(" y"), R("l", true, false, "http://a.b")})});
    Check(mw::Encode(Syntax::rst, nested).counts.stylesDropped == 2, "rst styles");
    Check(mw::Encode(Syntax::org, nested).counts.stylesDropped == 0, "org styles");
}
void Rejections() {
    for (const auto syntax : syntaxes) {
        Check(mw::Encode(syntax, {}).error == mw::Error::empty_document, "empty document accepted");
        Check(mw::Encode(syntax, D({P(" ")})).error == mw::Error::empty_document, "blank document accepted");
        for (const char* bad : {"\xFF", "\xC0\x80", "\xE0\x80\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80", "a\xC3", "\xE2\x82", "\x80"}) {
            const auto result = mw::Encode(syntax, D({P("ok"), P(bad)}));
            Check(result.error == mw::Error::invalid_text && result.text.empty() && !result.counts.paragraphs, "malformed UTF-8 accepted");
            Check(mw::Encode(syntax, D({B(Kind::code_block, {R(bad)})})).error == mw::Error::invalid_text, "malformed UTF-8 in code accepted");
        }
        Check(mw::Encode(syntax, D({B(static_cast<Kind>(7), {R("x")})})).error == mw::Error::invalid_document, "unknown block accepted");
        const auto tour = Tour();
        const auto full = mw::Encode(syntax, tour);
        mw::Limits limits;
        limits.maximumOutputBytes = full.text.size();
        Check(mw::Encode(syntax, tour, {}, limits).text == full.text, "exact output limit rejected");
        for (std::size_t size = 0; size < full.text.size(); ++size) {
            limits.maximumOutputBytes = size;
            const auto cut = mw::Encode(syntax, tour, {}, limits);
            Check(cut.error == mw::Error::output_limit && cut.text.empty(), "output limit ignored");
        }
        limits = {};
        limits.maximumItems = 5;
        Check(bool(mw::Encode(syntax, D({P("1"), P("2"), P("3"), P("4"), P("5")}), {}, limits)), "item limit too tight");
        Check(mw::Encode(syntax, D({P("1"), P("2"), P("3"), P("4"), P("5"), P("6")}), {}, limits).error == mw::Error::item_limit, "block limit ignored");
        // Three rows of which one is two wide: five would fit, six padded cells do not.
        Check(mw::Encode(syntax, D({T({{{R("a")}, {}}, {{}}, {{}}})}), {}, limits).error == mw::Error::item_limit, "padded cell limit ignored");
        limits = {};
        limits.maximumTextBytes = 4;
        Check(bool(mw::Encode(syntax, D({P("abcd")}), {}, limits)), "text limit too tight");
        Check(mw::Encode(syntax, D({P("abcde")}), {}, limits).error == mw::Error::text_limit, "text limit ignored");
        // One very wide row among many empty ones must not be padded out.
        std::vector<doc::Row> rows(100'000);
        rows[0].resize(100'000);
        rows[0][0] = {R("x")};
        Check(mw::Encode(syntax, D({T(std::move(rows))})).error == mw::Error::item_limit, "sparse table padded");
        // Many blank runs around the text stay linear.
        std::vector<doc::Run> blanks(200'000, R(" ", true));
        blanks[100'000] = R("x", true);
        Check(bool(mw::Encode(syntax, D({B(Kind::paragraph, std::move(blanks))}))), "blank runs failed");
        // So does any one character repeated in one line, as text and as code.
        for (char c = ' ' + 1; c < 0x7F; ++c) {
            const std::string line(50'000, c);
            Check(bool(mw::Encode(syntax, D({P("_" + line), B(Kind::code_block, {R(line)}), B(Kind::heading, {R(line, true)}, 1)}))), "long line failed");
        }
    }
    for (int i = 0; i <= static_cast<int>(mw::Error::allocation_failed); ++i)
        Check(!mw::ErrorCode(static_cast<mw::Error>(i)).empty() && !mw::ErrorMessage(static_cast<mw::Error>(i)).empty(), "error text");
}
std::uint32_t seed = 20260611;
std::uint32_t Next(std::uint32_t bound) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % bound; }
std::string Noise() {
    static constexpr std::string_view alphabet = "ab1 \n\\*_`'\"[](){}<>|#=-+~^%$@!?&.,:;/x";
    static constexpr std::string_view words[] = {"http://a.b", "http:", "h1. ", "NOTE:", "TODO", "include::a[]", "[b]", "[/code]", "{code}", "</code>", "RFC 1",
        "\xE2\x80\xA2 ", "\xE6\x97\xA5", "\xC2\xA0", "\xE2\x80\x8B", "\xE2\x80\x94", "src_c{x}", "\t", "\r", "\x02", "\xE2\x80\xA8", "a@b.c", "FIXME", "10 x 2", "bc.. "};
    std::string out;
    for (auto n = Next(8); n; --n) {
        if (Next(3)) out.push_back(alphabet[Next(static_cast<std::uint32_t>(alphabet.size()))]);
        else out += words[Next(static_cast<std::uint32_t>(std::size(words)))];
    }
    return out;
}
std::vector<doc::Run> NoiseRuns() {
    static constexpr const char* links[] = {"http://a.b/c_d*e'f", "mailto:a@b", "x.html", "https://a.b/%zz%41|]", "http://", "mailto:a@b?x=y", "http://a.b/x."};
    std::vector<doc::Run> runs;
    for (auto n = Next(4); n; --n) runs.push_back(R(Noise(), !Next(3), !Next(3), Next(5) ? "" : links[Next(7)]));
    return runs;
}
void Sweep() {
    unsigned written = 0;
    for (unsigned round = 0; round < 4000; ++round) {
        doc::Document document;
        for (auto n = 1 + Next(7); n; --n) {
            auto block = B(static_cast<Kind>(Next(7)), NoiseRuns(), Next(12), Next(2), Next(2) ? "c++" : "");
            if (block.kind == Kind::table)
                for (auto rows = Next(4); rows; --rows) {
                    auto& row = block.rows.emplace_back();
                    for (auto cells = Next(4); cells; --cells) row.push_back(NoiseRuns());
                }
            document.blocks.push_back(std::move(block));
        }
        if (!Next(20) && !document.blocks[0].runs.empty()) document.blocks[0].runs[0].text.push_back(static_cast<char>(0x80 + Next(128)));
        for (const auto syntax : syntaxes) {
            const auto first = mw::Encode(syntax, document), second = mw::Encode(syntax, document);
            Check(first.error == second.error && first.text == second.text, "encoding is not deterministic");
            if (!first) {
                Check((first.error == mw::Error::invalid_text || first.error == mw::Error::empty_document) && first.text.empty(), "unexpected failure");
                continue;
            }
            ++written;
            Check(first.text.back() == '\n' && first.text.find('\r') == std::string::npos && first.text.find('\x02') == std::string::npos, "stray control");
        }
    }
    Check(written > 25'000, "too few documents written");
}
void Registry() {
    registry::Registry formats;
    arken_fmt_markupw_register(formats);
    Check(formats.formats().size() == 8 && formats.encoders().size() == 8 && formats.decoders().empty() && formats.samples().empty(), "registration counts");
    for (const auto& info : formats.formats()) Check(!info.extensions.empty() && !info.mediaType.empty() && info.family == "markup", "format info");
    Check(formats.formatForFileName("a.ADOC") == formats.format("asciidoc") && formats.formatForFileName("a.asciidoc") == formats.format("asciidoc")
        && formats.formatForFileName("a.wiki") == formats.format("mediawiki") && formats.formatForFileName("a.org") == formats.format("org")
        && formats.formatForFileName("a.rst") == formats.format("rst") && formats.formatForFileName("a.textile") == formats.format("textile"), "extensions");
    // These writers have no reader here, so a test decoder that turns any source into the tour proves the route.
    registry::FormatInfo info;
    info.id = "tour"; info.name = "Tour"; info.family = "document"; info.extensions = {"tour"}; info.mediaType = "text/plain";
    formats.addFormat(info);
    registry::Decoder decoder;
    decoder.format = "tour"; decoder.model = "document";
    decoder.run = [](registry::Bytes, const registry::Options&, const registry::Limits&) {
        registry::Decoded decoded;
        decoded.model = registry::MakeModel(registry::kind::document, Tour());
        return decoded;
    };
    formats.addDecoder(decoder);
    const std::vector<std::byte> source{std::byte{'x'}};
    for (std::size_t i = 0; i < 8; ++i) {
        const auto converted = formats.convert("tour", names[i], source);
        Check(bool(converted) && converted.lossy && converted.route == "decode:document:encode", "route failed");
        const std::string text(reinterpret_cast<const char*>(converted.bytes.data()), converted.bytes.size());
        Equal(text, expectedTour[i], std::string(names[i]) + " route");
        Check(std::find(converted.report.begin(), converted.report.end(), std::pair<std::string, std::string>("written_links", "2")) != converted.report.end(), "report entry");
        registry::Options options;
        options.set("table_header", "false");
        const auto plain = formats.convert("tour", names[i], source, options);
        Check(bool(plain) && plain.bytes != converted.bytes, "table_header option");
        options.set("table_header", "maybe");
        Check(formats.convert("tour", names[i], source, options).failure->code == "invalid_options", "bad boolean accepted");
        options = {};
        options.set("quality", "5");
        Check(formats.convert("tour", names[i], source, options).failure->code == "invalid_options", "unknown option accepted");
        registry::Limits limits;
        limits.maximumOutputBytes = 10;
        Check(formats.convert("tour", names[i], source, {}, limits).failure->code == "output_limit", "registry output limit ignored");
    }
    for (const char* heading : {"h", "heading", "bold"})
        for (const char* escape : {"zero_width_space", "noparse", "plain", "entity"}) {
            registry::Options options;
            options.set("bbcode_heading", heading);
            options.set("bbcode_escape", escape);
            Check(bool(formats.convert("tour", "bbcode", source, options)), "bbcode options");
        }
    registry::Options options;
    options.set("bbcode_escape", "none");
    Check(formats.convert("tour", "bbcode", source, options).failure->code == "invalid_options", "bad choice accepted");
}
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(mw::revision).c_str()); return 0; }
        if (!std::strcmp(argv[i], "--print")) { // regenerates the text of expected.inc for review
            for (int k = 0; k < 2; ++k) {
                std::printf("%sconst char* const %s[8] = {\n", k ? "" : "// Reviewed output of every writer for Tour() and Literal() (markupw_tests.cpp --print).\n", k ? "expectedLiteral" : "expectedTour");
                for (const auto syntax : syntaxes) std::printf("R\"~~~~(%s)~~~~\",\n", mw::Encode(syntax, k ? Literal() : Tour()).text.c_str());
                std::printf("};\n");
            }
            return 0;
        }
    }
    try { Exact(); Hazards(); Review(); Reports(); Rejections(); Sweep(); Registry(); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("Markup writer checks passed: %u\n", checks);
    return 0;
}
