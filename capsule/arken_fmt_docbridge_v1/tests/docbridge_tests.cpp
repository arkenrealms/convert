#include "arken_fmt_docbridge_v1/docbridge.hpp"
#include <chrono>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace bridge = arken::fmt::docbridge;
namespace doc = arken::document::v1;
namespace registry = arken::file_conversion::v1::registry;
using bridge::Error;
using doc::BlockKind;
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr bool sanitized = true; // Shorter sweeps: instrumented code is many times slower.
#else
constexpr bool sanitized = false;
#endif
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
std::span<const std::byte> Bytes(std::string_view s) { return std::as_bytes(std::span(s.data(), s.size())); }

// ---- Compact, exact text form of a document ----
// One line per block: P, H1-H6, U0-U8 / O0-O8 (items), Q, --, C(language), T; runs are
// {flags:text}(link) and plain runs are bare; LF is shown as "\n"; cells are separated by " | ".
std::string Show(std::string_view text) {
    std::string out;
    for (const char c : text) { if (c == '\n') out += "\\n"; else out.push_back(c); }
    return out;
}
std::string Show(const std::vector<doc::Run>& runs) {
    std::string out;
    for (const auto& run : runs) {
        const std::string flags = std::string(run.bold ? "b" : "") + (run.italic ? "i" : "");
        if (flags.empty() && run.link.empty()) out += Show(run.text);
        else out += "{" + flags + ":" + Show(run.text) + "}" + (run.link.empty() ? "" : "(" + run.link + ")");
    }
    return out;
}
std::string Show(const doc::Document& document) {
    std::string out;
    for (const auto& block : document.blocks) {
        if (!out.empty()) out += "\n";
        switch (block.kind) {
            case BlockKind::paragraph: out += "P " + Show(block.runs); break;
            case BlockKind::heading: out += "H" + std::to_string(block.level) + " " + Show(block.runs); break;
            case BlockKind::list_item: out += (block.ordered ? "O" : "U") + std::to_string(block.level) + " " + Show(block.runs); break;
            case BlockKind::block_quote: out += "Q " + Show(block.runs); break;
            case BlockKind::thematic_break: out += "--"; break;
            case BlockKind::code_block: out += "C(" + block.language + ") " + Show(block.runs); break;
            case BlockKind::table:
                out += "T";
                for (const auto& row : block.rows) {
                    out += " [";
                    for (std::size_t i = 0; i < row.size(); ++i) out += (i ? " | " : "") + Show(row[i]);
                    out += "]";
                }
                break;
        }
    }
    return out;
}
void Same(const std::string& actual, const std::string& expected, const std::string& what) {
    Check(actual == expected, what + "\n--- expected\n" + expected + "\n--- actual\n" + actual);
}
bridge::ReadResult Html(std::string_view source, const bridge::HtmlOptions& options = {}) {
    auto read = bridge::ReadHtml(Bytes(source), options);
    Check(bool(read), "HTML rejected (" + std::string(bridge::ErrorCode(read.error)) + "): " + std::string(source.substr(0, 200)));
    return read;
}
bridge::ReadResult Markdown(std::string_view source) {
    auto read = bridge::ReadMarkdown(Bytes(source));
    Check(bool(read), "Markdown rejected (" + std::string(bridge::ErrorCode(read.error)) + "): " + std::string(source.substr(0, 200)));
    return read;
}
void ReadsHtml(std::string_view source, const std::string& expected) { Same(Show(Html(source).document), expected, std::string(source)); }
void ReadsMarkdown(std::string_view source, const std::string& expected) { Same(Show(Markdown(source).document), expected, std::string(source)); }
void ReadsText(std::string_view source, const std::string& expected, const bridge::TextOptions& options = {}) {
    const auto read = bridge::ReadText(Bytes(source), options);
    Check(bool(read), "text rejected: " + std::string(source));
    Same(Show(read.document), expected, std::string(source));
}

