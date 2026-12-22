#include "arken_fmt_tablemarkup_v1/tablemarkup.hpp"
#include <cstdio>
#include <cstring>
#include <ctime>
#include <stdexcept>
#include <string>

namespace {
namespace markup = arken::fmt::tablemarkup;
namespace registry = arken::file_conversion::v1::registry;
using markup::CellKind;
using markup::Error;
using markup::Table;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
std::span<const std::byte> Bytes(std::string_view s) { return std::as_bytes(std::span(s.data(), s.size())); }
struct Random {
    std::uint32_t state;
    std::uint32_t next(std::uint32_t bound) { state = state * 1664525u + 1013904223u; return (state >> 8) % bound; }
};

// Rows as "a|b/c|d" with line feeds shown as '~'.
std::string Show(const Table& table) {
    std::string out;
    for (const auto& row : table.rows) {
        if (&row != &table.rows.front()) out += " / ";
        for (std::size_t i = 0; i < row.size(); ++i) {
            if (i) out += '|';
            out += row[i].value;
        }
    }
    for (auto& c : out) if (c == '\n') c = '~';
    return out;
}
std::string Entry(const markup::Report& report, std::string_view name) {
    for (const auto& [key, value] : report) if (key == name) return value;
    return {};
}
using Read = markup::ReadResult (*)(std::span<const std::byte>, const markup::ReadOptions&, const markup::Limits&) noexcept;
std::string Outcome(Read read, std::string_view source, const markup::ReadOptions& options = {}, const markup::Limits& limits = {}) {
    const auto result = read(Bytes(source), options, limits);
    if (!result) {
        Check(result.table.rows.empty() && result.report.empty(), "a failure carries a table");
        return "!" + std::string(markup::ErrorCode(result.error));
    }
    for (const auto& row : result.table.rows) Check(row.size() == result.table.columns, "table is not rectangular");
    return Show(result.table);
}
void Is(const std::string& actual, const std::string& expected, std::string_view source) {
    Check(actual == expected, "for <" + std::string(source.substr(0, 300)) + ">\n  expected <" + expected + ">\n  actual   <" + actual + ">");
}
void Html(std::string_view source, const std::string& expected, const markup::ReadOptions& options = {}) {
    Is(Outcome(markup::ReadHtml, source, options), expected, source);
}
void Markdown(std::string_view source, const std::string& expected, const markup::ReadOptions& options = {}) {
    Is(Outcome(markup::ReadMarkdown, source, options), expected, source);
}

void HtmlStructure() {
    Html("<table><tr><td>a</td><td>b</td></tr><tr><td>c</td><td>d</td></tr></table>", "a|b / c|d");
    Html("<TABLE><TR><TD>a<TD>b<TR><TD>c<TD>d</TABLE>", "a|b / c|d");            // omitted end tags, upper case
    Html("<table><td>a<th>b</td>x</table>", "a|bx");                               // implied row; </td> does not close th
    Html("<table><tfoot><tr><td>f</tfoot><tbody><tr><td>b</tbody><thead><tr><th>h</thead></table>", "h / b / f");
    Html("<table><thead><tr><th>1</thead><thead><tr><th>2</thead><tr><td>3</table>", "1 / 2 / 3");
    Html("<table><caption>Title</caption><colgroup><col><col></colgroup><tr><td>a</table>", "a");
    Html("<table><tr><td>a<td>b<tr><td>c</table>", "a|b / c|");
    Html("<table><tr></tr><tr><td>a</table>", "a");
    Html("<table>stray<tr>x<td>a</table>", "a");
    Html("<table><tr><td>a<table><tr><td>b<td>c<tr><td>d</table>e<td>f</table>", "a~b c~d~e|f"); // nested, flattened
    markup::ReadOptions second;
    second.tableIndex = 1;
    Html("<table><tr><td>a<table><tr><td>b<td>c<tr><td>d</table>e<td>f</table>", "b|c / d|", second);
    Html("<table><tr><td>a</table><table><tr><td>b</table>", "b", second);
    Html("<table><tr><table><tr><td>b</table>", "b", second);                       // a table in a row closes the first
    Html("<!-- <table><tr><td>no</table> --><script>'<table>'</script><title><table></title><table><tr><td>yes</table>", "yes");
    Html("<!--><table><tr><td>a</table>-->", "a");
    Html("<!DOCTYPE html><?php echo 1 ?><table a='>' b=\"<td>\"><tr><td c=d>x</ td></table>", "x");
    Html("<table><tr><td>1 < 2 <3</table>", "1 < 2 <3");
    Html("<div><table><tr><td><div><p>a</div></td></tr></table></div>", "a");
}
void HtmlSpans() {
    markup::ReadOptions blank;
    blank.spanFill = markup::SpanFill::blank;
    const std::string_view both = "<table><tr><td rowspan=2 colspan=2>a<td>b<tr><td>c<tr><td>d</table>";
    Html(both, "a|a|b / a|a|c / d||");
    Html(both, "a||b / ||c / d||", blank);
    Html("<table><tr><td>a<td rowspan=0>b<tr><td>c<tbody><tr><td>d<td>e</table>", "a|b / c|b / d|e");
    Html("<table><tbody><tr><td rowspan=9>a<tbody><tr><td>b</table>", "a / b");      // clipped at the row group
    Html("<table><tr><td rowspan=2>a<td rowspan=3>b<tr></tr><tr><td>c</table>", "a|b / c|b");
    Html("<table><tr><td colspan=0>a<td colspan=x>b<td colspan=' 2px'>c</table>", "a|b|c|c");
    Html("<table><tr><td>a<td>b<td rowspan=2>c<tr><td>d</table>", "a|b|c / d||c");
    Html("<table><tr><td>a<td rowspan=2>b<tr><td colspan=2>c</table>", "a|b / c|c"); // overlap: the later cell wins
    const std::string wide = "<table><tr><td colspan=5000>a</table>";
    Check(markup::ReadHtml(Bytes(wide)).table.columns == 1000, "colspan is not clamped to 1000");
    const auto result = markup::ReadHtml(Bytes(both));
    Check(Entry(result.report, "spanning_cells") == "1" && Entry(result.report, "span_cells_repeated") == "3", "span counts");
}
void HtmlText() {
    const auto cell = [](std::string_view content, const std::string& expected, const markup::ReadOptions& options = {}) {
        Html("<table><tr><td>" + std::string(content) + "</table>", expected, options);
    };
    cell("  a \n\t b&nbsp;&nbsp;c  ", "a b c");
    cell("a<br>b<br/><br>c<br>", "a~b~~c");
    cell("<p>a</p><p>b</p><ul><li>c<li>d</ul>", "a~b~c~d");
    cell("<pre>\n x\n  y</pre>z", "x~  y~z");
    cell("a<b>b</b><i> c</i>", "ab c");
    cell("&lt;&amp;&copy;&copy &notit; &notin; &#65;&#x42;&#150;&#0;&#xD800;&#x110000; &unknown; & &#; &NotEqualTilde;",
        "<&\xC2\xA9\xC2\xA9 \xC2\xACit; \xE2\x88\x89 AB\xE2\x80\x93\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD &unknown; & &#; \xE2\x89\x82\xCC\xB8");
    cell("<img alt='&lt;x&gt;' src=y>", "<x>");
    cell("a<script>b</script><style>c</style><svg><title>d</title><text>e</text></svg>f<select><option>g</select>", "af");
    cell("a<svg/>b<svg><div>c</div></svg>", "ab~c");
    cell("a<span style='color:red; display : NONE'>b<span>c</span>d</span>e<b hidden>f</b>", "ae");
    cell("a<p hidden>b<p>c", "a~c");
    cell("a<span hidden>b", "a");
    // What a hidden element covers when its end tag, or that of the items inside it, is omitted.
    cell("<ul><li>a<li hidden>b</ul>c", "a~c");
    cell("<ul><li hidden>a<ul><li>b</li><li>c</ul></li><li>d</ul>e", "d~e");
    cell("<dl><dt hidden>a<dd>b</dl>", "b");
    cell("<p hidden>a<div>b</div>", "b");
    cell("<table><tr><td><ul><li hidden>a</ul>b</table>", "b");
    cell("<div>a<span hidden>b</div>c", "a~c");
    cell("<div hidden>a<div>b</div>c</div>d", "d");
    cell("<div hidden>a</section>b</div>c", "c");
    cell("<div style='white-space:pre'>a</div>b", "a~b");
    Html("<table><tr><td style='white-space:pre-wrap'>x<table><tr><td>a</td><td>b</td></tr></table></table>", "x~a b");
    markup::ReadOptions options;
    options.lineBreaksAsSpaces = true;
    cell("a<br><br>b<p>c</p>", "a b c", options);
    Html("<table><tr><td style='white-space:pre-wrap'>a\nb<br>c<p>d</p></table>", "a b c d", options);
    options = {};
    options.imageText = false;
    cell("a<img alt=b>", "a", options);
    options = {};
    options.hiddenContent = true;
    cell("a<span hidden>b</span>", "ab", options);
    const std::string_view rows = "<table><tr hidden><td>a<tr><td style=display:none>b<td>c<tbody hidden><tr><td>d</table>";
    Html(rows, "c");
    Html(rows, "a| / b|c / d|", options);
    const auto result = markup::ReadHtml(Bytes(rows));
    Check(Entry(result.report, "hidden_rows_dropped") == "2" && Entry(result.report, "hidden_cells_dropped") == "1", "hidden counts");
    const auto counted = markup::ReadHtml(Bytes("<table>t<caption>c</caption><tr><td><a href=x>l</a><input><input type=hidden><iframe>z</iframe><table></table></table>"));
    for (const auto* name : {"link_targets_dropped", "form_controls_dropped", "embedded_content_dropped", "nested_tables_flattened",
             "captions_dropped", "texts_outside_cells_dropped"})
        Check(Entry(counted.report, name) == "1", std::string("count of ") + name);
}
void Types() {
    const auto html = markup::ReadHtml(Bytes("<table><tr><th>1</th><td>1</td><td>-2.50e3</td><td>01</td><td>1,000</td><td>true</td><td></td></table>"));
    const CellKind kinds[] = {CellKind::text, CellKind::number, CellKind::number, CellKind::text, CellKind::text, CellKind::boolean, CellKind::empty};
    for (std::size_t i = 0; i < 7; ++i) Check(html.table.rows[0][i].kind == kinds[i], "html cell kind " + std::to_string(i));
    const auto markdown = markup::ReadMarkdown(Bytes("1|2\n-|-\n3|x"));
    Check(markdown.table.rows[0][0].kind == CellKind::text && markdown.table.rows[1][0].kind == CellKind::number, "markdown cell kinds");
    markup::ReadOptions plain;
    plain.inferTypes = false;
    Check(markup::ReadMarkdown(Bytes("1|2\n-|-\n3|x"), plain).table.rows[1][0].kind == CellKind::text, "infer_cell_types=false");
}
void Encodings() {
    Html("\xEF\xBB\xBF<table><tr><td>\xC3\xA9</table>", "\xC3\xA9");
    Html("<meta charset=\"ISO-8859-1\"><table><tr><td>\xE9\x80</table>", "\xC3\xA9\xE2\x82\xAC");
    Html("<meta http-equiv=Content-Type content='text/html; charset=windows-1252'><table><tr><td>\xE9</table>", "\xC3\xA9");
    Html("<!-- <meta charset=latin1> --><table><tr><td>\xC3\xA9</table>", "\xC3\xA9");
    Html("<meta charset=shift_jis><table><tr><td>a</table>", "a");
    Html("<meta charset=shift_jis><table><tr><td>\x83\x41</table>", "!unsupported_charset");
    Html("<table><tr><td>\xE9</table>", "!invalid_encoding");
    markup::ReadOptions options;
    options.charset = markup::Charset::windows1252;
    Html("<table><tr><td>\xE9</table>", "\xC3\xA9", options);
    Markdown("a|b\n-|-\n\xE9|", "a|b / \xC3\xA9|", options);
    Markdown("a|b\r\n-|-\r\nc|d\r\r", "a|b / c|d");
    Markdown("a|b\n-|-\n\xE9|", "!invalid_encoding");
    for (const bool big : {false, true}) {
        std::string wide = big ? "\xFE\xFF" : "\xFF\xFE";
        const auto unit = [&](unsigned c) {
            const char high = static_cast<char>(c >> 8), low = static_cast<char>(c & 255);
            wide += big ? high : low;
            wide += big ? low : high;
        };
        for (const char c : std::string_view("<table><tr><td>")) unit(static_cast<unsigned char>(c));
        unit(0xD83D);
        unit(0xDE00);
        for (const char c : std::string_view("</table>")) unit(static_cast<unsigned char>(c));
        Html(wide, "\xF0\x9F\x98\x80");
        Html(wide + "x", "!invalid_encoding");
        unit(0xD83D);
        Html(wide, "!invalid_encoding");
    }
}
void MarkdownTables() {
    Markdown("| a | b |\n| --- | :-: |\n| c | d |\n", "a|b / c|d");
    Markdown("a | b\n--- | ---\nc | d\n\nnot | table", "a|b / c|d");
    Markdown("text\na | b\n-- | -:\nc\nd|e|f", "a|b / c| / d|e");
    Markdown("|a|\n|-|\n|b|", "a / b");
    Markdown("| a \\| b | `c\\|d` |\n|---|---|\n| \\\\ | x \\\\| y", "a | b|c|d / \\|x | y");
}
void MarkdownBlocks() {
    Markdown("```\na|b\n-|-\n```\nc|d\n-|-", "c|d");
    Markdown("~~~~ x\na|b\n-|-\n~~~\n~~~~\nc|d\n-|-", "c|d");
    Markdown("    a|b\n    -|-\n\nc|d\n-|-", "c|d");
    Markdown("<!--\na|b\n-|-\n\n-->\nc|d\n-|-", "c|d");
    Markdown("<div>\na|b\n-|-\n</div>\n\nc|d\n-|-", "c|d");
    Markdown("> a|b\n> -|-\n> c|d\ne|f", "a|b / c|d");
    Markdown("- x\n\n  a|b\n  -|-\n  c|d\n- y", "a|b / c|d");
    Markdown("1. x\n\n\ta|b\n\t-|-\n\tc|d", "a|b / c|d");
    Markdown("> - > a|b\n>   > -|-\n>   > c|d", "a|b / c|d");
    Markdown("a|b\n-|-\nc|d\n# h | i", "a|b / c|d");
    Markdown("a|b\n-|-\nc|d\n> h | i", "a|b / c|d");
    Markdown("a|b\n-|-\nc|d\n```\n", "a|b / c|d");
    Markdown("a|b\n-|-|-\n", "!no_table");
    Markdown("a\n---\nb", "!no_table");
    Markdown("a|b\n- | -\n", "!no_table");     // a list item
    Markdown("a|b\n    -|-\n", "!no_table"); // paragraph text
    Markdown("a\n:-\nb", "a / b");
    Markdown("a|b\n\n-|-\n", "!no_table");
    Markdown("|---|---|\n|a|b|", "!no_table");
    markup::ReadOptions second;
    second.tableIndex = 1;
    Markdown("a|b\n-|-\n\nc|d\n-|-\ne|f", "c|d / e|f", second);
    Markdown("|  |  |\n|--|--|\n|a|b|", "a|b"); // a blank header is not data
    // Raw HTML tables count only when there is no pipe table.
    Markdown("# x\n\n<table>\n<tr><td>a</td>\n\n<td>b</td></tr>\n</table>\n", "a|b");
    Markdown("<table><tr><td>a</table>\n\nc|d\n-|-", "c|d");
    Markdown("`<table>` and\n\n```\n<table><tr><td>a</table>\n```\n", "!no_table");
}
void MarkdownInline() {
    const auto cell = [](std::string_view content, const std::string& expected, const markup::ReadOptions& options = {}) {
        const auto source = "h\\|h|i\n-|-\n|" + std::string(content) + "|\n\n[ref]: https://example.org/\n[Other  Ref]: <x> 'y'\n";
        const auto result = markup::ReadMarkdown(Bytes(source), options);
        Check(bool(result) && result.table.rows[0][0].value == "h|h", "markdown inline: " + source);
        Is(result.table.rows[1][0].value, expected, content);
    };
    cell("a\\|b `c\\|d` \\* \\\\ ", "a|b c|d * \\");
    cell("**a** *b* ***c*** __d__ _e_ ~~f~~ ~g~", "a b c d e f g");
    cell("snake_case_name 2*3*4 a * b ** c __init__", "snake_case_name 234 a * b ** c init");
    cell("**a *b* c** *a **b* c**", "a b c a b c");
    cell("*a", "*a");
    cell("~~~a~~~ ~~b~", "~~~a~~~ ~~b~");
    cell("[a *b*](https://x.y/(z) \"t\") [c](<d e>) [ref] [d][ref] [e][] [f][OTHER ref] [ref][]", "a b c ref d [e][] f ref");
    cell("[a [b](c) d](e)", "[a b d](e)");
    cell("[a](b c) [ ] [x]", "[a](b c) [ ] [x]");
    cell("![alt *x*](y) [![i](j)](k)", "alt x i");
    cell("`` a`b `` ` ` `x", "a`b   `x");
    cell("<https://a.b/c_d_e> <me@x.org> <b>x</b> <!-- y --> 1 < 2 <3", "https://a.b/c_d_e me@x.org x  1 < 2 <3");
    cell("a<br>b<br/>c<br>", "a\nb\nc");
    cell("&amp; &copy; &copy &#35; &#x22; &nope;", "& \xC2\xA9 &copy # \" &nope;");
    cell("&#32;a&#32;&#10;", " a \n");
    cell("<img src=x alt='y z'>", "y z");
    markup::ReadOptions options;
    options.imageText = false;
    cell("a ![b [c](d)](e) f", "a  f", options);
    options = {};
    options.inlineMarkup = true;
    options.inferTypes = false;
    const auto kept = markup::ReadMarkdown(Bytes("a|b\n-|-\n**x** \\| y|`z`"), options);
    Check(Show(kept.table) == "a|b / **x** | y|`z`", "inline_markup=keep");
    const auto counted = markup::ReadMarkdown(Bytes("a|b\n-|-\n[x](y)|![x](y)|z\n<b>|"));
    for (const auto* name : {"link_targets_dropped", "images_replaced_by_text", "excess_cells_dropped", "html_tags_dropped"})
        Check(Entry(counted.report, name) == "1", std::string("count of ") + name);
}

Table Make(std::initializer_list<std::initializer_list<std::string>> rows) {
    Table table;
    for (const auto& row : rows) {
        auto& cells = table.rows.emplace_back();
        for (const auto& value : row) cells.push_back({value.empty() ? CellKind::empty : CellKind::text, value, {}});
        table.columns = cells.size();
    }
    return table;
}
void Writers() {
    auto table = Make({{"n<a>me", "count"}, {"a|b\nc", "12"}, {"*x* & &amp;", ""}});
    table.rows[1][1].kind = CellKind::number;
    const auto html = markup::WriteHtml(table, {true, false});
    Is(html.text, "<table>\n<thead>\n<tr><th>n&lt;a&gt;me</th><th>count</th></tr>\n</thead>\n<tbody>\n<tr><td>a|b<br>c</td><td>12</td></tr>\n"
        "<tr><td>*x* &amp; &amp;amp;</td><td></td></tr>\n</tbody>\n</table>\n", "WriteHtml");
    Check(markup::WriteHtml(table, {false, false}).text.starts_with("<table>\n<tbody>\n<tr><td>n&lt;a&gt;me</td>"), "header_row=false");
    const auto page = markup::WriteHtml(table).text;
    Check(page.starts_with("<!DOCTYPE html>\n<html>") && page.ends_with("</html>\n") && page.find(html.text) != page.npos, "full document");
    Is(markup::WriteMarkdown(table).text, "| n\\<a>me | count |\n| --- | ---: |\n| a\\|b<br>c | 12 |\n| \\*x\\* & \\&amp; |  |\n", "WriteMarkdown");
    Is(markup::WriteMarkdown(table, {false}).text.substr(0, 26), "|  |  |\n| --- | --- |\n| n\\", "blank header");
    table.rows[2].pop_back();
    Check(markup::WriteHtml(table).error == Error::invalid_model && markup::WriteMarkdown(table).error == Error::invalid_model, "ragged table written");
    Check(markup::WriteHtml({}).error == Error::empty_table && markup::WriteMarkdown({}).error == Error::empty_table, "empty table written");
    table = Make({{"\xFF"}});
    Check(markup::WriteHtml(table).error == Error::invalid_text && markup::WriteMarkdown(table).text.empty(), "invalid UTF-8 written");
    table = Make({{"a", "b"}, {"c", "d"}});
    for (const bool html_ : {true, false}) {
        const auto write = [&](std::uint64_t maximum) {
            markup::Limits limits;
            limits.maximumOutputBytes = maximum;
            return html_ ? markup::WriteHtml(table, {}, limits) : markup::WriteMarkdown(table, {}, limits);
        };
        const auto size = write(1 << 20).text.size();
        Check(bool(write(size)) && write(size - 1).error == Error::output_limit, "output limit boundary");
    }
}
// Any text survives writing and reading back, exactly.
void RoundTrips() {
    Random random{99};
    constexpr std::string_view pieces[] = {"a", "b c", " ", "  ", "\n", "\n\n", "\t", "\r", "|", "\\", "*", "**", "_", "~~", "`", "``", "[", "](x)", "!", "<", "<b>",
        "</td>", "<!--", "&", "&amp;", "&#32;", "#", "-", "---", ":", "1.", ">", "\"", "'", "\xC3\xA9", "\xC2\xA0", "\xE3\x80\x82", "\xF0\x9F\x98\x80", "<br>", "<br", "http://a_b_.c/*d*", "\f", "\v", "\x01",
        "=", "{", "(", ")", "]", "[ref]", "|---|", "$", "0", "x@y.z"};
    for (unsigned n = 0; n < 6000; ++n) {
        Table table;
        table.columns = 1 + random.next(4);
        const auto rows = 1 + random.next(5);
        for (std::uint32_t r = 0; r < rows; ++r) {
            auto& row = table.rows.emplace_back();
            for (std::uint64_t c = 0; c < table.columns; ++c) {
                std::string value;
                for (auto k = random.next(7); k; --k) value += pieces[random.next(std::size(pieces))];
                row.push_back({value.empty() ? CellKind::empty : CellKind::text, value, {}});
            }
        }
        table.rows[0][0].value += "h"; // a blank header row is not carried
        table.rows[0][0].kind = CellKind::text;
        markup::ReadOptions options;
        options.inferTypes = false;
        const bool header = random.next(2);
        const auto html = markup::WriteHtml(table, {header, random.next(2) == 1});
        const auto back = markup::ReadHtml(Bytes(html.text), options);
        Check(bool(back) && back.table.rows == table.rows && back.table.columns == table.columns, "HTML round trip changed the table:\n" + html.text);
        const auto markdown = markup::WriteMarkdown(table, {header});
        const auto again = markup::ReadMarkdown(Bytes(markdown.text), options);
        Check(bool(again) && again.table.rows == table.rows, "Markdown round trip changed the table:\n" + markdown.text);
    }
}

void Rejections() {
    for (const auto* source : {"", "plain", "<p>x</p>", "<!-- <table> -->", "</table>", "<tr><td>x</td></tr>", "<table"}) Html(source, "!no_table");
    Html("<table></table>", "!empty_table");
    Html("<table><tr></tr></table>", "!empty_table");
    Html("<table><tr><td>a", "!truncated_table");
    Html("<table><tr><td>a</td", "!truncated_table");
    Html("<table><tr><td>a<!-- </table>", "!truncated_table");
    markup::ReadOptions third;
    third.tableIndex = 2;
    Html("<table></table><table></table>", "!table_not_found", third);
    Markdown("a|b\n-|-", "!table_not_found", third);
    Check(markup::ReadHtml(Bytes("<table></table><table></table>"), third).tablesFound == 2, "tables found with a failure");
    for (const auto* source : {"", "text", "a|b"}) Markdown(source, "!no_table");
    for (std::uint32_t e = 0; e <= static_cast<std::uint32_t>(Error::allocation_failed); ++e)
        Check(markup::ErrorCode(static_cast<Error>(e)) != "unknown" && markup::ErrorMessage(static_cast<Error>(e)) != "Unknown error.", "error text");
}
void LimitBoundaries() {
    const std::string html = "<table><tr><td>abc<td colspan=3>d<tr><td>e</table>", markdown = "abc|d|e|f\n-|-|-|-\ne|";
    const auto boundary = [&](auto member, std::uint64_t enough, Error error) {
        for (const auto& [read, source] : {std::pair<Read, const std::string&>{markup::ReadHtml, html}, {markup::ReadMarkdown, markdown}}) {
            markup::Limits limits;
            limits.*member = enough;
            Check(bool(read(Bytes(source), {}, limits)), "a limit rejects at its boundary: " + std::string(markup::ErrorCode(error)));
            limits.*member = enough - 1;
            Check(read(Bytes(source), {}, limits).error == error, "a limit is not applied: " + std::string(markup::ErrorCode(error)));
        }
    };
    boundary(&markup::Limits::maximumRows, 2, Error::row_limit);
    boundary(&markup::Limits::maximumColumns, 4, Error::column_limit);
    boundary(&markup::Limits::maximumCells, 8, Error::cell_limit);
    boundary(&markup::Limits::maximumCellBytes, 3, Error::cell_size_limit);
    boundary(&markup::Limits::maximumModelBytes, 8 * sizeof(markup::TableCell) + 7, Error::model_limit);
    for (const auto& [read, source] : {std::pair<Read, const std::string&>{markup::ReadHtml, html}, {markup::ReadMarkdown, markdown}}) {
        markup::Limits limits;
        limits.maximumSourceBytes = source.size();
        Check(bool(read(Bytes(source), {}, limits)), "source limit boundary");
        --limits.maximumSourceBytes;
        Check(read(Bytes(source), {}, limits).error == Error::source_limit, "source limit");
    }
    const auto nested = [](unsigned depth) {
        std::string s;
        for (unsigned i = 0; i < depth; ++i) s += "<table><tr><td>";
        for (unsigned i = 0; i < depth; ++i) s += "</table>";
        return s;
    };
    Check(bool(markup::ReadHtml(Bytes(nested(64)))), "64 nested tables");
    Html(nested(65), "!depth_limit");
    Check(bool(markup::ReadMarkdown(Bytes(std::string(64, '>') + "a|b\n" + std::string(64, '>') + "-|-"))), "64 block quotes");
    Markdown(std::string(65, '>'), "!depth_limit");
    // Expansion bombs fail before the work, hostile repetition stays linear.
    std::string bomb = "<table>";
    for (int i = 0; i < 17; ++i) bomb += "<td colspan=1000 rowspan=65534>" + std::string(1000, 'x');
    Html(bomb + "</table>", "!column_limit");
    bomb = "<table><tr><td colspan=1000 rowspan=0>" + std::string(100000, 'x');
    markup::Limits small;
    small.maximumModelBytes = 64 << 20;
    Is(Outcome(markup::ReadHtml, bomb + "</table>", {}, small), "!model_limit", "a repeated 100 kB cell");
}
void References() { // a reference label holds no unescaped bracket
    Markdown("[a]: x\n[b\\]]: y\n\n|h|\n|-|\n|[[a]] [b\\]] [a][] [c [a]]|", "h / [a] b] a [c a]");
}
void Linear() {
    const auto repeat = [](std::string_view s, std::size_t bytes) { std::string out; while (out.size() < bytes) out += s; return out; };
    const auto start = std::clock(); // processor time: independent of the load of the machine
    markup::Limits limits;
    limits.maximumCellBytes = 4 << 20;
    for (const auto* piece : {"[", "]", "![", "[a](", "[a](<b", "*a_ ", "a**b", "*a **b ", "`", "`a``", "<!--", "<?", "<!a", "<![CDATA[", "<a b='", "<a ", "&", "\\", "~a~~", "[a](b)", "[a]", "_*", "a_b*c "})
        for (const auto* prefix : {"a\\|b|c\n-|-\n", "[a]: b\n\na|b\n-|-\n"})
            Check(bool(markup::ReadMarkdown(Bytes(prefix + repeat(piece, 300'000)), {}, limits)), std::string("hostile cell of ") + piece);
    for (const auto* piece : {"<", "<!--", "<table>", "<b hidden>", "&", "</", "<script>", "<a b='", "<tr>", "<svg>", "<td>", "<td rowspan=0>", "<tr><td rowspan=0>", "--", "<table><td>"})
        (void)markup::ReadHtml(Bytes("<table><tr><td>" + repeat(piece, 1'000'000)));
    for (const auto* piece : {"> ", "- ", "a|b\n", "-|-\n", "a|b\n-|-\n\n", "<!--\n", "[a]: b\n", "```\n", "    \n", "|", "<table>\n", "1. a\n"})
        (void)markup::ReadMarkdown(Bytes(repeat(piece, 1'000'000)));
    Check(bool(markup::ReadMarkdown(Bytes("|a|\n|-|\n|" + repeat("<!a", 4'000'000) + "|\n"), {}, limits)), "unterminated declarations"); // quadratic: minutes
    const double spent = static_cast<double>(std::clock() - start) / CLOCKS_PER_SEC;
    Check(spent < 120, "hostile input is not handled in linear time");
}
void Sweeps(const registry::Registry& formats) {
    std::vector<std::pair<Read, std::string>> sources;
    for (const auto& sample : formats.samples())
        sources.push_back({sample.format == "html" ? markup::ReadHtml : markup::ReadMarkdown,
            std::string(reinterpret_cast<const char*>(sample.bytes.data()), sample.bytes.size())});
    sources.push_back({markup::ReadHtml, "<meta charset=utf-8><table><caption>c</caption><thead><tr><th colspan=2 hidden>a&amp;b<th>x</thead><tr><td rowspan=3>1<table><tr><td>n</table>"
        "<td><svg><text>q</text></svg><pre>\n p </pre><td style='white-space:pre-wrap'> k <tfoot><tr><td><select><option>z</select></table>"});
    sources.push_back({markup::ReadMarkdown, "> 1. a **b** | `c` \\| | ![d](e \"f\")\n>    --|:-:|-:\n>    [g][h] | <br> *i* _j_ ~~k~~ | &lt;\n\n[h]: l\n\n<table><tr><td>m</table>\n"});
    for (const auto& [read, source] : sources) {
        Check(bool(read(Bytes(source), {}, {})), "sweep source is not valid: " + source);
        const auto end = source.rfind("</table>");
        for (std::size_t cut = 0; cut < source.size(); ++cut) {
            const auto shown = Outcome(read, std::string_view(source).substr(0, cut));
            if (read == markup::ReadHtml && cut < end + 8) Check(shown[0] == '!', "a truncated HTML table was accepted");
        }
        Random random{4711};
        constexpr std::string_view tokens[] = {"<table>", "</table>", "<tr>", "<td>", "|", "\n", "\\", "`", "<!--", "&#", "<svg>", "<b hidden>", "\"", ">", "*", "[", "]("};
        for (unsigned n = 0; n < 6000; ++n) {
            auto changed = source;
            for (auto k = 1 + random.next(4); k; --k) {
                const auto at = random.next(static_cast<std::uint32_t>(changed.size()));
                switch (random.next(4)) {
                case 0: changed[at] = static_cast<char>(random.next(256)); break;
                case 1: changed.erase(at, 1 + random.next(8)); break;
                case 2: changed.insert(at, tokens[random.next(std::size(tokens))]); break;
                default: changed.insert(at, changed.substr(random.next(static_cast<std::uint32_t>(changed.size())), random.next(20))); break;
                }
                if (changed.empty()) changed = " ";
            }
            markup::ReadOptions options;
            options.tableIndex = random.next(3) / 2;
            options.hiddenContent = random.next(2);
            options.imageText = random.next(2);
            options.lineBreaksAsSpaces = random.next(2);
            options.spanFill = random.next(2) ? markup::SpanFill::blank : markup::SpanFill::repeat;
            const auto once = Outcome(read, changed, options);
            Check(once == Outcome(read, changed, options), "reading is not deterministic");
        }
    }
}
void Routes(const registry::Registry& own) {
    Check(own.formats().empty(), "the built-in formats are registered again");
    auto formats = own;
    formats.addFormat({"html", "HTML", "markup", {"html"}, "text/html", {}});
    formats.addFormat({"markdown", "Markdown", "markup", {"md"}, "text/markdown", {}});
    Check(formats.samples().size() == 2, "samples");
    for (const auto& sample : formats.samples())
        for (const auto* to : {"html", "markdown"}) {
            const auto result = formats.convert(sample.format, to, sample.bytes);
            Check(bool(result) && result.route == "decode:table:encode" && result.lossy, "sample route " + sample.format + " to " + to);
            Check(formats.convert(sample.format, to, sample.bytes).bytes == result.bytes, "route is not deterministic");
            const auto again = formats.convert(to, to, result.bytes);
            Check(bool(again) && again.bytes == result.bytes, "written table does not read back to itself");
        }
    const auto& html = formats.samples()[0].bytes;
    const auto convert = [&](std::string name, std::string value) {
        registry::Options options;
        options.set(std::move(name), std::move(value));
        return formats.convert("html", "markdown", html, options);
    };
    Is(std::string(reinterpret_cast<const char*>(convert("span_fill", "blank").bytes.data()), convert("span_fill", "blank").bytes.size()),
        "| Fruit | Count | Note |\n| --- | ---: | --- |\n| Apples & pears | 12 | fresh |\n| Plums | 3.5 |  |\n", "html sample");
    for (const auto& decoder : own.decoders())
        for (const auto& spec : decoder.options) {
            registry::Options options;
            options.set(spec.name, spec.defaultValue);
            const auto& source = formats.samples()[decoder.format == "html" ? 0 : 1].bytes;
            const auto by = formats.convert(decoder.format, "html", source, options);
            Check(bool(by) && by.bytes == formats.convert(decoder.format, "html", source).bytes, "default of " + spec.name);
            registry::Options wrong;
            wrong.set(spec.name, "bogus");
            Check(formats.convert(decoder.format, "html", source, wrong).failure->code == "invalid_options", "bad value of " + spec.name);
        }
    for (const auto* name : {"header_row", "unknown"}) Check(convert(name, "maybe").failure->code == "invalid_options", "bad encoder option");
    Check(convert("table_index", "7").failure->message.find("Tables found: 1.") != std::string::npos, "table count in the message");
    const std::string none = "<p>x</p>";
    Check(formats.convert("html", "markdown", Bytes(none)).failure->code == "no_table", "a page without a table");
    registry::Limits limits;
    limits.maximumItems = 2;
    Check(formats.convert("html", "markdown", html, {}, limits).failure->code == "row_limit", "registry item limit");
    limits = {};
    limits.maximumModelBytes = 64;
    Check(formats.convert("html", "markdown", html, {}, limits).failure->code == "model_limit", "registry model limit");
}
} // namespace
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(markup::revision).c_str()); return 0; }
    try {
        registry::Registry own;
        arken_fmt_tablemarkup_register(own);
        HtmlStructure(); HtmlSpans(); HtmlText(); Types(); Encodings();
        MarkdownTables(); MarkdownBlocks(); MarkdownInline();
        Writers(); RoundTrips(); Rejections(); LimitBoundaries(); References(); Linear(); Sweeps(own); Routes(own);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Table markup checks passed: %u\n", checks);
    return 0;
}
