#include "arken_document_extraction_v1/text_documents.hpp"
#include "arken_fmt_texw_v1/texw.hpp"
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>

namespace {
namespace texw = arken::fmt::texw;
namespace doc = arken::document::v1;
namespace registry = arken::file_conversion::v1::registry;
using Kind = doc::BlockKind;
using texw::Format;
constexpr Format formats[] = {Format::latex, Format::typst, Format::docbook, Format::man};
constexpr const char* suffixes[] = {"tex", "typ", "dbk", "man"};
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
void Equal(const std::string& actual, const std::string& expected, const std::string& what) {
    ++checks;
    if (actual != expected) throw std::runtime_error(what + "\n--- expected\n" + expected + "\n--- actual\n" + actual);
}
doc::Run R(std::string text, bool bold = false, bool italic = false, std::string link = {}) { return {std::move(text), std::move(link), bold, italic}; }
doc::Block B(Kind kind, std::vector<doc::Run> runs, unsigned level = 0, bool ordered = false) {
    doc::Block block;
    block.kind = kind;
    block.level = static_cast<std::uint8_t>(level);
    block.ordered = ordered;
    block.runs = std::move(runs);
    return block;
}
doc::Block P(std::string text) { return B(Kind::paragraph, {R(std::move(text))}); }
doc::Block Code(std::string text, std::string language = {}) {
    auto block = B(Kind::code_block, {R(std::move(text))});
    block.language = std::move(language);
    return block;
}
doc::Block T(std::vector<doc::Row> rows) {
    doc::Block block;
    block.kind = Kind::table;
    block.rows = std::move(rows);
    return block;
}
doc::Cell C(std::string text) { return {R(std::move(text))}; }
doc::Document D(std::vector<doc::Block> blocks) { return {std::move(blocks)}; }

enum class Use : std::uint8_t { command, amssymb, declare };
struct Symbol { char32_t character; std::string_view latex; Use use; };
constexpr Symbol symbols[] = {
#include "arken_fmt_texw_v1/src/latex_symbols.inc"
};
std::string Utf8(char32_t c) {
    std::string out;
    if (c < 0x80) out.push_back(static_cast<char>(c));
    else if (c < 0x800) out = {static_cast<char>(0xC0u | (c >> 6)), static_cast<char>(0x80u | (c & 0x3Fu))};
    else out = {static_cast<char>(0xE0u | (c >> 12)), static_cast<char>(0x80u | ((c >> 6) & 0x3Fu)), static_cast<char>(0x80u | (c & 0x3Fu))};
    return out;
}
constexpr const char* special = "\\ { } $ & # % _ ^ ~ < > | \" ' ` @ * [x] (y) --- -- a-b -1 -? ... // /* */ http://x.example/a_b << >> ,, '' `` = + / ;";

doc::Document Tour() {
    return D({
        B(Kind::heading, {R("Report on "), R("Things", false, true), R(" & More")}, 1),
        B(Kind::paragraph, {R("Plain "), R("bold", true), R(" and "), R("italic", false, true), R(", "), R("bold", true), R(" both", true, true),
            R(". See "), R("the "), R("site", true, false, "https://example.org/a?b=1&c=%20#top"), R(" (or "), R("mail", false, false, "mailto:a@b.example"), R(").")}),
        B(Kind::heading, {R("Lists")}, 2),
        B(Kind::list_item, {R("One")}, 0),
        B(Kind::list_item, {R("first")}, 1, true),
        B(Kind::list_item, {R("second\nline")}, 1, true),
        B(Kind::list_item, {R("[Two]")}, 0),
        B(Kind::list_item, {R("1. three")}, 0, true),
        B(Kind::heading, {R("Data")}, 3),
        T({{C("Name"), C("Value")}, {C("a|b"), {R("x", true), R(" [y]")}}, {C(".TE")}}),
        B(Kind::block_quote, {R("To be,\nor not.")}),
        B(Kind::block_quote, {R("Second.")}),
        B(Kind::thematic_break, {}),
        Code("int main() {\n\treturn 0; // `x` \\n\n}\n\n.dot 'q' <a&b>\n", "c++"),
    });
}
std::string Wrapped(const std::string& body, const std::string& packages = {}) {
    return "\\documentclass{article}\n\\usepackage{iftex}\n\\ifPDFTeX\n\\usepackage[T1]{fontenc}\n\\usepackage[utf8]{inputenc}\n\\usepackage{textcomp}\n"
           "\\else\n\\usepackage{fontspec}\n\\fi\n\\IfFileExists{lmodern.sty}{\\usepackage{lmodern}}{}\n" + packages
        + "\\setcounter{secnumdepth}{-\\maxdimen}\n\\begin{document}\n" + body + "\n\\end{document}\n";
}

std::string Text(Format format, const doc::Document& document, const texw::Options& options = {}) {
    const auto written = texw::Write(format, document, options);
    Check(bool(written), "write failed: " + std::string(texw::ErrorCode(written.error)));
    Check(texw::Write(format, document, options).text == written.text, "output is not deterministic");
    return written.text;
}
std::string Latex(const doc::Document& document) {
    texw::Options options;
    options.fragment = true;
    return Text(Format::latex, document, options);
}
std::string Man(const doc::Document& document) {
    auto text = Text(Format::man, document);
    const std::string head = ".TH \"document\" \"1\"\n", preprocess = "'\\\" t\n";
    if (text.starts_with(preprocess)) text.erase(0, preprocess.size());
    Check(text.starts_with(head), "title line");
    return text.substr(head.size());
}
std::string Docbook(const doc::Document& document) {
    auto text = Text(Format::docbook, document);
    const auto at = text.find("</info>\n") + 8;
    return text.substr(at, text.size() - at - 11);
}
void Escaping() {
    const auto s = D({P(special)});
    Equal(Latex(s), R"(\textbackslash{} \{ \} \$ \& \# \% \_ \textasciicircum{} \textasciitilde{} \textless{} \textgreater{} \textbar{} \textquotedbl{} \textquotesingle{} \textasciigrave{} @ * [x] (y) -\/-\/- -\/- a-b -1 -? ... // /* */ http://x.example/a\_b \textless{}\/\textless{} \textgreater{}\/\textgreater{} ,\/, \textquotesingle{}\/\textquotesingle{} \textasciigrave{}\/\textasciigrave{} = + / ;
)", "LaTeX specials");
    Equal(Text(Format::typst, s), R"(\\ { } \$ & \# % \_ ^ \~ \< > | \" \' \` \@ \* \[x\] (y) \-\-\- \-\- a-b \-1 \-? \.\.\. \/\/ \/\* \*\/ http:\/\/x.example/a\_b \<\< >> ,, \'\' \`\` \= \+ \/ ;
)", "Typst specials");
    Equal(Docbook(s), "<para>\\ { } $ &amp; # % _ ^ ~ &lt; &gt; | &quot; ' ` @ * [x] (y) --- -- a-b -1 -? ... // /* */ http://x.example/a_b &lt;&lt; &gt;&gt; ,, '' `` = + / ;</para>\n", "DocBook specials");
    Equal(Man(s), R"(.PP
\(rs { } $ & # % _ \(ha \(ti < > | " \(aq \(ga @ * [x] (y) \-\-\- \-\- a\-b \-1 \-? ... // /* */ http://x.example/a_b << >> ,, \(aq\(aq \(ga\(ga = + / ;
)", "man specials");
    // Unicode: commands from the table, UTF-8 for the rest.
    const auto u = D({P("caf\u00e9 \u2013 \u201cx\u201d \u2019 \u00a9 stra\u00dfe \u20ac5\u00a0k \u03b1\u0391 \u2264 \u211d \u4e2d")});
    Equal(Latex(u), "caf\u00e9 -- \\textquotedblleft{}x\\textquotedblright{} \\textquoteright{} \\copyright{} stra\\ss{}e \u20ac5~k \\ensuremath{\\alpha}\u0391 \\ensuremath{\\leq} \\ensuremath{\\mathbb{R}} \u4e2d\n", "LaTeX Unicode");
    Equal(Man(u), ".PP\ncaf\\[u00E9] \\(en \\(lqx\\(rq \\(cq \\[u00A9] stra\\[u00DF]e \\[u20AC]5\\ k \\[u03B1]\\[u0391] \\[u2264] \\[u211D] \\[u4E2D]\n", "man Unicode");
    const auto written = texw::Write(Format::latex, u);
    Check(written.counts.unicodeEngineCharacters == 1, "one character needs a Unicode engine"); // U+0391 is declared
    Equal(written.text, "% !TEX program = lualatex\n\\documentclass{article}\n\\usepackage{iftex}\n\\ifPDFTeX\n\\usepackage[T1]{fontenc}\n\\usepackage[utf8]{inputenc}\n\\usepackage{textcomp}\n"
        "\\DeclareUnicodeCharacter{0391}{\\ensuremath{\\mathrm{A}}}\n\\else\n\\usepackage{fontspec}\n\\fi\n\\IfFileExists{lmodern.sty}{\\usepackage{lmodern}}{}\n"
        "\\usepackage{amssymb}\n\\setcounter{secnumdepth}{-\\maxdimen}\n\\begin{document}\n" + Latex(u) + "\n\\end{document}\n", "LaTeX preamble");
    for (const auto& symbol : symbols) {
        const auto text = Latex(D({P(Utf8(symbol.character) + "x")}));
        Equal(text, (symbol.use == Use::declare ? Utf8(symbol.character) : std::string(symbol.latex)) + "x\n", "symbol table");
    }
    Equal(Latex(D({P("\u2013\u2014- ?` ,\u201e")})), "--\\/---\\/- ?\\/\\textasciigrave{} ,\u201e\n", "LaTeX ligatures");
    Equal(Latex(D({P("a-\n-b")})), "a-\\\\\n-b\n", "no \\/ after a line break");
    // The Latin Extended-A letters pdfLaTeX does not define; their neighbours it does.
    for (const char32_t c : {0x126, 0x127, 0x138, 0x13F, 0x140, 0x149, 0x166, 0x167, 0x17F})
        for (const auto& d : {D({P(Utf8(c))}), D({Code(Utf8(c))})})
            Check(texw::Write(Format::latex, d).counts.unicodeEngineCharacters == 1, "letter without a T1 definition");
    Check(texw::Write(Format::latex, D({P("\u0125\u0128\u0137\u0139\u013E\u0148\u014A\u0165\u0168\u017E")})).counts.unicodeEngineCharacters == 0, "T1 letters");
    // The contents entry of a heading with a link repeats its text, not its count.
    Check(texw::Write(Format::latex, D({B(Kind::heading, {R("\u0416", false, false, "http://a.example")}, 1)})).counts.unicodeEngineCharacters == 1, "heading counted twice");
    // Readers take what follows a bare \- for its argument.
    Equal(Latex(D({P("a\u00AD12 \u00AD[y]")})), "a\\-{}12 \\-{}[y]\n", "soft hyphen");
    // A code line beyond TeX's input buffer cannot be verbatim.
    Check(Latex(D({Code(std::string(60000, 'x'))})).starts_with("\\begin{verbatim}"), "long code line");
    const auto lengthy = Latex(D({Code("a\n" + std::string(250000, 'x'))}));
    Check(lengthy.starts_with("\\begin{flushleft}"), "overlong code line");
    for (std::size_t at = 0; at < lengthy.size();) {
        const auto end = lengthy.find('\n', at);
        Check(end - at < 61000, "overlong LaTeX line");
        at = end + 1;
    }
    Check(Latex(D({P("a-"), Code("-\\end{verbatim}")})).find("\\ttfamily\n-\\textbackslash{}") != std::string::npos, "no \\/ at the start of code");
    // Whatever would start a construct at the start of a line or argument.
    const std::pair<const char*, const char*> typst[] = {{"= a", "\\= a"}, {"- a", "\\- a"}, {"+ a", "\\+ a"}, {"/ a: b", "\\/ a: b"}, {"12. a", "12\\. a"}, {"a 1. b", "a 1. b"},
        {"a\n- b\n3. c", "a \\\n\\- b \\\n3\\. c"}};
    for (const auto& [text, expected] : typst) Equal(Text(Format::typst, D({P(text)})), std::string(expected) + "\n", "Typst line start");
    Equal(Latex(D({B(Kind::list_item, {R("[a] b\n*c\n[d]")})})), "\\begin{itemize}\n\\item {[}a] b\\\\\n{*}c\\\\\n{[}d]\n\\end{itemize}\n", "LaTeX optional arguments");
    Equal(Man(D({P(".a\n'b\n..c")})), ".PP\n\\&.a\n.br\n\\(aqb\n.br\n\\&..c\n", "man control lines");
}
void Inlines() {
    // Emphasis inside words, next to punctuation, nested, and around whitespace.
    const auto d = D({B(Kind::paragraph, {R("a"), R("b", true), R("c "), R(" d ", true), R("e", true, true), R(" ", false, true), R("(f)", false, true), R("(g)")})});
    Equal(Latex(d), "a\\textbf{b}c \\textbf{d \\textit{e}} \\textit{(f)}(g)\n", "LaTeX emphasis");
    Equal(Text(Format::typst, d), "a#strong[b]c *d _e_* _(f)_(g)\n", "Typst emphasis");
    Equal(Docbook(d), "<para>a<emphasis role=\"strong\">b</emphasis>c <emphasis role=\"strong\">d <emphasis>e</emphasis></emphasis> <emphasis>(f)</emphasis>(g)</para>\n", "DocBook emphasis");
    Equal(Man(d), ".PP\na\\fBb\\fPc \\fBd \\fP\\f(BIe\\fP \\fI(f)\\fP(g)\n", "man emphasis");
    Equal(Text(Format::typst, D({B(Kind::paragraph, {R("x"), R("y", true), R("(z)")})})), "x#strong[y];(z)\n", "Typst call boundary");
    Equal(Text(Format::typst, D({B(Kind::paragraph, {R("a/", true), R(" b")})})), "*a\\/* b\n", "Typst comment at a closing mark");
    Equal(Latex(D({B(Kind::heading, {R("a]"), R("b", true, false, "https://e.x/%20")}, 1)})), "\\section[{a]\\textbf{b}}]{a]\\href{https://e.x/\\%20}{\\textbf{b}}}\n", "LaTeX link in a heading");
    Equal(Latex(D({B(Kind::heading, {R("5%")}, 5), B(Kind::paragraph, {R("b", false, false, "https://e.x/")})})), "\\subparagraph{5\\%}\n\n\\leavevmode{}\\href{https://e.x/}{b}\n", "LaTeX link after a run-in heading");
    // Links: scheme policy, encoding, empty labels, runs sharing a target.
    const auto l = D({B(Kind::paragraph, {R("a", false, false, "HTTP://e.x/%41%zz\"{}\\ \u00e9"), R("b", true, false, "HTTP://e.x/%41%zz\"{}\\ \u00e9"), R(" "),
        R("c", false, false, "javascript:alert(1)"), R(" "), R("", false, false, "mailto:a_b@c.d"), R(" "), R("d", false, false, "#x")})});
    Equal(Latex(l), "\\href{HTTP://e.x/\\%41\\%25zz\\%22\\%7B\\%7D\\%5C\\%20\\%C3\\%A9}{a\\textbf{b}} c \\href{mailto:a_b@c.d}{a\\_b@c.d} d\n", "LaTeX links");
    Equal(Text(Format::typst, l), "#link(\"HTTP://e.x/%41%25zz%22%7B%7D%5C%20%C3%A9\")[a#strong[b]] c #link(\"mailto:a_b@c.d\")[a\\_b\\@c.d] d\n", "Typst links");
    Equal(Docbook(l), "<para><link xlink:href=\"HTTP://e.x/%41%25zz%22%7B%7D%5C%20%C3%A9\">a<emphasis role=\"strong\">b</emphasis></link> c <link xlink:href=\"mailto:a_b@c.d\">a_b@c.d</link> d</para>\n", "DocBook links");
    Equal(Man(l), ".PP\na\\fBb\\fP \\%(HTTP://e.x/%41%25zz%22%7B%7D%5C%20%C3%A9) c a_b@c.d d\n", "man links");
    for (const auto format : formats) Check(texw::Write(format, l).counts.linksDropped == 2, "dropped links are counted");
    // Whitespace, controls and malformed UTF-8.
    const auto w = D({P(std::string("  a\t b\r\nc\r\rd\x01\x7f") + "\xff\xc3 \xed\xa0\x80\xc0\x80 \ufeff\u0085 ")});
    const auto written = texw::Write(Format::docbook, w);
    Check(written.text.find("<literallayout>a b\nc\n\nd\uFFFD\uFFFD \uFFFD\uFFFD\uFFFD\uFFFD\uFFFD</literallayout>") != std::string::npos, "normalized text: " + written.text);
    Check(written.counts.controlCharactersDropped == 3 && written.counts.invalidBytesReplaced == 7, "character counts");
}
void Structure() {
    const auto item = [](const char* text, unsigned level, bool ordered) { return B(Kind::list_item, {R(text)}, level, ordered); };
    const auto lists = D({item("a", 3, false), item("b", 1, true), item("c", 1, true), item("d", 1, false), item("", 1, false), item("e", 0, false), P("p"), item("f", 0, true)});
    Equal(Latex(lists), "\\begin{itemize}\n\\item a\n\\begin{enumerate}\n\\item b\n\\item c\n\\end{enumerate}\n\\begin{itemize}\n\\item d\n\\end{itemize}\n\\item e\n\\end{itemize}\n\np\n\n\\begin{enumerate}\n\\item f\n\\end{enumerate}\n", "LaTeX lists");
    Equal(Text(Format::typst, lists), "- a\n  + b\n  + c\n  - d\n- e\n\np\n\n+ f\n", "Typst lists");
    Equal(Docbook(lists), "<itemizedlist>\n<listitem>\n<para>a</para>\n<orderedlist>\n<listitem>\n<para>b</para>\n</listitem>\n<listitem>\n<para>c</para>\n</listitem>\n</orderedlist>\n"
        "<itemizedlist>\n<listitem>\n<para>d</para>\n</listitem>\n</itemizedlist>\n</listitem>\n<listitem>\n<para>e</para>\n</listitem>\n</itemizedlist>\n<para>p</para>\n"
        "<orderedlist>\n<listitem>\n<para>f</para>\n</listitem>\n</orderedlist>\n", "DocBook lists");
    Equal(Man(lists), ".IP \\(bu 4\na\n.RS 4\n.IP 1. 4\nb\n.IP 2. 4\nc\n.RE\n.RS 4\n.IP \\(bu 4\nd\n.RE\n.IP \\(bu 4\ne\n.PP\np\n.IP 1. 4\nf\n", "man lists");
    auto counts = texw::Write(Format::typst, lists).counts;
    Check(counts.listLevelsAdjusted == 1 && counts.emptyBlocksSkipped == 1, "list counts");
    // LaTeX depth: four of a kind, six in all.
    doc::Document deep;
    for (unsigned i = 0; i < 9; ++i) deep.blocks.push_back(item("x", i, false));
    Check(texw::Write(Format::latex, deep).counts.listLevelsAdjusted == 5, "bullets nest four deep");
    deep.blocks.clear();
    for (unsigned i = 0; i < 9; ++i) deep.blocks.push_back(item("x", i, i % 2 == 1));
    Check(texw::Write(Format::latex, deep).counts.listLevelsAdjusted == 3, "lists nest six deep");
    Check(texw::Write(Format::docbook, deep).counts.listLevelsAdjusted == 0, "DocBook has no such limit");

    const auto h = [](const char* text, unsigned level) { return B(Kind::heading, {R(text)}, level); };
    const auto headings = D({P("intro"), h("A", 1), h("B", 3), P("b"), h("C", 2), h("D\nd", 6), h("E", 1)});
    Equal(Latex(headings), "intro\n\n\\section{A}\n\n\\subsubsection{B}\n\nb\n\n\\subsection{C}\n\n\\subparagraph{D d}\n\n\\section{E}\n", "LaTeX headings");
    Equal(Text(Format::typst, headings), "intro\n\n= A\n\n=== B\n\nb\n\n== C\n\n====== D d\n\n= E\n", "Typst headings");
    Equal(Docbook(headings), "<para>intro</para>\n<section>\n<title>A</title>\n<section>\n<title>B</title>\n<para>b</para>\n</section>\n<section>\n<title>C</title>\n<section>\n<title>D d</title>\n<para/>\n"
        "</section>\n</section>\n</section>\n<section>\n<title>E</title>\n<para/>\n</section>\n", "DocBook sections");
    Equal(Man(headings), ".PP\nintro\n.SH \"A\"\n.SS \"B\"\n.PP\nb\n.SS \"C\"\n.SS \"D d\"\n.SH \"E\"\n", "man headings");
    counts = texw::Write(Format::latex, headings).counts;
    Check(counts.headingLevelsMerged == 1 && counts.lineBreaksFlattened == 1, "LaTeX heading counts");
    texw::Options report;
    report.documentClass = "report";
    report.fragment = true;
    Check(Text(Format::latex, headings, report).find("\\chapter{A}\n\n\\subsection{B}") != std::string::npos, "report starts at chapters");

    const auto ragged = D({T({{C("a"), C("b"), C("c")}, {C("d")}, {C("e\nf"), C("")}})});
    Equal(Text(Format::typst, ragged), "#table(\n  columns: 3,\n  table.header([a], [b], [c]),\n  [d], [], [],\n  [e \\\n    f], [], [],\n)\n", "Typst table");
    Equal(Latex(ragged), "\\begin{center}\n\\begin{tabular}{p{\\dimexpr 0.333\\linewidth-2\\tabcolsep\\relax}p{\\dimexpr 0.333\\linewidth-2\\tabcolsep\\relax}p{\\dimexpr 0.333\\linewidth-2\\tabcolsep\\relax}}\n"
        "\\hline\na & b & c \\\\\n\\hline\nd &  &  \\\\\ne\\newline{}\nf &  &  \\\\\n\\hline\n\\end{tabular}\n\\end{center}\n", "LaTeX table");
    Equal(Docbook(ragged), "<informaltable>\n<tgroup cols=\"3\">\n<colspec/><colspec/><colspec/>\n<thead>\n<row><entry>a</entry><entry>b</entry><entry>c</entry></row>\n</thead>\n<tbody>\n"
        "<row><entry>d</entry><entry/><entry/></row>\n<row><entry><literallayout>e\nf</literallayout></entry><entry/><entry/></row>\n</tbody>\n</tgroup>\n</informaltable>\n", "DocBook table");
    Equal(Man(ragged), ".PP\n.TS\nlB lB lB\nl l l.\n\\&a\t\\&b\t\\&c\n_\n\\&d\t\t\nT{\ne\n.br\nf\nT}\t\t\n.TE\n", "man table");
    Check(texw::Write(Format::man, ragged).counts.raggedTableRows == 2, "ragged rows are counted");
    texw::Options plain;
    plain.tableHeader = false;
    Check(Text(Format::typst, ragged, plain).find("header") == std::string::npos && Text(Format::docbook, ragged, plain).find("thead") == std::string::npos, "table_header=false");
    Check(Docbook(D({T({{C("x")}})})).find("<tbody>\n<row><entry>x</entry></row>") != std::string::npos, "a single row is no header");
    auto tall = T({});
    for (int i = 0; i < 31; ++i) tall.rows.push_back({C("x")});
    Check(Text(Format::latex, D({tall})).find("\\usepackage{longtable}\n") != std::string::npos && Latex(D({tall})).find("\\endhead") != std::string::npos, "tall tables are longtable");
    tall.rows.pop_back();
    Check(Text(Format::latex, D({tall})).find("longtable") == std::string::npos, "short tables are tabular");

    const auto code = D({Code("\ta\n\n.b ```` \\end{verbatim}\n\n", "c#"), Code("x", "no such\"")});
    Equal(Latex(code), "\\begin{flushleft}\\ttfamily\n~~~~~~~~a\\\\\n\\mbox{}\\\\\n.b \\textasciigrave{}\\/\\textasciigrave{}\\/\\textasciigrave{}\\/\\textasciigrave{} \\textbackslash{}end\\{verbatim\\}\n\\end{flushleft}\n\n\\begin{verbatim}\nx\n\\end{verbatim}\n", "LaTeX code");
    Equal(Text(Format::typst, code), "`````cs\n\ta\n\n.b ```` \\end{verbatim}\n`````\n\n```\nx\n```\n", "Typst code");
    Equal(Docbook(code), "<programlisting language=\"c#\">\ta\n\n.b ```` \\end{verbatim}</programlisting>\n<programlisting>x</programlisting>\n", "DocBook code");
    Equal(Man(code), ".PP\n.RS 4\n.nf\n        a\n\n\\&.b \\(ga\\(ga\\(ga\\(ga \\(rsend{verbatim}\n.fi\n.RE\n.PP\n.RS 4\n.nf\nx\n.fi\n.RE\n", "man code");
    // A line feed or character split between code runs is joined first.
    Check(Docbook(D({B(Kind::code_block, {R("a\r"), R("\nb\xc3"), R("\xa9", true)})})) == "<programlisting>a\nb\u00e9</programlisting>\n", "split code runs");
}
void OptionsAndTitles() {
    texw::Options options;
    options.title = "A & B";
    options.author = "\"C\"";
    const auto d = D({P("x")});
    Check(Text(Format::latex, d, options).find("\\title{A \\& B}\n\\author{\\textquotedbl{}C\\textquotedbl{}}\n\\date{}\n\\begin{document}\n\\maketitle\n\nx\n") != std::string::npos, "LaTeX title");
    Equal(Text(Format::typst, d, options), "#set document(title: \"A & B\", author: \"\\\"C\\\"\")\n\n#align(center)[#text(size: 1.6em, weight: \"bold\")[A & B]]\n\n#align(center)[#text(size: 1.1em)[\\\"C\\\"]]\n\nx\n", "Typst title");
    Equal(Text(Format::docbook, d, options), "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<article xmlns=\"http://docbook.org/ns/docbook\" version=\"5.0\">\n<info>\n<title>A &amp; B</title>\n"
        "<author><personname>&quot;C&quot;</personname></author>\n</info>\n<para>x</para>\n</article>\n", "DocBook title");
    const auto lifted = D({B(Kind::heading, {R("T"), R("i", false, true)}, 1), B(Kind::heading, {R("S")}, 2), P("x")});
    Equal(Text(Format::docbook, lifted), "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<article xmlns=\"http://docbook.org/ns/docbook\" version=\"5.0\">\n<info>\n<title>T<emphasis>i</emphasis></title>\n"
        "</info>\n<section>\n<title>S</title>\n<para>x</para>\n</section>\n</article>\n", "DocBook lifted title");
    options = {};
    options.name = "my \"tool\"";
    options.section = "3p";
    Equal(Text(Format::man, d, options), ".TH \"my \\(dqtool\\(dq\" \"3p\"\n.PP\nx\n", "man title line");
    const auto rejected = [&](auto change, texw::Error error) {
        texw::Options o;
        change(o);
        for (const auto format : formats) {
            const auto written = texw::Write(format, d, o);
            Check(written.error == error && written.text.empty(), "option accepted");
        }
    };
    rejected([](auto& o) { o.documentClass = "article}\\input{x"; }, texw::Error::invalid_document_class);
    rejected([](auto& o) { o.title = "a\nb"; }, texw::Error::invalid_title);
    rejected([](auto& o) { o.title = std::string(1025, 'x'); }, texw::Error::invalid_title);
    rejected([](auto& o) { o.author = "\xff"; }, texw::Error::invalid_author);
    rejected([](auto& o) { o.name = " "; }, texw::Error::invalid_name);
    for (const char* section : {"", "x", "1 2", "1\"", "123456789"}) rejected([&](auto& o) { o.section = section; }, texw::Error::invalid_section);
}
// The reviewed output of the tour, byte for byte.
void Whole() {
    const auto tour = Tour();
    Equal(Text(Format::latex, tour), Wrapped(R"EXPECTED(\section{Report on \textit{Things} \& More}

Plain \textbf{bold} and \textit{italic}, \textbf{bold \textit{both}}. See the \href{https://example.org/a?b=1\&c=\%20\#top}{\textbf{site}} (or \href{mailto:a@b.example}{mail}).

\subsection{Lists}

\begin{itemize}
\item One
\begin{enumerate}
\item first
\item second\\
line
\end{enumerate}
\item {[}Two]
\end{itemize}
\begin{enumerate}
\item 1. three
\end{enumerate}

\subsubsection{Data}

\begin{center}
\begin{tabular}{ll}
\hline
Name & Value \\
\hline
a\textbar{}b & \textbf{x} [y] \\
.TE &  \\
\hline
\end{tabular}
\end{center}

\begin{quote}
To be,\\
or not.

Second.
\end{quote}

\begin{center}\rule{0.5\linewidth}{0.5pt}\end{center}

\begin{verbatim}
int main() {
        return 0; // `x` \n
}

.dot 'q' <a&b>
\end{verbatim}
)EXPECTED", "\\IfFileExists{upquote.sty}{\\usepackage{upquote}}{}\n\\usepackage[hidelinks]{hyperref}\n"), "LaTeX tour");
    Equal(Text(Format::typst, tour), R"EXPECTED(= Report on _Things_ & More

Plain *bold* and _italic_, *bold _both_*. See the #link("https://example.org/a?b=1&c=%20#top")[*site*] (or #link("mailto:a@b.example")[mail]).

== Lists

- One
  + first
  + second \
    line
- \[Two\]
+ 1\. three

=== Data

#table(
  columns: 2,
  table.header([Name], [Value]),
  [a|b], [*x* \[y\]],
  [.TE], [],
)

#quote(block: true)[
To be, \
or not.

Second.
]

#line(length: 100%)

```cpp
int main() {
	return 0; // `x` \n
}

.dot 'q' <a&b>
```
)EXPECTED", "typst tour");
    Equal(Text(Format::docbook, tour), R"EXPECTED(<?xml version="1.0" encoding="UTF-8"?>
<article xmlns="http://docbook.org/ns/docbook" xmlns:xlink="http://www.w3.org/1999/xlink" version="5.0">
<info>
<title>Report on <emphasis>Things</emphasis> &amp; More</title>
</info>
<para>Plain <emphasis role="strong">bold</emphasis> and <emphasis>italic</emphasis>, <emphasis role="strong">bold <emphasis>both</emphasis></emphasis>. See the <link xlink:href="https://example.org/a?b=1&amp;c=%20#top"><emphasis role="strong">site</emphasis></link> (or <link xlink:href="mailto:a@b.example">mail</link>).</para>
<section>
<title>Lists</title>
<itemizedlist>
<listitem>
<para>One</para>
<orderedlist>
<listitem>
<para>first</para>
</listitem>
<listitem>
<literallayout>second
line</literallayout>
</listitem>
</orderedlist>
</listitem>
<listitem>
<para>[Two]</para>
</listitem>
</itemizedlist>
<orderedlist>
<listitem>
<para>1. three</para>
</listitem>
</orderedlist>
<section>
<title>Data</title>
<informaltable>
<tgroup cols="2">
<colspec/><colspec/>
<thead>
<row><entry>Name</entry><entry>Value</entry></row>
</thead>
<tbody>
<row><entry>a|b</entry><entry><emphasis role="strong">x</emphasis> [y]</entry></row>
<row><entry>.TE</entry><entry/></row>
</tbody>
</tgroup>
</informaltable>
<blockquote>
<literallayout>To be,
or not.</literallayout>
<para>Second.</para>
</blockquote>
<?thematic-break?>
<programlisting language="c++">int main() {
	return 0; // `x` \n
}

.dot 'q' &lt;a&amp;b&gt;</programlisting>
</section>
</section>
</article>
)EXPECTED", "docbook tour");
    Equal(Text(Format::man, tour), R"EXPECTED('\" t
.TH "document" "1"
.SH "Report on \fIThings\fP & More"
.PP
Plain
.B "bold"
and \fIitalic\fP, \fBbold \fP\f(BIboth\fP. See the \fBsite\fP \%(https://example.org/a?b=1&c=%20#top) (or mail \%(mailto:a@b.example)).
.SS "Lists"
.IP \(bu 4
One
.RS 4
.IP 1. 4
first
.IP 2. 4
second
.br
line
.RE
.IP \(bu 4
[Two]
.IP 1. 4
1. three
.SS "Data"
.PP
.TS
lB lB
l l.
\&Name	Value
_
\&a|b	\fBx\fP [y]
\&.TE	
.TE
.RS 4
.PP
To be,
.br
or not.
.PP
Second.
.RE
.PP
.ce 1
* * *
.PP
.RS 4
.nf
int main() {
        return 0; // \(gax\(ga \(rsn
}

\&.dot \(aqq\(aq <a&b>
.fi
.RE
)EXPECTED", "man tour");
}
void Bounds() {
    for (const auto format : formats) {
        for (const auto& d : {D({}), D({P(" \n")}), D({T({{}, {C("")}})}), D({Code("\n \n")})}) Check(texw::Write(format, d).error == texw::Error::empty_document, "empty document accepted");
        auto unknown = D({P("x")});
        unknown.blocks[0].kind = static_cast<Kind>(77);
        Check(texw::Write(format, unknown).error == texw::Error::invalid_model, "unknown block kind accepted");
        const auto tour = Tour();
        const auto whole = texw::Write(format, tour);
        texw::Limits limits;
        limits.maximumOutputBytes = whole.text.size();
        Check(texw::Write(format, tour, {}, limits).text == whole.text, "exact output limit");
        for (std::size_t n = 0; n < whole.text.size(); ++n) {
            limits.maximumOutputBytes = n;
            const auto cut = texw::Write(format, tour, {}, limits);
            Check(cut.error == texw::Error::output_limit && cut.text.empty(), "output limit ignored");
        }
        std::uint64_t items = tour.blocks.size();
        for (const auto& block : tour.blocks) {
            items += block.runs.size() + block.rows.size();
            for (const auto& row : block.rows) {
                items += row.size();
                for (const auto& cell : row) items += cell.size();
            }
        }
        limits = {};
        limits.maximumItems = items;
        Check(bool(texw::Write(format, tour, {}, limits)), "exact item limit");
        limits.maximumItems = items - 1;
        Check(texw::Write(format, tour, {}, limits).error == texw::Error::item_limit, "item limit ignored");
        limits = {};
        const std::size_t columns = format == Format::latex ? 256 : 1024; // TeX stops at 257
        Check(bool(texw::Write(format, D({T({doc::Row(columns, C("x"))})}))), "widest table");
        Check(texw::Write(format, D({T({doc::Row(columns + 1, C("x"))})})).error == texw::Error::table_limit, "column limit ignored");
        // A wide row must not multiply many narrow ones past the output budget.
        doc::Block sparse = T({doc::Row(columns, C("x"))});
        sparse.rows.resize(200000);
        limits.maximumOutputBytes = 1024 * 1024;
        Check(texw::Write(format, D({sparse}), {}, limits).error == texw::Error::output_limit, "sparse table");
    }
}
// Random documents over markup-heavy text: every write succeeds, is valid UTF-8 and, for
// DocBook, holds only the five entities and balanced tags.
// `clean` leaves out what changes the text on purpose, so that the oracle can compare it.
doc::Document RandomDocument(std::mt19937& random, bool clean) {
    const auto pick = [&](std::size_t n) { return static_cast<std::size_t>(random() % n); };
    static constexpr std::string_view pieces[] = {"a", "word", " ", "\n", "\t", "\\", "{", "}", "[", "]", "*", "_", "`", "```", "#", "$", "%", "&", "<", ">", "\"", "'", ".", "..", "-", "--", "1.", "=", "+", "/",
        "//", "T{", "T}", "~", "^", "@", "\u00e9", "\u2013", "\u2019", "\\end{verbatim}", "]]>", "(", ";", "\u03b1", "\u0391", "\u2264", "\U0001F600", "\xff", "\xe2\x82", std::string_view("\0", 1), "\u00a0", "\u200b"};
    static constexpr const char* targets[] = {"", "", "", "https://e.x/a%b", "mailto:x@y", "file:///x"};
    const auto runs = [&] {
        std::vector<doc::Run> result(pick(5));
        for (auto& run : result) {
            for (auto n = pick(6); n; --n) run.text += pieces[pick(std::size(pieces) - (clean ? 9 : 0))];
            run.bold = pick(3) == 0;
            run.italic = pick(3) == 0;
            run.link = targets[pick(std::size(targets))];
            if (clean && run.text.find_first_not_of(" \n\t") == std::string::npos) run.link.clear();
        }
        return result;
    };
    doc::Document d;
    d.blocks.resize(1 + pick(8));
    for (auto& block : d.blocks) {
        block = B(static_cast<Kind>(pick(7)), runs(), static_cast<unsigned>(pick(256)) >> pick(8), pick(2) == 0);
        if (block.kind == Kind::thematic_break) block.runs.clear();
        block.language = pick(2) ? "c" : "a b";
        if (block.kind == Kind::table) block.runs.clear();
        else continue;
        block.rows.resize(pick(4));
        for (auto& row : block.rows) {
            row.resize(pick(4));
            for (auto& cell : row) cell = runs();
        }
    }
    d.blocks.push_back(P("end"));
    return d;
}
void Random() {
    std::mt19937 random(20260727);
    for (int round = 0; round < 4000; ++round) {
        const auto d = RandomDocument(random, false);
        for (const auto format : formats) {
            const auto written = texw::Write(format, d);
            Check(bool(written) && written.text == texw::Write(format, d).text, "random document");
            Check(written.text.find('\0') == std::string::npos && written.text.find('\xff') == std::string::npos && written.text.back() == '\n', "random output bytes");
            if (format != Format::docbook) continue;
            std::vector<std::string> open;
            for (std::size_t at = 0; at < written.text.size(); ++at) {
                if (written.text[at] == '&') {
                    bool known = false;
                    for (const std::string_view entity : {"&amp;", "&lt;", "&gt;", "&quot;"}) known = known || written.text.compare(at, entity.size(), entity) == 0;
                    Check(known, "bare ampersand");
                }
                if (written.text[at] != '<') continue;
                const auto end = written.text.find('>', at);
                Check(end != std::string::npos, "open tag");
                const auto tag = written.text.substr(at + 1, end - at - 1);
                if (tag[0] == '?' || tag.back() == '/') continue;
                if (tag[0] != '/') open.push_back(tag.substr(0, tag.find(' ')));
                else {
                    Check(!open.empty() && "/" + open.back() == tag, "tags nest");
                    open.pop_back();
                }
            }
            Check(open.empty(), "tags close");
        }
    }
}
void Registry() {
    registry::Registry target;
    arken_fmt_texw_register(target);
    Check(target.formats().size() == 4 && target.encoders().size() == 4 && target.decoders().empty() && target.samples().empty(), "registered steps");
    for (const auto& [file, id, type] : {std::array<const char*, 3>{"a.TEX", "latex", "application/x-latex"}, {"a.latex", "latex", "application/x-latex"}, {"a.typ", "typst", "text/x-typst"},
             {"a.dbk", "docbook", "application/docbook+xml"}, {"a.docbook", "docbook", "application/docbook+xml"}, {"a.man", "man", "text/troff"}, {"tool.1", "man", "text/troff"}}) {
        const auto* info = target.format(id);
        Check(info && target.formatForFileName(file) == info && info->mediaType == type && info->family == "markup", "format lookup");
    }
    // No reader is registered here, so the route is proven with the RTF reader of the document capsule.
    registry::FormatInfo info;
    info.id = info.name = "rtf";
    info.family = "document";
    info.extensions = {"rtf"};
    info.mediaType = "application/rtf";
    target.addFormat(info);
    registry::Decoder decoder;
    decoder.format = "rtf";
    decoder.model = "document";
    decoder.run = [](registry::Bytes source, const registry::Options&, const registry::Limits&) {
        auto read = doc::ExtractRtf(source);
        if (!read) return registry::DecodeFailure(std::string(doc::ErrorCode(read.error)), std::string(doc::ErrorMessage(read.error)));
        registry::Decoded result;
        result.model = registry::MakeModel(registry::kind::document, std::move(read.document));
        return result;
    };
    target.addDecoder(decoder);
    const std::string source = "{\\rtf1\\ansi Hello {\\b bold} \\{x\\}\\par}";
    const auto bytes = std::as_bytes(std::span(source));
    const auto convert = [&](const char* id, const registry::Options& options = {}, const registry::Limits& limits = {}) { return target.convert("rtf", id, bytes, options, limits); };
    const auto text = [](const registry::Registry::Conversion& c) { return std::string(reinterpret_cast<const char*>(c.bytes.data()), c.bytes.size()); };
    for (const auto* id : {"latex", "typst", "docbook", "man"}) {
        const auto done = convert(id);
        Check(bool(done) && done.route == "decode:document:encode" && done.lossy && done.report.empty(), "registry route");
        registry::Options options;
        options.set("quality", "1");
        Check(convert(id, options).failure->code == "invalid_options", "unknown option accepted");
        options = {};
        options.set("table_header", "yes");
        Check(convert(id, options).failure->code == "invalid_options", "malformed option accepted");
        registry::Limits limits;
        limits.maximumOutputBytes = 10;
        Check(convert(id, {}, limits).failure->code == "output_limit", "output limit ignored");
        limits = {};
        limits.maximumItems = 1;
        Check(convert(id, {}, limits).failure->code == "item_limit", "item limit ignored");
        for (std::size_t cut = 1; cut < source.size(); ++cut) {
            const auto partial = target.convert("rtf", id, bytes.first(cut));
            Check(bool(partial) || !partial.failure->code.empty(), "truncated source");
        }
    }
    registry::Options options;
    options.set("fragment", "true");
    options.set("title", "T");
    const auto fragment = convert("latex", options);
    Equal(text(fragment), "Hello \\textbf{bold} \\{x\\}\n", "registry fragment");
    Check(fragment.report == registry::Report{{"title_omitted", "true"}}, "omitted title is reported");
    options = {};
    options.set("name", "hello");
    options.set("section", "8");
    Equal(text(convert("man", options)), ".TH \"hello\" \"8\"\n.PP\nHello\n.B \"bold\"\n{x}\n", "registry man");
    options = {};
    options.set("document_class", "letter");
    Check(convert("latex", options).failure->code == "invalid_options", "document class accepted");
    Check(target.encoders()[0].run(registry::Model{"image", nullptr}, {}, {}).failure->code == "invalid_model", "wrong model accepted");
}

// ---- Oracle input (tests/oracle.py): writes every output next to the model's own text. ----
void Save(const std::string& path, std::string_view text) {
    std::ofstream file(path, std::ios::binary);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!file) throw std::runtime_error("cannot write " + path);
}
void Emit(const std::string& base, const doc::Document& document) {
    std::string reference;
    for (const auto& block : document.blocks) {
        for (const auto& run : block.runs) reference += run.text;
        for (const auto& row : block.rows)
            for (const auto& cell : row) {
                for (const auto& run : cell) reference += run.text;
                reference += '\n';
            }
        reference += '\n';
    }
    Save(base + ".ref", reference);
    for (std::size_t i = 0; i < 4; ++i) {
        const auto written = texw::Write(formats[i], document);
        if (written) Save(base + "." + suffixes[i], written.text);
        else std::printf("%s %s: %s\n", base.c_str(), suffixes[i], std::string(texw::ErrorCode(written.error)).c_str());
        if (i == 0 && written) std::printf("%s unicode_engine_characters %llu\n", base.c_str(), static_cast<unsigned long long>(written.counts.unicodeEngineCharacters));
    }
}
int Corpus(int count, char** paths, const std::string& directory) {
    int converted = 0;
    for (int i = 0; i < count; ++i) {
        const std::string path = paths[i], extension = path.substr(path.rfind('.') + 1);
        std::ifstream file(path, std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(file), {}};
        const auto bytes = std::as_bytes(std::span(text));
        doc::Document document;
        bool ok = false;
        if (extension == "docx" || extension == "rtf") {
            auto read = extension == "docx" ? doc::ExtractDocx(bytes) : doc::ExtractRtf(bytes);
            ok = bool(read);
            document = std::move(read.document);
        } else {
            const auto format = extension == "pptx" ? doc::TextDocumentFormat::pptx : extension == "odt" ? doc::TextDocumentFormat::odt
                : extension == "odp" ? doc::TextDocumentFormat::odp : doc::TextDocumentFormat::epub;
            auto read = doc::ExtractTextDocument(format, bytes);
            ok = bool(read);
            document = std::move(read.document);
        }
        if (!ok) {
            std::printf("%s: not readable\n", path.c_str());
            continue;
        }
        ++converted;
        Emit(directory + "/c" + std::to_string(i), document);
    }
    std::printf("%d of %d files read\n", converted, count);
    return 0;
}
int Fixtures(const std::string& directory) {
    Emit(directory + "/tour", Tour());
    auto specials = D({P(special), B(Kind::heading, {R(special)}, 1), B(Kind::list_item, {R(special)}), T({{C(special), C("*x")}, {C("_"), C("=")}, {C("T{"), C("T}")}}),
        B(Kind::block_quote, {R(special, true), R("\n"), R(special, false, true)}), Code(special), Code(std::string("a  b\n\n\\end{verbatim} ") + special)});
    for (int c = 0x21; c < 0x7F; ++c) {
        const std::string s(1, static_cast<char>(c));
        for (const auto& text : {s, s + " x", s + s + s, "1" + s + " x", "\n" + s, "a" + s + "b"}) {
            specials.blocks.push_back(P(text));
            specials.blocks.push_back(B(Kind::paragraph, {R("w", true), R(text), R("i", false, true), R(text, true, true), R(" z\n" + s)}));
            specials.blocks.push_back(B(Kind::list_item, {R(text)}));
        }
    }
    Emit(directory + "/special", specials);
    doc::Document all;
    for (const auto& symbol : symbols) all.blocks.push_back(P("<" + Utf8(symbol.character) + ">"));
    Emit(directory + "/symbols", all);
    std::string code;
    for (const auto& symbol : symbols) code += Utf8(symbol.character) + (symbol.character % 8 ? "" : "\n");
    Emit(directory + "/code", D({Code(code)}));
    doc::Document lists;
    for (unsigned level = 0; level < 9; ++level)
        for (const bool ordered : {false, true, false}) lists.blocks.push_back(B(Kind::list_item, {R("item " + std::to_string(level) + (ordered ? "o" : "u"))}, level, ordered));
    doc::Block wide = T({}), tall = T({});
    for (int r = 0; r < 3; ++r) {
        doc::Row row;
        for (int c = 0; c < 30; ++c) row.push_back(C("w" + std::to_string(r * 100 + c)));
        wide.rows.push_back(row);
    }
    for (int r = 0; r < 120; ++r) tall.rows.push_back({C("row" + std::to_string(r)), C("a longer cell with several words number " + std::to_string(r)), C("x\ny" + std::to_string(r))});
    lists.blocks.push_back(wide);
    lists.blocks.push_back(tall);
    for (unsigned level = 1; level <= 6; ++level) lists.blocks.push_back(B(Kind::heading, {R("Heading " + std::to_string(level))}, level));
    lists.blocks.push_back(B(Kind::list_item, {R("after a heading")}));
    std::string lengthy;
    while (lengthy.size() < 300000) lengthy += "word" + std::to_string(lengthy.size()) + (lengthy.size() < 250000 ? " " : "x");
    lists.blocks.push_back(P(lengthy.substr(0, 250000)));
    Emit(directory + "/structure", lists);
    std::mt19937 random(8);
    for (int i = 0; i < 1000; ++i) Emit(directory + "/random" + std::to_string(i), RandomDocument(random, true));
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(texw::revision).c_str());
            return 0;
        }
    try {
        if (argc == 3 && !std::strcmp(argv[1], "--fixtures")) return Fixtures(argv[2]);
        if (argc > 3 && !std::strcmp(argv[1], "--corpus")) return Corpus(argc - 3, argv + 3, argv[2]);
        Escaping();
        Inlines();
        Structure();
        OptionsAndTitles();
        Whole();
        Bounds();
        Random();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Typesetting writer checks passed: %u\n", checks);
    return 0;
}