// ---- HTML -> document ----
void HtmlModels() {
    ReadsHtml("<h1>A</h1><h2>B <b>c</b></h2><h6>F</h6>", "H1 A\nH2 B {b:c}\nH6 F");
    ReadsHtml("<h1>Two<br>lines</h1>", "H1 Two lines");
    ReadsHtml("<p>  one\n two <b> three</b>  four </p>five<div>six</div>", "P one two {b:three} four\nP five\nP six");
    ReadsHtml("<p>a <b>b <i>c</i></b><em>d</em><strong>e</strong></p>", "P a {b:b }{bi:c}{i:d}{b:e}");
    ReadsHtml("<p>a<br>b <br/> c<br></p>", "P a\\nb\\nc");
    ReadsHtml("<p>&lt;tag&gt; &amp; &eacute; &#8364; &#x80; &nbsp;x</p>", "P <tag> & \xC3\xA9 \xE2\x82\xAC \xE2\x82\xAC \xC2\xA0x");
    ReadsHtml("<p>&nbsp;</p><p>x</p><p> </p>", "P x");
    ReadsHtml("<a href='https://e.org/x?a=1&amp;b=2'>L <b>m</b></a> <a href='mailto:a@b.c'>M</a><a href='/rel'>r</a><a href='javascript:x()'>j</a><a name=x>n</a>",
        "P {:L }(https://e.org/x?a=1&b=2){b:m}(https://e.org/x?a=1&b=2) {:M}(mailto:a@b.c)rjn");
    ReadsHtml("<a href='https://e.org'><h2>Card</h2><p>text</p></a>", "H2 {:Card}(https://e.org)\nP {:text}(https://e.org)");
    // Lists.
    ReadsHtml("<ul><li>a<li>b<ol><li>c<ul><li>d</ul></ol><li>e</ul>", "U0 a\nU0 b\nO1 c\nU2 d\nU0 e");
    ReadsHtml("<ul><li>a</li><ul><li>b</li></ul></ul>", "U0 a\nU1 b");
    ReadsHtml("<ol><li><p>one</p><p>two</p><pre>x\n  y\n</pre></li><li>three<br>four</li></ol>", "O0 one\\ntwo\\nx\\n  y\nO0 three\\nfour");
    ReadsHtml("<ul><li>a<ul><li>b</li></ul>tail</li><li>c</li></ul>", "U0 a\nU1 b\nP tail\nU0 c");
    ReadsHtml("<p>intro<ul><li>x</ul>outro", "P intro\nU0 x\nP outro");
    ReadsHtml("<ul><li><h3>Head</h3>body</li><li><blockquote>q</blockquote></li></ul>", "U0 Head\\nbody\nU0 q");
    ReadsHtml("<ul><li>a<table><tr><td>1<td>2</table>z</ul>", "U0 a\nT [1 | 2]\nP z");
    ReadsHtml("<ul><li><input type=checkbox checked> done<li><input type=checkbox disabled> open</ul>", "U0 [x] done\nU0 [ ] open");
    ReadsHtml("<dl><dt>Term<dd>Def<dd><p>More</dl>", "P {b:Term}\nP Def\nP More");
    std::string nested, close;
    for (int i = 0; i < 11; ++i) { nested += "<ul><li>x"; close += "</ul>"; }
    auto deep = Html(nested + close);
    Check(deep.document.blocks.size() == 11 && deep.document.blocks[10].level == 8 && deep.report.listLevelsClamped == 2, "deep list levels");
    // Quotes, code, rules.
    ReadsHtml("<blockquote><p>a</p><p>b</p><h2>h</h2><blockquote>c</blockquote>d</blockquote><p>e", "Q a\nQ b\nH2 h\nQ c\nQ d\nP e");
    ReadsHtml("<blockquote><ul><li>i</ul>t</blockquote>", "U0 i\nQ t");
    ReadsHtml("<pre>\n a\n\n  b &lt;\n</pre>", "C()  a\\n\\n  b <");
    ReadsHtml("<pre><code class='hljs language-c++'>int <span>x</span>;<br>y</code></pre>", "C(c++) int x;\\ny");
    ReadsHtml("<pre class=lang-py>p</pre><pre>  </pre>", "C(py) p");
    ReadsHtml("<pre lang=js><code>x</code></pre><pre lang=en>y</pre>", "C(js) x\nC() y");
    ReadsMarkdown("```rust,ignore\nx\n```\n~~~{.python}\ny\n~~~", "C(rust) x\nC(python) y");
    ReadsHtml("a<hr>b<hr/>", "P a\n--\nP b\n--");
    ReadsHtml("<p>say <q>hi</q> H<sub>2</sub>O <code>f(x)</code></p>", "P say \xE2\x80\x9Chi\xE2\x80\x9D H2O f(x)");
    // Tables.
    ReadsHtml("<table><caption>Cap</caption><thead><tr><th>A<th>B</thead><tbody><tr><td><b>1</b><td>2 <br>3</table>", "P Cap\nT [A | B] [{b:1} | 2\\n3]");
    ReadsHtml("<table><tfoot><tr><td>f<td>g</tfoot><tr><td>a<td>b</table>", "T [a | b] [f | g]");
    ReadsHtml("<table><tr><td colspan=2>a<td>b<tr><td rowspan=2>c<td>d<td>e<tr><td>f<td>g</table>", "T [a |  | b] [c | d | e] [ | f | g]");
    ReadsHtml("<table><tr><td>a<td>b<td>c<tr><td>d</table>", "T [a | b | c] [d |  | ]");
    ReadsHtml("<table><tr><td rowspan=3>a<td>b</tr></table><p>x", "T [a | b]\nP x");
    ReadsHtml("<table><tr><td><p>a</p><p>b</p><ul><li>c<li>d</ul><td>e</table>", "T [a\\nb\\nc\\nd | e]");
    ReadsHtml("<table><tr><td><h1>Page</h1><td><p>Side</table>", "H1 Page\nP Side");
    ReadsHtml("<table><tr><td>out<table><tr><td>1<td>2</table></table>", "P out\nT [1 | 2]");
    ReadsHtml("<table><tr><td>only</table>", "P only");
    ReadsHtml("<table role=presentation><tr><td>a<td>b</table>", "P a\nP b");
    ReadsHtml("<table><tr><td> <td></table>x", "P x");
    // Exclusions are counted.
    auto r = Html("<title>T</title><style>s</style><script>if(a<b)</script><noscript>n</noscript><!-- c --><p hidden>h</p><p style='display : none'>h</p>"
                  "<p aria-hidden=TRUE>h</p><iframe>f</iframe><svg><title>q</title></svg><img src=a><img alt='  An  image ' src=b><input type=text>"
                  "<s>old</s><ol start=5><li>five</ol><p>&bogus;\x01</p>");
    Same(Show(r.document), "P An imageold\nO0 five\nP &bogus;\xEF\xBF\xBD", "exclusions");
    const auto& c = r.report;
    Check(c.titlesDropped == 1 && c.scriptsDropped == 3 && c.commentsSkipped == 1 && c.hiddenDropped == 3 && c.embeddedDropped == 2 && c.imagesDropped == 1
        && c.imagesAsText == 1 && c.formControlsDropped == 1 && c.formattingDropped == 1 && c.listStartsDropped == 1 && c.unknownEntities == 1
        && c.controlsReplaced == 1 && c.blocks == 3, "exclusion counts");
    Check(Html("<a href='x'>a</a><a href='https://e.org'>b</a><table><tr><td>a<h1>x</h1></table><blockquote><blockquote>q</blockquote></blockquote>").report.linksAsText == 1, "link count");
    bridge::HtmlOptions drop;
    drop.dropNavigation = true;
    r = Html("<header>H</header><nav>N</nav><main>M</main><footer>F</footer>", drop);
    Check(Show(r.document) == "P M" && r.report.navigationDropped == 3, "navigation option");
    Check(Html("<nav>N</nav>").document.blocks.size() == 1, "navigation is kept by default");
    const std::string longLink(8193, 'a');
    Check(Html("<a href='https://" + longLink + "'>x</a>").report.linksAsText == 1, "long link kept");
}
void Charsets() {
    ReadsHtml("\xEF\xBB\xBF<p>\xC3\xA9", "P \xC3\xA9");
    auto r = Html("<meta charset=\"ISO-8859-1\"><p>caf\xE9 \x93q\x94 the charset word");
    Same(Show(r.document), "P caf\xC3\xA9 \xE2\x80\x9Cq\xE2\x80\x9D the charset word", "windows-1252 page");
    Check(r.report.charset == "windows-1252", "charset report");
    ReadsHtml("<?xml version='1.0' encoding='iso-8859-1'?><p>\xE9", "P \xC3\xA9");
    ReadsHtml("<META http-equiv=Content-Type content='text/html; charset=windows-1252'><p>\x80", "P \xE2\x82\xAC");
    ReadsHtml("<!-- <meta charset=latin1> --><p>\xC3\xA9", "P \xC3\xA9");
    ReadsHtml(std::string_view("\xFF\xFE<\0p\0>\0\xE9\0\x3D\xD8\x00\xDE", 14), "P \xC3\xA9\xF0\x9F\x98\x80");
    ReadsHtml(std::string_view("\xFE\xFF\0<\0p\0>\0\xE9", 10), "P \xC3\xA9");
    bridge::HtmlOptions forced;
    forced.charset = bridge::Charset::windows1252;
    Same(Show(Html("<meta charset=utf-8><p>\xE9", forced).document), "P \xC3\xA9", "forced charset");
    forced.charset = bridge::Charset::utf8;
    Same(Show(Html("<meta charset=latin1><p>\xC3\xA9", forced).document), "P \xC3\xA9", "forced UTF-8");
    Check(bridge::ReadHtml(Bytes("<meta charset=shift_jis><p>x")).error == Error::unsupported_charset, "shift_jis accepted");
    Check(bridge::ReadHtml(Bytes("<p>\xE9")).error == Error::invalid_utf8, "undeclared Latin-1 accepted");
    Check(bridge::ReadHtml(Bytes(std::string_view("\xFF\xFE\x00\xDC", 4))).error == Error::invalid_utf8, "lone surrogate accepted");
    Check(bridge::ReadHtml(Bytes(std::string_view("\xFF\xFE\x41", 3))).error == Error::invalid_utf8, "odd UTF-16 accepted");
}

