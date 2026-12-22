#include "arken_fmt_markupr_v1/markupr.hpp"
#include "arken_fmt_markupw_v1/markupw.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include "cases.inc"

namespace {
namespace mr = arken::fmt::markupr;
namespace mw = arken::fmt::markupw;
namespace doc = arken::document::v1;
namespace registry = arken::file_conversion::v1::registry;
using Kind = doc::BlockKind;
using mr::Syntax;
constexpr Syntax syntaxes[] = {Syntax::rst, Syntax::org, Syntax::mediawiki, Syntax::asciidoc, Syntax::textile};
constexpr const char* names[] = {"rst", "org", "mediawiki", "asciidoc", "textile"};
constexpr mw::Syntax writers[] = {mw::Syntax::rst, mw::Syntax::org, mw::Syntax::mediawiki, mw::Syntax::asciidoc, mw::Syntax::textile};
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
void Equal(const std::string& got, const std::string& want, const std::string& what) {
    ++checks;
    if (got != want) throw std::runtime_error(what + "\n--- want\n" + want + "\n--- got\n" + got + "\n---");
}
std::span<const std::byte> Bytes(const std::string& text) { return std::as_bytes(std::span(text)); }
mr::DecodeResult Read(Syntax syntax, const std::string& text, const mr::Limits& limits = {}) { return mr::Decode(syntax, Bytes(text), limits); }

// One line per block: kind and level, then the runs; {b}, {i}, {link} in front of a run.
std::string Show(const std::vector<doc::Run>& runs) {
    std::string out;
    for (const auto& run : runs) {
        std::string style;
        if (run.bold) style += 'b';
        if (run.italic) style += 'i';
        if (!run.link.empty()) style += "<" + run.link + ">";
        if (!style.empty() || &run != &runs.front()) out += "{" + style + "}";
        for (const char c : run.text) {
            if (c == '\n') out += "\\n";
            else out += c;
        }
    }
    return out;
}
std::string Show(const doc::Document& document) {
    std::string out;
    for (const auto& block : document.blocks) {
        switch (block.kind) {
        case Kind::paragraph: out += "p "; break;
        case Kind::heading: out += "h" + std::to_string(block.level) + " "; break;
        case Kind::list_item: out += (block.ordered ? "ol" : "ul") + std::to_string(block.level) + " "; break;
        case Kind::block_quote: out += "quote "; break;
        case Kind::thematic_break: out += "rule"; break;
        case Kind::code_block: out += "code(" + block.language + ") "; break;
        case Kind::table: out += "table"; break;
        }
        for (const auto& row : block.rows) {
            out += "\n  |";
            for (const auto& cell : row) out += " " + Show(cell) + " |";
        }
        out += Show(block.runs) + "\n";
    }
    return out;
}
std::string ShowCounts(const mr::Counts& counts) { // what was dropped or flattened
    std::string out;
    const auto entries = mr::Entries(counts);
    for (std::size_t i = 8; i < entries.size(); ++i) out += (out.empty() ? "" : " ") + std::string(entries[i].first) + "=" + std::to_string(entries[i].second);
    return out;
}

void Exact(bool print) {
    for (const auto& test : cases) {
        const auto syntax = syntaxes[test.syntax];
        const auto result = Read(syntax, test.source);
        if (print) {
            std::printf("    {%d, \"%s\",\nR\"~~~~(%s)~~~~\",\nR\"~~~~(%s)~~~~\",\n        \"%s\"},\n", test.syntax, test.name, test.source,
                Show(result.document).c_str(), ShowCounts(result.counts).c_str());
            continue;
        }
        const auto what = std::string(names[test.syntax]) + " " + test.name;
        Check(bool(result), what + " rejected");
        Equal(Show(result.document), test.model, what);
        Equal(ShowCounts(result.counts), test.counts, what + " counts");
        // Line ends, a byte order mark and a missing final line end change nothing.
        std::string windows = "\xEF\xBB\xBF";
        for (const char* c = test.source; *c; ++c) {
            if (*c == '\n') windows += '\r';
            windows += *c;
        }
        Equal(Show(Read(syntax, windows).document), test.model, what + " with CRLF");
    }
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
// What the writers express must come back unchanged, markup look-alikes included.
void WriterRoundTrip() {
    doc::Document tour;
    tour.blocks = {B(Kind::heading, {R("Tour & more")}, 1),
        B(Kind::paragraph, {R("Plain "), R("bold", true), R(", "), R("italic", false, true), R(" with mid"), R("wo", true),
            R("rd, a "), R("site", false, false, "https://example.org/a_b?x=1&y=2"), R(" and "), R("mail", false, false, "mailto:me@example.org"), R(".\nSecond line.")}),
        B(Kind::heading, {R("Lists")}, 2),
        B(Kind::list_item, {R("one")}), B(Kind::list_item, {R("one a")}, 1, true), B(Kind::list_item, {R("one b")}, 1, true), B(Kind::list_item, {R("deep")}, 2),
        B(Kind::list_item, {R("two")}), B(Kind::list_item, {R("first")}, 0, true), B(Kind::list_item, {R("second")}, 0, true),
        B(Kind::block_quote, {R("Quoted one.")}), B(Kind::block_quote, {R("Quoted "), R("two", false, true), R(".")}),
        B(Kind::code_block, {R("if a < b:\n    print(\"*x*\")\n\nend")}, 0, false, "python"),
        T({{{R("Name")}, {R("Value")}}, {{R("a|b")}, {R("1", true)}}, {{R("c")}, {R("x y")}}}),
        B(Kind::code_block, {R("raw\n\n  text")}),
        B(Kind::thematic_break, {}),
        P("End.")};
    doc::Document literal;
    for (const char* text : {"*b* _i_ `c` **x** a_b [l](u) {m} <t> & &amp; http://x.org me@x.org", "1. one", "- dash", "# hash", "= eq =", "| a | b |", "----", "> quote",
             "h1. head", "[b]no[/b] [[w]] {{t}} ''q'' //s// ~~d~~ %%n%% $x$ \\alpha C:\\dir (c) -> ...", ".. note:: x", "text::", ":field: x", "+ plus", "a :: b", "NOTE: x",
             "!pic.png! @code@ \"a\":http://b.c", "|x| [1]_ word_ `y`_", "{| table", "; term : def", "* star", ". dot", "\xE6\x97\xA5\xE6\x9C\xAC **\xE8\xAA\x9E**"}) literal.blocks.push_back(P(text));
    for (std::size_t i = 0; i < 5; ++i)
        for (const auto* document : {&tour, &literal}) {
            const auto written = mw::Encode(writers[i], *document);
            Check(bool(written), "writer failed");
            const auto read = Read(syntaxes[i], written.text);
            Check(bool(read), "written text rejected");
            Equal(Show(read.document), Show(*document), std::string(names[i]) + " round trip of\n" + written.text);
        }
}

std::uint64_t Next(std::uint64_t& state) {
    state ^= state << 13; state ^= state >> 7; state ^= state << 17;
    return state;
}
constexpr const char* fragments[] = {"*", "**", "_", "__", "`", "``", "=", "==", "''", "'''", "[[", "]]", "[", "]", "{{", "}}", "{|", "|}", "|-", "|", "||", "!", "!!", "<", ">", "<ref>", "</ref>",
    "<pre>", "</pre>", "<nowiki>", "</nowiki>", "<br>", "<!--", "-->", "http://a.b", "word", " ", "  ", "\n", "\n\n", "\n   ", "::", ".. ", "- ", "1. ", "# ", "* ", "+---+", "| x |", "=====",
    "-----", "~~~~~", "|===", "----", "....", "____", "\n+\n", "[source,x]", "#+BEGIN_SRC a", "#+END_SRC", "#+BEGIN_QUOTE", "#+END_QUOTE", ":END:", ":A:", "\\", "&amp;", "&#65;", "\xC3\xA9", "\xE6\x97\xA5",
    "bc.. ", "bq. ", "h1. ", "\"a\":", "@", "%", "+", "~", "^", "-", "(", ")", "`_", "__ x", ".. |a| replace:: |a|", ".. _a: b_", "ifdef::x[]", "endif::[]", ":x: {x}{x}", "{x}", "\t", ".. list-table::\n\n   * - "};
std::string Hostile(std::uint64_t& state) {
    std::string text;
    const auto count = 1 + Next(state) % 60;
    for (std::uint64_t i = 0; i < count; ++i) text += fragments[Next(state) % std::size(fragments)];
    return text;
}
void Valid(const mr::DecodeResult& result, const std::string& what) {
    if (!result) {
        Check(result.document.blocks.empty() && !mr::ErrorCode(result.error).empty(), what + ": partial result");
        return;
    }
    Check(!result.document.blocks.empty(), what + ": empty success");
    for (const auto& block : result.document.blocks)
        Check(block.kind != Kind::heading || (block.level >= 1 && block.level <= 6), what + ": heading level");
    // The writers validate UTF-8 and the model.
    const auto written = mw::Encode(mw::Syntax::rst, result.document);
    Check(bool(written) || written.error == mw::Error::empty_document, what + ": model refused by a writer");
}
void Sweeps() {
    std::uint64_t state = 0x9E3779B97F4A7C15ull;
    for (int round = 0; round < 3000; ++round) {
        const auto text = Hostile(state);
        for (std::size_t i = 0; i < 5; ++i) {
            const auto first = Read(syntaxes[i], text);
            Valid(first, names[i]);
            const auto second = Read(syntaxes[i], text);
            Check(first.error == second.error && Show(first.document) == Show(second.document) && ShowCounts(first.counts) == ShowCounts(second.counts), "not deterministic");
        }
    }
    for (const auto& test : cases) {
        const std::string source = test.source;
        for (std::size_t cut = 0; cut < source.size(); ++cut) Valid(Read(syntaxes[test.syntax], source.substr(0, cut)), "truncated");
        for (int round = 0; round < 200; ++round) {
            auto text = source;
            for (std::uint64_t k = 0, n = 1 + Next(state) % 4; k < n && !text.empty(); ++k) {
                const auto at = Next(state) % text.size();
                switch (Next(state) % 4) {
                case 0: text[at] = static_cast<char>(Next(state)); break;
                case 1: text.erase(at, 1 + Next(state) % 8); break;
                case 2: text.insert(at, fragments[Next(state) % std::size(fragments)]); break;
                default: text.insert(at, text.substr(Next(state) % text.size(), 1 + Next(state) % 40)); break;
                }
            }
            Valid(Read(syntaxes[test.syntax], text), "mutated");
        }
    }
}

std::string Repeat(std::string_view piece, std::size_t bytes) {
    std::string out;
    while (out.size() < bytes) out += piece;
    return out;
}
// Repeated openings and deep nesting end quickly: with a model or with a typed failure.
void Pathological() {
    const auto started = std::chrono::steady_clock::now();
    std::vector<std::string> inputs;
    for (const char* piece : {"*a ", "**a ", "`a ", "``a ", "_a ", "'' ", "'''a ", "[[a ", "[[a|", "[http://a ", "{{", "{{{", "}}", "<ref>", "<pre>", "<!-- ", "<nowiki>", "|a ", "[a ", "\"a ", "!a ", "@a ",
             "==a ", "+a ", "++a ", "$$a ", "<<a ", "\"`a ", "link:a[", "http://a[", "image:a[", "pass:[", "((", "a_ ", "`a <", ":r:`a ", "\\", "\\*a ", "*a*", "a@b", "#+BEGIN_X\n", "#+BEGIN_SRC a\n", ":A:\n", "- a\n",
             "[[a][", "@@a:", "<<a", "|\n", "|a|b\n", "||", "|-\n", "{|\n", "{|\n|\n", "----\na\n", "====\n", "____\n", "|===\n|a\n", "ifdef::a[]\n", "a::\n", "a::\n  b\n", ".. a::\n", ".. |a| image:: b\n", ".. _a: b\n", "::\n\n",
             "+--+\n", "+-+-+\n| | |\n", "== ==\na\n", "- - ", "* a\n  * b\n", "bc.. a\n\n", "[a]http://b\n", "- a := b\n", "&", "&amp;", "<b>", "<i ", "\n", " a\n", "a\n b\n", "(a ", "\"a\":", "\xE6\x97\xA5", ">", "> ", "|x| ", ":a: b\n", "__ a\n", "a__ "})
        inputs.push_back(Repeat(piece, 200'000));
    std::string deep;
    for (std::size_t i = 0; i < 400; ++i) deep += std::string(i, ' ') + "- a\n";
    inputs.push_back(deep);
    deep.clear();
    for (std::size_t i = 0; i < 400; ++i) deep += std::string(i + 1, '*') + " a\n";
    inputs.push_back(deep);
    inputs.push_back(Repeat("*_", 100'000) + "a" + Repeat("_*", 100'000));
    inputs.push_back(Repeat("[[", 100'000) + "a" + Repeat("]]", 100'000));
    inputs.push_back(Repeat("{{a", 100'000) + Repeat("}}", 100'000));
    inputs.push_back("+" + std::string(3000, '-') + "+\n" + Repeat("|" + std::string(3000, ' ') + "|\n", 600'000) + "+" + std::string(3000, '-') + "+\n");
    std::string dense;
    for (int i = 0; i < 300; ++i) dense += Repeat("+-", 600) + "+\n" + Repeat("| ", 600) + "|\n";
    inputs.push_back(dense + Repeat("+-", 600) + "+\n");
    inputs.push_back(Repeat("= ", 2000) + "\n" + Repeat("a ", 2000) + "\n" + Repeat("= ", 2000) + "\n");
    std::string doubling = ":a0: xxxxxxxxxx\n";
    for (int i = 1; i < 40; ++i) doubling += ":a" + std::to_string(i) + ": {a" + std::to_string(i - 1) + "}{a" + std::to_string(i - 1) + "}\n";
    inputs.push_back(doubling + "\n{a39}\n");
    std::string laughs = ".. |a0| replace:: ha\n";
    for (int i = 1; i < 30; ++i) laughs += ".. |a" + std::to_string(i) + "| replace:: |a" + std::to_string(i - 1) + "| |a" + std::to_string(i - 1) + "|\n";
    inputs.push_back(laughs + "\n|a29|\n");
    inputs.push_back("{|\n! colspan=99999999 rowspan=99999999 | a\n" + Repeat("|-\n| rowspan=65535 colspan=1000 | x\n", 20'000) + "|}\n");
    inputs.push_back("|===\n" + Repeat("1000.1000+|x\n", 20'000) + "|===\n");
    inputs.push_back("|\\1000/1000. a|\n" + Repeat("|\\1000/1000. a|\n", 20'000));
    for (std::size_t k = 0; k < inputs.size(); ++k)
        for (std::size_t i = 0; i < 5; ++i) {
            const auto before = std::chrono::steady_clock::now();
            const auto result = Read(syntaxes[i], inputs[k]);
            const auto took = std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
            Check(bool(result) || result.error == mr::Error::complexity_limit || result.error == mr::Error::item_limit || result.error == mr::Error::empty_document
                || result.error == mr::Error::text_limit || result.error == mr::Error::line_limit, "pathological input: unexpected failure");
            if (std::getenv("ARKEN_MARKUPR_TIMES") && (took > 0.05 || result.error == mr::Error::complexity_limit))
                std::printf("%s %zu %.3f s %s %.12s\n", names[i], k, took, std::string(mr::ErrorCode(result.error)).c_str(), inputs[k].c_str());
        }
    Check(std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() < 300, "pathological inputs are too slow");
}

void Rejections() {
    const auto error = [](const std::string& text, const mr::Limits& limits = {}) { return Read(Syntax::rst, text, limits).error; };
    Check(error("") == mr::Error::empty_document && error(" \n\n\t") == mr::Error::empty_document && error(".. comment\n") == mr::Error::empty_document, "empty document accepted");
    Check(error("----\n") == mr::Error::empty_document, "rule alone accepted");
    for (const char* text : {"\xFF", "a\xC3", "\xC0\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xE0\x80\x80", "caf\xE9 x"}) Check(error(text) == mr::Error::invalid_text, "invalid UTF-8 accepted");
    Check(error(std::string("a\0b", 3)) == mr::Error::invalid_text, "NUL accepted");
    for (std::size_t i = 0; i < 5; ++i) {
        const std::string text = "alpha\n\nbeta *x* gamma\n\ndelta\n";
        mr::Limits limits;
        limits.maximumSourceBytes = text.size();
        Check(bool(Read(syntaxes[i], text, limits)), "source limit boundary");
        limits.maximumSourceBytes = text.size() - 1;
        Check(Read(syntaxes[i], text, limits).error == mr::Error::source_limit, "source limit ignored");
        // The smallest admitted value of each budget, and one below it.
        const auto boundary = [&](std::uint64_t mr::Limits::* field, mr::Error expected) {
            std::uint64_t low = 0, high = 1'000'000;
            while (low + 1 < high) {
                const auto middle = (low + high) / 2;
                mr::Limits tried;
                tried.*field = middle;
                const auto result = Read(syntaxes[i], text, tried);
                Check(bool(result) || result.error == expected, "unexpected failure below a limit");
                (result ? high : low) = middle;
            }
            Check(high > 2 && high < 1000, "limit is not effective");
        };
        boundary(&mr::Limits::maximumItems, mr::Error::item_limit);
        boundary(&mr::Limits::maximumTextBytes, mr::Error::text_limit);
        boundary(&mr::Limits::maximumLines, mr::Error::line_limit);
    }
    for (std::uint32_t i = 0; i <= static_cast<std::uint32_t>(mr::Error::allocation_failed); ++i)
        Check(mr::ErrorCode(static_cast<mr::Error>(i)) != "unknown" && !mr::ErrorMessage(static_cast<mr::Error>(i)).empty(), "error without a name");
    Check(Read(Syntax::rst, "a\x01 b\x7F\n").counts.controlCharactersDropped == 2, "controls are not counted");
}

// Found by review: content lost, misplaced or run together, and small sources that asked for much memory or time.
void Regressions() {
    const auto model = [](Syntax syntax, const std::string& text, const std::string& expected) {
        const auto result = Read(syntax, text);
        Check(bool(result), "rejected: " + text);
        Equal(Show(result.document), expected, "regression " + text);
        return ShowCounts(result.counts);
    };
    // A separator of several bytes used to split its characters.
    (void)model(Syntax::asciidoc, "[separator=\xC2\xA6]\n|===\n\xC2\xA6 one \xC2\xA6 two | x\n\xC2\xA6 three \\\xC2\xA6 y \xC2\xA6 f\xC2\xA2\n|===\n", "table\n  | one | two | x |\n  | three \xC2\xA6 y | f\xC2\xA2 |\n");
    (void)model(Syntax::asciidoc, "[format=csv,separator=\xC2\xA6]\n|===\na\xC2\xA6\"b\xC2\xA6 c\"\n|===\n", "table\n  | a | b\xC2\xA6 c |\n");
    (void)model(Syntax::asciidoc, "[format=csv,separator=\\t]\n|===\na\tb\n|===\n", "table\n  | a | b |\n");
    // Block titles without a block of their own, comment styles, styles without effect.
    Equal(model(Syntax::asciidoc, ".One\n== Sec\n\n.Two\n'''\n\n[comment]\nhidden\n\n[abstract]\nshown\n\n.Three\n", "p One\nh2 Sec\np Two\nrule\np shown\np Three\n"),
        "comments_dropped=1 attributes_dropped=1 captions_kept=3", "asciidoc counts");
    // Rows shorter than a span from above keep the later rows in their columns; rows without cells do not exist.
    (void)model(Syntax::mediawiki, "{|\n| a || b || rowspan=2 | R\n|-\n| only\n|-\n| x || y || z\n|}\n", "table\n  | a | b | R |\n  | only |  |  |\n  | x | y | z |\n");
    (void)model(Syntax::mediawiki, "{|\n| a || rowspan=2 | b\n|-\n|-\n| c\n|-\n| d || e\n|}\n", "table\n  | a | b |\n  | c |  |\n  | d | e |\n");
    (void)model(Syntax::mediawiki, "{|\n! a || b !! c !! d || e\n|}\n", "table\n  | a | b | c | d | e |\n");
    (void)model(Syntax::mediawiki, "<table><tr><td>1</td><td>2</td></tr></table>\n", "p 1 2\n");
    Equal(model(Syntax::mediawiki, "a\n\n [[Category:A]]\n \nb\n", "p a\np b\n"), "metadata_dropped=1", "category counted once");
    // Text taken out of the source must come back wherever it stood.
    (void)model(Syntax::textile, "\"a\":<notextile>http://q</notextile> @<notextile>c</notextile>@ ==<notextile>z</notextile>==\n\nnotextile. n <notextile>k</notextile>\n", "p {<http://q>}a{} c z\np n k\n");
    (void)model(Syntax::textile, "<table><tr><td>1</td><td>2</td></tr></table>\n", "p 1 2\n");
    (void)model(Syntax::org, "- * foo\n- b\n", "ul0 * foo\nul0 b\n");
    (void)model(Syntax::rst, "Use :ref:` then `link <http://x.org>`_.\n\n\\\xC2\xAB*foo* bar\n", "p Use :ref:` then {<http://x.org>}link{}.\np \xC2\xAB{i}foo{} bar\n");
    Equal(model(Syntax::rst, ".. list-table:: T\n   :widths: 1 2\n\n   * - a\n     - b\n", "p T\ntable\n  | a | b |\n"), "attributes_dropped=1 captions_kept=1", "list-table options");

    // 400 kB that asked for 3 GB: every chained target name holds a copy of the address.
    std::string chain;
    for (int i = 0; i < 10'000; ++i) chain += ".. _a" + std::to_string(i) + ":\n";
    Check(Read(Syntax::rst, chain + ".. _x: http://" + std::string(300'000, 'y') + "\n\ntext\n").error == mr::Error::text_limit, "chained targets are not bounded");
    // 64 kB that asked for 1 GB: short rows are padded to the width of the drawing.
    const std::string border = "+" + std::string(16'000, '-') + "+\n";
    const auto grid = Read(Syntax::rst, border + Repeat("|\n", 32'000) + border).error;
    Check(grid == mr::Error::text_limit || grid == mr::Error::complexity_limit, "grid padding is not bounded");
    // Quadratic scans.
    const auto started = std::chrono::steady_clock::now();
    (void)Read(Syntax::mediawiki, "{|\n!" + Repeat("a||", 1'800'000) + "\n|}\nx\n");
    (void)Read(Syntax::mediawiki, "x" + Repeat(" <!---->", 3'200'000) + "y\n");
    Check(std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() < 60, "quadratic scan");
}

void Registry() {
    // In the server arken_fmt_markupw_v1 registers the formats; the readers alone need stubs.
    registry::Registry stubs;
    for (const char* name : names) {
        registry::FormatInfo info;
        info.id = name; info.name = name; info.family = "markup"; info.extensions = {name}; info.mediaType = "text/plain";
        stubs.addFormat(std::move(info));
    }
    registry::Encoder text;
    text.format = "org"; text.model = "document";
    text.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded result;
        for (const char c : Show(registry::ModelAs<doc::Document>(model))) result.bytes.push_back(static_cast<std::byte>(c));
        return result;
    };
    stubs.addEncoder(std::move(text));
    arken_fmt_markupr_register(stubs);
    Check(stubs.decoders().size() == 5 && stubs.samples().size() == 5 && stubs.formats().size() == 5, "unexpected registration");
    for (const auto& sample : stubs.samples()) Check(bool(stubs.convert(sample.format, "org", sample.bytes)), "sample rejected");

    registry::Registry formats;
    arken_fmt_markupw_register(formats);
    arken_fmt_markupr_register(formats);
    for (const auto& sample : formats.samples())
        for (const auto& target : formats.formats()) {
            const auto what = sample.format + " to " + target.id;
            const auto converted = formats.convert(sample.format, target.id, sample.bytes);
            Check(bool(converted) && converted.route == "decode:document:encode", what);
            Check(converted.bytes == formats.convert(sample.format, target.id, sample.bytes).bytes, what + " is not deterministic");
            // Reading the result again gives the same model text.
            for (std::size_t i = 0; i < 5; ++i) {
                if (target.id != names[i]) continue;
                const auto again = formats.convert(target.id, "rst", converted.bytes);
                const auto direct = formats.convert(sample.format, "rst", sample.bytes);
                Check(bool(again), what + " back");
                Equal(std::string(reinterpret_cast<const char*>(again.bytes.data()), again.bytes.size()),
                    std::string(reinterpret_cast<const char*>(direct.bytes.data()), direct.bytes.size()), what + " and back");
            }
        }
    const auto& sample = formats.samples().front();
    registry::Options options;
    options.set("quality", "5");
    Check(formats.convert("rst", "org", sample.bytes, options).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits;
    limits.maximumItems = 3;
    Check(formats.convert("rst", "org", sample.bytes, {}, limits).failure->code == "item_limit", "registry item limit ignored");
    limits = {};
    limits.maximumModelBytes = 64;
    Check(formats.convert("rst", "org", sample.bytes, {}, limits).failure->code == "text_limit", "registry model limit ignored");
    const std::byte bad[] = {std::byte{0xff}, std::byte{0xfe}};
    Check(formats.convert("org", "rst", bad).failure->code == "invalid_text", "invalid text accepted");
}
}
int main(int argc, char** argv) {
    bool print = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(mr::revision).c_str());
            return 0;
        }
        if (!std::strcmp(argv[i], "--print")) print = true; // regenerate cases.inc, then review it
    }
    try {
        Exact(print);
        if (print) return 0;
        WriterRoundTrip();
        Rejections();
        Regressions();
        Registry();
        Sweeps();
        Pathological();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Markup reader checks passed: %u\n", checks);
    return 0;
}