// ---- Markdown -> document ----
void MarkdownModels() {
    ReadsMarkdown("# A\n\nb **c** *d* ***e***\nf  \ng\n", "H1 A\nP b {b:c} {i:d} {bi:e} f\\ng");
    ReadsMarkdown("- a\n  1. b\n     - c\n- d\n\n---\n\n> q\n> r\n\n```c++ x\ni\n  j\n```\n", "U0 a\nO1 b\nU2 c\nU0 d\n--\nQ q r\nC(c++) i\\n  j");
    ReadsMarkdown("| a | b |\n|---|---|\n| **1** | `x\\|y` |\n", "T [a | b] [{b:1} | x|y]");
    ReadsMarkdown("[a](https://e.org/x) <https://e.org> ![alt](p.png) [r](rel.md) ~~s~~", "P {:a}(https://e.org/x) {:https://e.org}(https://e.org) alt r s");
    ReadsMarkdown("&lt;b&gt; \\<b> `<b>`", "P <b> <b> <b>");
    // Bare addresses (GFM).
    ReadsMarkdown("See https://e.org/a_b_(c). (www.e.org) xhttps://no `https://no` www. http://",
        "P See {:https://e.org/a_b_(c)}(https://e.org/a_b_(c)). ({:www.e.org}(http://www.e.org)) xhttps://no https://no www. http://");
    ReadsMarkdown("Mail a.b+c@d-e.org. x@y @z.org a@b..c v@1.2 `q@r.org`", "P Mail {:a.b+c@d-e.org}(mailto:a.b+c@d-e.org). x@y @z.org a@b..c v@1.2 q@r.org");
    // Reference links.
    ReadsMarkdown("[a][X], [x][], [x], [b *c*][x] [u][none] [none]\n\n[x]: <https://e.org/?a&b> 'T'\n[X]: https://second.org\n",
        "P {:a}(https://e.org/?a&b), {:x}(https://e.org/?a&b), {:x}(https://e.org/?a&b), {:b }(https://e.org/?a&b){i:c}(https://e.org/?a&b) [u][none] [none]");
    ReadsMarkdown("[![Build][b]][l] ![i][b]\n\n[b]: b.svg\n[l]:\n  https://l.io\n  \"title\"\n", "P {:Build}(https://l.io) i");
    ReadsMarkdown("`[x]` [x](https://i.org) \\[x] [ [x] ](https://o.org)\n\n    [x][x]\n\n```\n[x]\n[x]: https://f.org\n```\n\n[x]: https://e.org\n",
        "P [x] {:x}(https://i.org) [x] [ {:x}(https://e.org) ]({:https://o.org}(https://o.org))\nC() [x][x]\nC() [x]\\n[x]: https://f.org");
    ReadsMarkdown("[^1] and [x]: not a definition\n\n[^1]: note\n", "P [^1] and [x]: not a definition\nP [^1]: note");
    // A definition cannot interrupt a paragraph; after any other block it needs no blank line.
    ReadsMarkdown("See\n[note]: important\n\nZ [note]\n", "P See [note]: important\nP Z [note]");
    ReadsMarkdown("# T\n[a]: http://a\nT2\n--\n[b]: http://b\n***\n[c]: http://c\n\n[a] [b] [c]\n", "H1 T\nH2 T2\n--\nP {:a}(http://a) {:b}(http://b) {:c}(http://c)");
    // A task box is not a reference, and an inner bracket does not end an outer image.
    ReadsMarkdown("- [x] done\n- a [x]\n\n[x]: https://e.org\n", "U0 [x] done\nU0 a {:x}(https://e.org)");
    ReadsMarkdown("![a [b [c](https://i.org) d] e][x]\n\n[x]: https://e.org\n", "P a [b c d] e");
    auto r = Markdown("x [a]\n\n[a]: https://a.org\n[b]: https://b.org\n");
    Check(r.report.linkDefinitions == 2 && r.report.linkDefinitionsUnused == 1 && r.report.links == 1, "definition counts");
    // Raw HTML.
    ReadsMarkdown("<p align=\"center\">\n  <img src=\"x\" alt=\"Logo\">\n</p>\n---\n\n<h1>T</h1>\n\ntext", "P Logo\nP ---\nH1 T\nP text");
    ReadsMarkdown("a<br>**b:**<br/>c <b>d</b> <!-- no --> `<br>` a < b <notatag", "P a\\n{b:b:}\\nc {b:d} <br> a < b <notatag");
    ReadsMarkdown("<!-- one\n\ntwo -->\nx\n\n<details>\n<summary>S</summary>\n\n- *i*\n\n</details>", "P x\nP S\nU0 {i:i}");
    ReadsMarkdown("    <b>code</b>\n\n~~~html\n<div>\n\n</div>\n~~~\n", "C() <b>code</b>\nC(html) <div>\\n\\n</div>");
    ReadsMarkdown("<table>\n<tr><td>a</td><td>\n\n**b**\n\n</td></tr>\n</table>\n\nend", "T [a | {b:b}]\nP end");
    ReadsMarkdown("<pre>\na\n\n*b*\n</pre>\nx", "C() a\\n\\n*b*\nP x");
    ReadsMarkdown("<div><title>\n\nstays\n\n<script>x\n\ny</script> z <style>", "P <title>\nP stays\nP z <style>");
    ReadsMarkdown("<div><!-- a\n\nb --> c\n\nd", "P c\nP d");
    ReadsMarkdown("[a <i>b</i>](https://e.org \"<b>\") ![<i>x</i>](https://e.org/i.png)", "P {:a }(https://e.org){i:b}(https://e.org) x");
    Check(Markdown("a<br>b").report.rawHtml == 1, "raw HTML count");
    // Front matter.
    r = Markdown("---\ntitle: X\ntags:\n  - a\n---\n# H\n");
    Check(Show(r.document) == "H1 H" && r.report.frontMatterBytes == 29, "front matter");
    ReadsMarkdown("+++\nt = 1\n+++\nx", "P x");
    ReadsMarkdown("---\n\ntext\n\n---\n", "--\nP text\n--");
    ReadsMarkdown("- [ ] a\n- [x] b", "U0 [ ] a\nU0 [x] b");
    // The marker words cannot be forged.
    ReadsMarkdown("zqk0q0e zqk7q1e a<br>b zqk8q0e", "P zqk0q0e zqk7q1e a\\nb zqk8q0e");
    ReadsMarkdown("&#122;qk0q0e x<br>y", "P x\\ny"); // A decoded reference can only repeat markup of the same file.
}

// ---- Text -> document ----
void TextModels() {
    ReadsText("a\nb\n\n\nc\r\n\r\nd\re\n", "P a\\nb\nP c\nP d\\ne");
    ReadsText("one\n\ftwo\f\fthree", "P one\n--\nP two\n--\n--\nP three");
    ReadsText("  code\tx  \n \t \n# *x* <b>", "P   code\tx\nP # *x* <b>");
    ReadsText("\xEF\xBB\xBFx", "P x");
    ReadsText(std::string_view("\xFF\xFEx\0\n\0y\0", 8), "P x\\ny");
    bridge::TextOptions options;
    options.joinLines = true;
    ReadsText("a \n  b\n\nc", "P a b\nP c", options);
    options = {};
    options.charset = bridge::Charset::windows1252;
    ReadsText("\xE9\x80", "P \xC3\xA9\xE2\x82\xAC", options);
    const auto escape = bridge::ReadText(Bytes("a\x1B[0m\x7F"));
    Check(escape && escape.report.controlsReplaced == 2 && Show(escape.document) == "P a\xEF\xBF\xBD[0m\xEF\xBF\xBD", "control characters");
    Check(bridge::ReadText(Bytes("a\n\xC3")).error == Error::invalid_utf8, "invalid UTF-8 text accepted");
    Check(bridge::ReadText(Bytes(std::string_view("a\0b", 3))).error == Error::binary_content, "NUL accepted");
    for (const std::string_view empty : {"", " \n\t\n", "\f\f", "\xC2\xA0"})
        Check(bridge::ReadText(Bytes(empty)).error == Error::empty_document, "empty text accepted");
}

// ---- Document -> HTML ----
doc::Block Make(BlockKind kind, std::vector<doc::Run> runs, int level = 0, bool ordered = false) {
    doc::Block block;
    block.kind = kind;
    block.runs = std::move(runs);
    block.level = static_cast<std::uint8_t>(level);
    block.ordered = ordered;
    return block;
}
const std::string pageStart = "<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n<title>";
const std::string bodyStart = "</title>\n</head>\n<body>\n", pageEnd = "</body>\n</html>\n";
void Writer() {
    doc::Document document;
    auto& b = document.blocks;
    b.push_back(Make(BlockKind::heading, {{"A <&> \"q\"", "", false, false}}, 1));
    b.push_back(Make(BlockKind::paragraph, {{"x\n", "", false, false}, {"b", "", true, true}, {"L", "https://e.org/a b?x=1&y=\"'<%41%", false, false},
        {"M", "https://e.org/a b?x=1&y=\"'<%41%", true, false}, {"J", "javascript:alert(1)", false, false}, {"D", "data:text/html,x", false, true}}));
    b.push_back(Make(BlockKind::list_item, {{"a", "", false, false}}, 0));
    b.push_back(Make(BlockKind::list_item, {{"b", "", false, false}}, 3, true));
    b.push_back(Make(BlockKind::list_item, {{"c", "", false, false}}, 1, true));
    b.push_back(Make(BlockKind::list_item, {{"d", "", false, false}}, 1, false));
    b.push_back(Make(BlockKind::list_item, {{"e", "", false, false}}, 0));
    b.push_back(Make(BlockKind::list_item, {{"f", "", false, false}}, 0, true));
    b.push_back(Make(BlockKind::block_quote, {{"q", "", false, false}}));
    b.push_back(Make(BlockKind::block_quote, {{"r", "", false, false}}));
    b.push_back(Make(BlockKind::thematic_break, {}));
    b.push_back(Make(BlockKind::code_block, {{"\n<x>\n  y", "", true, false}}));
    b.back().language = "c++";
    b.push_back(Make(BlockKind::code_block, {{"z", "", false, false}}));
    b.back().language = "\"><script>";
    doc::Block table;
    table.kind = BlockKind::table;
    table.rows = {{{{"h", "", false, false}}, {}}, {}, {{{"1", "", false, false}}, {{"2\r\n3", "", false, false}}}};
    b.push_back(table);
    b.push_back(Make(BlockKind::paragraph, {{" \n", "", false, false}}));
    b.push_back(Make(BlockKind::heading, {{"\x02", "", false, false}}, 9));
    const std::string expectedStart = "<h1>A &lt;&amp;&gt; &quot;q&quot;</h1>\n"
        "<p>x<br>\n<strong><em>b</em></strong><a href=\"https://e.org/a%20b?x=1&amp;y=%22&#39;%3C%41%25\">L<strong>M</strong></a>J<em>D</em></p>\n"
        "<ul>\n<li>a\n<ol>\n<li>b</li>\n<li>c</li>\n</ol>\n\n<ul>\n<li>d</li>\n</ul>\n</li>\n<li>e</li>\n</ul>\n<ol>\n<li>f</li>\n</ol>\n"
        "<blockquote>\n<p>q</p>\n<p>r</p>\n</blockquote>\n<hr>\n<pre><code class=\"language-c++\">\n&lt;x&gt;\n  y</code></pre>\n<pre><code>z</code></pre>\n";
    const auto written = bridge::WriteHtml(document);
    Check(bool(written), "write failed");
    Same(written.html, pageStart + "A &lt;&amp;&gt; &quot;q&quot;" + bodyStart + expectedStart
        + "<table>\n<tbody>\n<tr><td>h</td><td></td></tr>\n<tr><td>1</td><td>2<br>\n3</td></tr>\n</tbody>\n</table>\n<h6>\xEF\xBF\xBD</h6>\n" + pageEnd, "exact page");
    const auto& r = written.report;
    Check(r.links == 1 && r.linksAsText == 2 && r.emptyBlocks == 1 && r.languagesDropped == 1 && r.levelsAdjusted == 1 && r.controlsReplaced == 1 && r.blocks == 15, "write counts");
    bridge::WriteOptions options;
    options.title = "</title><script>";
    options.headerRow = true;
    const auto titled = bridge::WriteHtml(document, options);
    Check(titled.html.starts_with(pageStart + "&lt;/title&gt;&lt;script&gt;" + bodyStart), "title option");
    Check(titled.html.find("<table>\n<thead>\n<tr><th>h</th><th></th></tr>\n</thead>\n<tbody>\n<tr><td>1") != std::string::npos, "header row option");
    Check(titled.html.find("<script") == std::string::npos, "active content");
    document.blocks = {Make(BlockKind::paragraph, {{"x", "", false, false}})};
    const auto small = bridge::WriteHtml(document);
    Same(small.html, pageStart + "Document" + bodyStart + "<p>x</p>\n" + pageEnd, "default title");
    bridge::Limits limits;
    limits.maximumOutputBytes = small.html.size();
    Check(bool(bridge::WriteHtml(document, {}, limits)), "output limit too strict");
    --limits.maximumOutputBytes;
    Check(bridge::WriteHtml(document, {}, limits).error == Error::output_limit, "output limit ignored");
    document.blocks[0].runs[0].text = "\xFF";
    const auto invalid = bridge::WriteHtml(document);
    Check(invalid.error == Error::invalid_model && invalid.html.empty(), "invalid model text accepted");
    Check(bridge::WriteHtml({}).error == Error::empty_document, "empty document accepted");
}

// ---- Limits, malformed input, determinism ----
std::string Repeat(std::string_view s, std::size_t n) {
    std::string out;
    out.reserve(s.size() * n);
    while (n--) out += s;
    return out;
}
void LimitChecks() {
    bridge::Limits limits;
    limits.maximumSourceBytes = 4;
    Check(bool(bridge::ReadHtml(Bytes("<p>x"), {}, limits)) && bridge::ReadHtml(Bytes("<p>xy"), {}, limits).error == Error::source_limit, "HTML source limit");
    Check(bool(bridge::ReadMarkdown(Bytes("abcd"), limits)) && bridge::ReadMarkdown(Bytes("abcde"), limits).error == Error::source_limit, "Markdown source limit");
    limits = {};
    limits.maximumTextBytes = 4;
    Check(bool(bridge::ReadText(Bytes("abcd"), {}, limits)) && bridge::ReadText(Bytes("abcde"), {}, limits).error == Error::source_limit, "text source limit");
    limits = {};
    limits.maximumItems = 4; // Two blocks and two runs.
    Check(bool(bridge::ReadText(Bytes("a\n\nb"), {}, limits)) && bridge::ReadText(Bytes("a\n\nb\n\nc"), {}, limits).error == Error::item_limit, "item limit");
    limits.maximumItems = 3; // p, text, br.
    Check(bool(bridge::ReadHtml(Bytes("<p>a<br>"), {}, limits)) && bridge::ReadHtml(Bytes("<p>a<br><br>"), {}, limits).error == Error::item_limit, "node limit");
    limits = {};
    limits.maximumModelBytes = 1 + sizeof(doc::Run) + sizeof(doc::Block);
    Check(bool(bridge::ReadText(Bytes("a"), {}, limits)) && bridge::ReadText(Bytes("ab"), {}, limits).error == Error::model_limit, "model limit");
    limits = {};
    Check(bool(bridge::ReadHtml(Bytes(Repeat("<div>", 256) + "x"))) && bridge::ReadHtml(Bytes(Repeat("<div>", 257) + "x")).error == Error::depth_limit, "depth limit");
    Check(bridge::ReadHtml(Bytes(Repeat("<!---->", 40000) + "x")).error == Error::work_limit && bool(bridge::ReadHtml(Bytes(Repeat("<!---->", 4000) + "x"))), "comment work limit");
    Check(bridge::ReadMarkdown(Bytes(Repeat("> ", 65) + "x")).error == Error::depth_limit, "Markdown depth limit");
    limits.maximumDepth = 257;
    Check(bridge::ReadHtml(Bytes("x"), {}, limits).error == Error::invalid_options, "depth above the cap accepted");
    for (const std::string_view empty : {"", "<p></p>", "<script>x</script>", "<hr>", "<img src=x>"})
        Check(bridge::ReadHtml(Bytes(empty)).error == Error::empty_document, "empty HTML accepted");
    Check(bridge::ReadMarkdown(Bytes("[a]: https://b.c\n")).error == Error::empty_document, "empty Markdown accepted");
    // Expansion: spans, and one long reference used many times.
    Check(bridge::ReadHtml(Bytes("<table>" + Repeat("<tr><td colspan=1000>x<td>y", 2000) + "</table>")).error == Error::item_limit, "span expansion accepted");
    Check(bridge::ReadHtml(Bytes("<table><tr><td colspan=1000 rowspan=65534>x" + Repeat("<tr><td>", 5000) + "</table>")).error == Error::item_limit, "row span expansion accepted");
    Check(bridge::ReadMarkdown(Bytes(Repeat("[a] ", 60000) + "\n\n[a]: https://" + std::string(8000, 'x') + "\n")).error == Error::model_limit, "reference expansion accepted");
}
void Hostile() {
    // Pathological repetition ends quickly, with a result or a typed failure.
    const std::size_t n = sanitized ? 100'000 : 300'000;
    const std::vector<std::pair<bool, std::string>> sources = {
        {true, Repeat("<!---->", n / 7)}, {true, Repeat("<!-- - ", n / 7)}, {true, Repeat("<a href=\"https://e.org\">", n / 24)}, {true, Repeat("<b>", 200) + Repeat("<i>x</i>", n / 8)},
        {true, Repeat("<table><tr><td>", 80) + Repeat("<li>", n / 4)}, {true, Repeat("<", n)}, {true, Repeat("</", n / 2)}, {true, Repeat("<meta ", n / 6)}, {true, Repeat("&", n)},
        {true, Repeat("<title>", n / 7)}, {true, "<a href='https://" + std::string(8000, 'a') + "'>" + Repeat("<b>x</b>y", n / 9)},
        {false, Repeat("[", n)}, {false, Repeat("](", n / 2)}, {false, Repeat("[a](", n / 4)}, {false, Repeat("<a b=\"", n / 6)}, {false, Repeat("<!--", n / 4)}, {false, Repeat("<!--\n\n", n / 6)},
        {false, Repeat("<div>\n\n", n / 7)}, {false, Repeat("<script>\n\n", n / 10)}, {false, Repeat("<script>", n / 8)}, {false, Repeat("<style></x ", n / 11)}, {false, Repeat("[a]: ", n / 5)},
        {false, Repeat("[a]: <\n\n", n / 8)}, {false, Repeat("a\\", n / 2)}, {false, Repeat("- [a]\n", n / 6) + "\n[a]: https://e.org\n"}, {false, Repeat("www.", n / 4)}, {false, Repeat("https://", n / 8)},
        {false, Repeat("![", n) + Repeat("[a](b)", n / 2)}, {false, Repeat("a**b*c_", n)}, // Refused: see NOTES.md.
    };
    std::size_t index = 0;
    for (const auto& [html, source] : sources) {
        const auto start = std::chrono::steady_clock::now();
        const auto read = html ? bridge::ReadHtml(Bytes(source)) : bridge::ReadMarkdown(Bytes(source));
        const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        Check(bool(read) != read.document.blocks.empty(), "failure carried a document");
        if (std::getenv("DOCBRIDGE_TIMES")) std::printf("hostile %zu: %.2f s %s\n", index, seconds, std::string(bridge::ErrorCode(read.error)).c_str());
        Check(seconds < 120, "hostile source " + std::to_string(index) + " took too long");
        ++index;
    }
    const auto code = [](bool html, const std::string& source) {
        return bridge::ErrorCode((html ? bridge::ReadHtml(Bytes(source)) : bridge::ReadMarkdown(Bytes(source))).error);
    };
    Check(code(false, Repeat("![", 200'000) + Repeat("[a](b)", 90'000)) == "work_limit", "open image brackets are not bounded");
    Check(code(false, Repeat("a**b*c_", 100'000)) == "work_limit", "emphasis lookback is not bounded");
    Check(code(false, Repeat("snake_case_name ", 100'000)) == "none" && code(false, Repeat("![a](b) [c](d)\n\n", 20'000)) == "none", "ordinary text was refused");
    // Columns that were once covered by a row span are not scanned again for every later row.
    const auto start = std::clock(); // Processor time: independent of the load of the machine.
    Check(code(true, "<table><tr>" + Repeat("<td colspan=1000 rowspan=2>x", 100) + Repeat("<tr><td>z", 90'000)) == "item_limit", "wide table was not refused");
    const auto seconds = static_cast<double>(std::clock() - start) / CLOCKS_PER_SEC;
    if (std::getenv("DOCBRIDGE_TIMES")) std::printf("covered columns: %.2f s\n", seconds);
    Check(seconds < (sanitized ? 40 : 2), "covered columns are scanned for every row");
}
const std::string richHtml = "<!DOCTYPE html><html><head><meta charset=utf-8><title>t</title></head><body><h1>H &amp; x</h1><p>a <b>b<i>c</b></i> <a href=\"https://e.org\">l</a><br>z"
    "<ul><li>1<ol start=3><li>2</ol>t<li><pre>p\n</pre></ul><table><caption>c</caption><tr><th rowspan=2>a<th colspan=3>b<tr><td>c</table>"
    "<blockquote>q<hr></blockquote><pre><code class=language-c>x &lt; y</code></pre><!-- c --><img alt=\"\xC3\xA9\"></body></html>";
const std::string richMarkdown = "---\na: b\n---\n# T [x][y] `[y]`\n\n<div align=\"c\">\n<b>r</b>\n</div>\n\n- a\n  1. b <br> **c:**<i>d</i>\n\n> q\n\n| a | b |\n|---|---|\n| [y] | ![i][y] |\n\n"
    "```c\n<b>[y]\n```\n\n<!-- x\n\ny -->\n\nhttps://e.org \\[ &copy; \xC3\xA9\n\n[y]: https://y.org \"t\"\n";
void Consistent(const bridge::ReadResult& read) {
    Check(bool(read) != read.document.blocks.empty(), "a failure carried a document, or a success was empty");
    if (!read) return;
    const auto written = bridge::WriteHtml(read.document);
    Check(bool(written), "a decoded document could not be written: " + std::string(bridge::ErrorCode(written.error)));
    Check(bool(bridge::ReadHtml(Bytes(written.html))), "written HTML could not be read");
}
void Sweeps() {
    std::uint32_t seed = 20260601;
    const auto next = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    static constexpr std::string_view pieces[] = {"<", ">", "\"", "[", "]", "(", ")", "`", "```\n", "\n\n", "\n", "\\", "&", "<td>", "</table>", "<table>", "<li>", "</ul>", "<!--", "-->", "\xFF", "\xC3", "* ", "> ", ",", "]: "};
    for (const auto& [html, base] : {std::pair{true, richHtml}, std::pair{false, richMarkdown}}) {
        const auto read = [&, isHtml = html](std::string_view s) { return isHtml ? bridge::ReadHtml(Bytes(s)) : bridge::ReadMarkdown(Bytes(s)); };
        for (std::size_t cut = 0; cut <= base.size(); ++cut) {
            Consistent(read(std::string_view(base).substr(0, cut)));
            Consistent(bridge::ReadText(Bytes(std::string_view(base).substr(0, cut))));
        }
        for (int round = 0; round < (sanitized ? 2000 : 8000); ++round) {
            auto mutated = base;
            for (auto edits = 1 + next() % 4; edits; --edits) {
                const auto at = next() % (mutated.size() + 1);
                const auto piece = pieces[next() % std::size(pieces)];
                switch (next() % 4) {
                    case 0: mutated.insert(at, piece); break;
                    case 1: mutated.erase(at, next() % 16); break;
                    case 2: if (at < mutated.size()) mutated[at] = static_cast<char>(next()); break;
                    default: mutated.insert(at, mutated.substr(next() % mutated.size(), next() % 40)); break;
                }
            }
            Consistent(read(mutated));
        }
        Check(Show(read(base).document) == Show(read(base).document), "reading is not deterministic");
        // What is written reads back as the same document.
        const auto first = read(base).document;
        const auto page = bridge::WriteHtml(first).html;
        Check(page == bridge::WriteHtml(first).html, "writing is not deterministic");
        Same(Show(bridge::ReadHtml(Bytes(page)).document), Show(first), "round trip through HTML");
    }
}

// ---- Registry ----
void Registry() {
    registry::Registry formats;
    for (const char* id : {"html", "markdown", "txt"}) { // Registered by the built-in owners in the product.
        registry::FormatInfo info;
        info.id = id; info.name = id; info.family = "markup"; info.extensions = {id}; info.mediaType = std::string("text/") + id;
        formats.addFormat(std::move(info));
    }
    arken_fmt_docbridge_register(formats);
    Check(formats.formats().size() == 3 && formats.decoders().size() == 3 && formats.encoders().size() == 1 && formats.samples().size() == 3, "registration");
    for (const auto& sample : formats.samples()) {
        Check(formats.canConvert(sample.format, "html"), "route missing");
        const auto converted = formats.convert(sample.format, "html", sample.bytes);
        Check(bool(converted) && converted.route == "decode:document:encode" && converted.mediaType == "text/html" && !converted.report.empty(), "sample failed: " + sample.format);
        Check(formats.convert(sample.format, "html", sample.bytes).bytes == converted.bytes, "registry route is not deterministic");
        const std::string page(reinterpret_cast<const char*>(converted.bytes.data()), converted.bytes.size());
        Check(page.find("Sample") != std::string::npos, "sample content missing");
        registry::Options options;
        options.set("title", "My title");
        options.set("header_row", "true");
        const auto titled = formats.convert(sample.format, "html", sample.bytes, options);
        const std::string titledPage(reinterpret_cast<const char*>(titled.bytes.data()), titled.bytes.size());
        Check(titledPage.find("<title>My title</title>") != std::string::npos, "title option");
        Check((titledPage.find("<th>Key</th>") != std::string::npos) == (sample.format != "txt"), "header_row option");
        options.set("header_row", "yes");
        Check(formats.convert(sample.format, "html", sample.bytes, options).failure->code == "invalid_options", "malformed option accepted");
        registry::Limits limits;
        limits.maximumOutputBytes = 100;
        Check(formats.convert(sample.format, "html", sample.bytes, {}, limits).failure->code == "output_limit", "output limit ignored");
        limits = {};
        limits.maximumItems = 2;
        Check(formats.convert(sample.format, "html", sample.bytes, {}, limits).failure->code == "item_limit", "item limit ignored");
        limits = {};
        limits.maximumModelBytes = 64;
        Check(formats.convert(sample.format, "html", sample.bytes, {}, limits).failure->code == "model_limit", "model limit ignored");
    }
    const auto code = [&](const char* format, std::string_view source, const char* option, const char* value) {
        registry::Options options;
        if (option) options.set(option, value);
        const auto result = formats.convert(format, "html", Bytes(source), options);
        return result ? std::string("ok") : result.failure->code;
    };
    Check(code("html", "<p>\xE9", "charset", "windows-1252") == "ok" && code("html", "<p>\xE9", "charset", "utf-8") == "invalid_utf8" && code("html", "<p>x", "charset", "koi8") == "invalid_options"
        && code("html", "<nav>x</nav>", "drop_navigation", "true") == "empty_document" && code("html", "<p>x", "drop_navigation", "1") == "invalid_options", "HTML options");
    Check(code("txt", "a\nb", "join_lines", "true") == "ok" && code("txt", "a", "join_lines", "x") == "invalid_options" && code("txt", "\xE9", "charset", "windows-1252") == "ok"
        && code("txt", "a", "charset", "x") == "invalid_options" && code("markdown", "a", "charset", "auto") == "invalid_options", "text options");
}

// ---- Independent oracle (tests/html_oracle.py, Python's html.parser) ----
std::string Json(std::string_view s) {
    std::string out = "\"";
    char buffer[8];
    for (const char c : s) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(c); }
        else if (static_cast<unsigned char>(c) < 0x20) { std::snprintf(buffer, sizeof buffer, "\\u%04x", static_cast<unsigned>(c)); out += buffer; }
        else out.push_back(c);
    }
    return out + "\"";
}
std::string Json(const std::vector<doc::Run>& runs) {
    std::string out = "[";
    for (const auto& run : runs)
        out += (out.size() > 1 ? ",[" : "[") + Json(run.text) + "," + Json(run.link) + (run.bold ? ",1" : ",0") + (run.italic ? ",1]" : ",0]");
    return out + "]";
}
std::string Json(const doc::Document& document) {
    std::string out;
    for (const auto& block : document.blocks) {
        out += "[" + std::to_string(static_cast<int>(block.kind)) + "," + std::to_string(block.level) + (block.ordered ? ",1," : ",0,") + Json(block.language) + "," + Json(block.runs) + ",[";
        for (std::size_t r = 0; r < block.rows.size(); ++r) {
            out += r ? ",[" : "[";
            for (std::size_t c = 0; c < block.rows[r].size(); ++c) out += (c ? "," : "") + Json(block.rows[r][c]);
            out += "]";
        }
        out += "]]\n";
    }
    return out;
}
std::string ReadFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), {});
}
void WriteFile(const std::filesystem::path& path, std::string_view text) { std::ofstream(path, std::ios::binary).write(text.data(), static_cast<std::streamsize>(text.size())); }
bridge::ReadResult ReadByName(const std::string& name, std::string_view source) {
    if (name.ends_with(".html") || name.ends_with(".htm") || name.ends_with(".xhtml")) return bridge::ReadHtml(Bytes(source));
    if (name.ends_with(".md") || name.ends_with(".markdown")) return bridge::ReadMarkdown(Bytes(source));
    return bridge::ReadText(Bytes(source));
}
void Oracle() {
    if (std::system("python3 -c 'import html.parser' >/dev/null 2>&1") != 0) { std::printf("python3 is not available: oracle skipped\n"); return; }
    const auto directory = std::filesystem::temp_directory_path() / ("docbridge-oracle-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    const std::vector<std::pair<std::string, std::string>> sources = {{"rich.html", richHtml}, {"rich.md", richMarkdown}, {"notes.txt", "a <b> & \"c\"\n  d\n\n\fe\n"},
        {"NOTES.md", ReadFile(std::filesystem::path(ARKEN_FMT_CAPSULE_DIR) / "NOTES.md")},
        {"contract.md", ReadFile(std::filesystem::path(ARKEN_FMT_CAPSULE_DIR) / "../arken_file_conversion_v1/FORMAT_CAPSULES.md")}};
    int index = 0;
    for (const auto& [name, source] : sources) {
        const auto read = ReadByName(name, source);
        Check(bool(read), "oracle source rejected: " + name);
        WriteFile(directory / (std::to_string(index) + ".json"), Json(read.document));
        WriteFile(directory / (std::to_string(index++) + ".page"), bridge::WriteHtml(read.document).html);
    }
    const auto command = "python3 -I '" + std::string(ARKEN_FMT_CAPSULE_DIR) + "/tests/html_oracle.py' '" + directory.string() + "'";
    const auto status = std::system(command.c_str());
    std::filesystem::remove_all(directory);
    Check(status == 0, "the html.parser oracle disagrees with the written pages");
}

// --corpus LIST OUT: converts every file named in LIST (one path per line) and writes
// OUT/<n>.json, OUT/<n>.page for the oracle, and one summary line per file to stdout.
int Corpus(const char* list, const char* out) {
    std::ifstream names(list);
    std::string name;
    std::size_t index = 0;
    while (std::getline(names, name)) {
        const auto source = ReadFile(name);
        const auto start = std::chrono::steady_clock::now();
        const auto read = ReadByName(name, source);
        const auto written = bridge::WriteHtml(read.document);
        const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::printf("%zu\t%s\t%zu\t%zu\t%.3f\t%s\n", index, std::string(bridge::ErrorCode(read.error)).c_str(), source.size(), read.document.blocks.size(), seconds, name.c_str());
        if (read && written) {
            WriteFile(std::filesystem::path(out) / (std::to_string(index) + ".json"), Json(read.document));
            WriteFile(std::filesystem::path(out) / (std::to_string(index) + ".page"), written.html);
        }
        if (read && !written) { std::fprintf(stderr, "write failed: %s\n", name.c_str()); return 1; }
        ++index;
    }
    return 0;
}
}

int main(int argc, char** argv) {
    if (argc == 4 && !std::strcmp(argv[1], "--corpus")) return Corpus(argv[2], argv[3]);
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(bridge::revision).c_str()); return 0; }
    try {
        HtmlModels(); Charsets(); MarkdownModels(); TextModels(); Writer(); LimitChecks(); Hostile(); Sweeps(); Registry(); Oracle();
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("Document bridge checks passed: %u\n", checks);
    return 0;
}
