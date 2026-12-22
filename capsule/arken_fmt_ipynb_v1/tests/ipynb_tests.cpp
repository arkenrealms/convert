#include "arken_fmt_ipynb_v1/ipynb.hpp"
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace {
namespace nb = arken::fmt::ipynb;
namespace doc = arken::document::v1;
namespace registry = arken::file_conversion::v1::registry;
using Kind = doc::BlockKind;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
void Equal(const std::string& got, const std::string& want, const std::string& what) {
    Check(got == want, what + "\n--- got\n" + got + "\n--- want\n" + want + "\n---");
}
std::span<const std::byte> Bytes(const std::string& s) { return std::as_bytes(std::span(s)); }
std::string Quote(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else if (c == '\r') out += "\\r";
        else {
            if (c == '"' || c == '\\') out.push_back('\\');
            out.push_back(c);
        }
    }
    return out + "\"";
}
std::string Book(const std::string& cells, const std::string& metadata = R"({"language_info":{"name":"python"}})") {
    return "{\"cells\":[" + cells + "],\"metadata\":" + metadata + ",\"nbformat\":4,\"nbformat_minor\":5}";
}
std::string Text(std::string_view source, const char* type = "markdown") {
    return std::string("{\"cell_type\":\"") + type + "\",\"metadata\":{},\"source\":" + Quote(source) + "}";
}
std::string Code(std::string_view source, const std::string& outputs = "") {
    return "{\"cell_type\":\"code\",\"execution_count\":null,\"metadata\":{},\"outputs\":[" + outputs + "],\"source\":" + Quote(source) + "}";
}
std::string Markdown(const std::string& book, bool outputs = true) {
    nb::Options options;
    options.includeOutputs = outputs;
    const auto result = nb::ToMarkdown(Bytes(book), options);
    Check(bool(result), "Markdown failed: " + std::string(nb::ErrorCode(result.error)));
    return result.text;
}
std::string Python(const std::string& code) {
    const auto result = nb::ToPython(Bytes(Book(Code(code))));
    Check(bool(result), "Python failed: " + std::string(nb::ErrorCode(result.error)));
    Check(result.text.starts_with("# %%\n"), "cell marker missing");
    return result.text.substr(5);
}
// Compact picture of a document: one line per block, *b bold, /i italic, @link.
std::string Show(const doc::Document& document) {
    std::string out;
    const auto runs = [&](const std::vector<doc::Run>& list) {
        for (const auto& run : list) {
            out += "[";
            if (run.bold) out += "*";
            if (run.italic) out += "/";
            out += run.text;
            if (!run.link.empty()) out += "@" + run.link;
            out += "]";
        }
    };
    for (const auto& block : document.blocks) {
        switch (block.kind) {
            case Kind::paragraph: out += "p"; break;
            case Kind::heading: out += "h" + std::to_string(block.level); break;
            case Kind::list_item: out += (block.ordered ? "o" : "u") + std::to_string(block.level); break;
            case Kind::table: out += "t"; break;
            case Kind::block_quote: out += "q"; break;
            case Kind::thematic_break: out += "hr"; break;
            case Kind::code_block: out += "c:" + block.language; break;
        }
        runs(block.runs);
        for (const auto& row : block.rows) {
            out += "{";
            for (const auto& cell : row) { runs(cell); out += "|"; }
            out += "}";
        }
        out += "\n";
    }
    return out;
}
nb::DocumentResult Document(const std::string& markdown) {
    auto result = nb::ToDocument(Bytes(Book(Text(markdown))));
    Check(bool(result), "document failed: " + std::string(nb::ErrorCode(result.error)) + "\n" + markdown);
    return result;
}
void Block(const std::string& markdown, const std::string& want) { Equal(Show(Document(markdown).document), want, "blocks of:\n" + markdown); }
nb::Error Fails(const std::string& text) {
    const auto a = nb::ToMarkdown(Bytes(text));
    const auto b = nb::ToDocument(Bytes(text));
    Check(a.error == b.error && a.text.empty() == !a && b.document.blocks.empty() == !b, "routes disagree");
    return a.error;
}

void MarkdownRoute() {
    const std::string outputs = R"({"name":"stdout","output_type":"stream","text":["a\n","b"]},{"name":"stdout","output_type":"stream","text":"c\n"},)"
        R"({"name":"stderr","output_type":"stream","text":"warn\n"},)"
        R"({"data":{"text/html":["<b>2</b>"],"text/plain":["2"],"application/json":{"a":[1,NaN]}},"execution_count":1,"metadata":{},"output_type":"execute_result"},)"
        R"({"data":{"image/png":"AAAA"},"metadata":{},"output_type":"display_data"},)"
        R"({"data":{"text/markdown":"**md**","text/plain":["<IPython.core.display.Markdown object>"]},"metadata":{},"output_type":"display_data"},)"
        R"({"data":{"text/latex":["$x$"],"text/plain":["<IPython.core.display.Latex object>"]},"metadata":{},"output_type":"display_data"},)"
        R"({"data":{"text/latex":["$y$"],"text/plain":["y"]},"metadata":{},"output_type":"display_data"},)"
        R"({"ename":"E","evalue":"v","output_type":"error","traceback":["\u001b[0;31mE\u001b[0m: v","\u001b]8;;http://x\u0007line\u001b]8;;\u001b\\ 2"]},)"
        R"({"ename":"Bare","evalue":"v","output_type":"error","traceback":[]})";
    const auto book = Book(Text("# T\n\nbody  \nx\n") + "," + Code("print(1)\n", outputs) + "," + Text("raw ``` text", "raw") + "," + Text(" \n"));
    const auto result = nb::ToMarkdown(Bytes(book));
    Equal(result.text, "# T\n\nbody  \nx\n\n```python\nprint(1)\n```\n\n```text\na\nbc\n```\n\n```text\nwarn\n```\n\n```text\n2\n```\n\n"
        "**md**\n\n$x$\n\n```text\ny\n```\n\n```text\nE: v\nline 2\n```\n\n```text\nBare: v\n```\n\n````text\nraw ``` text\n````\n", "markdown");
    const auto& c = result.counts;
    Check(c.cells == 4 && c.codeCells == 1 && c.markdownCells == 2 && c.rawCells == 1 && c.emptyCells == 1, "cell counts");
    Check(c.outputs == 10 && c.outputsWritten == 9 && c.outputsWithoutText == 1 && c.images == 1 && c.html == 1 && c.otherRepresentations == 2, "output counts");
    Check(c.ansiSequences == 4 && result.language == "python" && c.major == 4 && c.minor == 5, "other counts");
    Equal(Markdown(book, false), "# T\n\nbody  \nx\n\n```python\nprint(1)\n```\n\n````text\nraw ``` text\n````\n", "without outputs");
    nb::Options none;
    none.includeOutputs = false;
    Check(nb::ToMarkdown(Bytes(book), none).counts.outputsExcluded == 10, "excluded outputs not counted");

    // A fence left open must not swallow the next cell; one inside a list ends by itself.
    const auto open = nb::ToMarkdown(Bytes(Book(Text("~~~~\ncode") + "," + Text("- ```\n  x") + "," + Text("after"))));
    Equal(open.text, "~~~~\ncode\n~~~~\n\n- ```\n  x\n\nafter\n", "open fence");
    Check(open.counts.closedFences == 1, "closed fence not counted");
    // Text hygiene: CRLF and CR, surrogates, control characters, noncharacters.
    const auto odd = nb::ToMarkdown(Bytes(Book(R"({"cell_type":"markdown","metadata":{},"source":["a\r\nb\rc\u0000\u001b\b ","\ud83d\ude00\ud800x\udc00\uffff \/\"\\"]})")));
    Equal(odd.text, "a\nb\nc \xf0\x9f\x98\x80\xef\xbf\xbdx\xef\xbf\xbd\xef\xbf\xbd /\"\\\n", "text hygiene");
    Check(odd.counts.controlCharacters == 3 && odd.counts.replacedCharacters == 3, "hygiene counts");
    // Languages: kernelspec fallback, vscode cell override, unsafe names, unknown.
    const auto fence = [](const std::string& metadata, const std::string& cell = "{}") {
        const auto text = Markdown(Book("{\"cell_type\":\"code\",\"metadata\":" + cell + ",\"outputs\":[],\"source\":\"x\"}", metadata));
        return text.substr(3, text.find('\n') - 3);
    };
    Equal(fence(R"({"kernelspec":{"language":"julia","name":"julia-1.9"}})"), "julia", "kernelspec language");
    Equal(fence(R"({"kernelspec":{"name":"ir"}})"), "R", "kernel name");
    Equal(fence(R"({"language_info":{"name":"C++17"}})"), "C++17", "C++");
    Equal(fence(R"({"language_info":{"name":"a b`c"}})"), "", "unsafe language");
    Equal(fence("{}"), "", "no language");
    Equal(fence(R"({"language_info":{"name":"python"}})", R"({"vscode":{"languageId":"sql"}})"), "sql", "cell language");
    // Members in any order, escaped names, last duplicate wins, byte order mark.
    Equal(Markdown("\xef\xbb\xbf {\"nbformat\":4,\"metadata\":{},\"cells\":[],\"c\\u0065lls\":[" + Text("z") + "]} \n"), "z\n", "member order");
}

void OldVersions() {
    const std::string v3 = R"({"metadata":{"name":""},"nbformat":3,"nbformat_minor":0,"worksheets":[{"cells":[
        {"cell_type":"heading","level":3,"metadata":{},"source":["Two\n","lines"]},
        {"cell_type":"markdown","metadata":{},"source":"m"},
        {"cell_type":"code","input":["a = 1\n","a"],"language":"python","metadata":{},"outputs":[
          {"output_type":"pyout","prompt_number":1,"text":["1"],"html":["<i>1</i>"],"png":"AA","metadata":{}},
          {"output_type":"stream","stream":"stderr","text":["e\n"]},
          {"output_type":"pyerr","ename":"E","evalue":"v","traceback":["\u001b[31mE\u001b[0m","t"]},
          {"output_type":"display_data","svg":["<svg/>"],"metadata":{}}],"prompt_number":1}]},
       {"cells":[{"cell_type":"html","source":["<b>h</b>"]},{"cell_type":"code","input":["x","y"],"outputs":[]},{"cell_type":"code","outputs":[]}]}]})";
    const auto result = nb::ToMarkdown(Bytes(v3));
    Equal(result.text, "### Two lines\n\nm\n\n```python\na = 1\na\n```\n\n```text\n1\n```\n\n```text\ne\n```\n\n```text\nE\nt\n```\n\n<b>h</b>\n\n"
        "```python\nx\ny\n```\n", "nbformat 3");
    Check(result.counts.major == 3 && result.counts.images == 2 && result.counts.html == 1 && result.counts.cells == 6 && result.counts.emptyCells == 1, "nbformat 3 counts");
    const std::string v2 = R"({"metadata":{},"nbformat":2,"worksheets":[{"cells":[{"cell_type":"code","input":["x","y"],"language":"python","outputs":[{"output_type":"stream","text":["1","2"]}]},{"cell_type":"markdown","source":["a","b"]}]}]})";
    Equal(Markdown(v2), "```python\nx\ny\n```\n\n```text\n1\n2\n```\n\na\nb\n", "nbformat 2");
}

void PythonRoute() {
    const auto book = Book(Text("# T\n\ntext") + "," + Code("%matplotlib inline\nx = 1\n\n", R"({"name":"stdout","output_type":"stream","text":"1"})") + "," + Text("r", "raw") + "," + Code("") );
    const auto result = nb::ToPython(Bytes(book));
    Equal(result.text, "# %% [markdown]\n# # T\n#\n# text\n\n# %%\n# %matplotlib inline\nx = 1\n\n# %% [raw]\n# r\n", "percent format");
    Check(result.counts.magicLines == 1 && result.counts.outputsExcluded == 1 && result.counts.emptyCells == 1, "Python counts");
    const auto same = [](const std::string& code) { Equal(Python(code), code + "\n", "plain Python changed"); };
    same("x = '''\n%not magic\n!nor this\n'''\ny = (5\n  % 3)\nz = 7 \\\n  % 2");
    same("a = \"%\" % b\nif a == '!': pass\nc != d\ne %= 2\nf = 'don\\'t' # what?\n\"\"\"a \\\"\"\" b?\n\"\"\"\ng = {'q': 1,\n!r: 2}");
    same("def f(x=1, *, y: int = 2) -> str:\n    # %time comment\n    return f\"{x!r:>{y}}\"\nlambda: 0");
    same("s = r'\\\\'\nt = 1");
    Equal(Python("!pip install a \\\n  b\nfiles = !ls\nt = %timeit -o f()\nf?\n?g\nnp.array??\nx = 1"),
        "# !pip install a \\\n#   b\n# files = !ls\n# t = %timeit -o f()\n# f?\n# ?g\n# np.array??\nx = 1\n", "magics");
    Equal(Python("if a:\n    # note\n    !ls\nelse:\n    b()\n    %cd x\n  "), "if a:\n    # note\n    pass  # !ls\nelse:\n    b()\n    # %cd x\n", "indented magics");
    Equal(Python("%%time\nx = 1\n!ls"), "# %%time\nx = 1\n# !ls\n", "%%time");
    Equal(Python("%%time"), "# %%time\n", "lone cell magic");
    Equal(Python("%%bash\nls\n\npwd"), "# %%bash\n# ls\n#\n# pwd\n", "%%bash");
    Equal(Python("x = 1\n# %% not a cell"), "x = 1\n# %% not a cell\n", "embedded marker");
    Check(nb::ToPython(Bytes(Book(Code("# %% a\n#%%\n#%%time")))).counts.cellMarkers == 2, "embedded markers not counted");
    Check(nb::ToPython(Bytes(Book(Code("x"), R"({"language_info":{"name":"julia"}})"))).error == nb::Error::unsupported_language, "Julia became Python");
    const auto mixed = nb::ToPython(Bytes(Book(R"({"cell_type":"code","metadata":{"vscode":{"languageId":"sql"}},"outputs":[],"source":"select 1"})")));
    Equal(mixed.text, "# %%\n# select 1\n", "foreign cell");
    Check(mixed.counts.foreignCodeCells == 1, "foreign cell not counted");
}

void Blocks() {
    Block("# One #\n## Two\n####### no\n#no\nSet\n===\nsub\n---", "h1[One]\nh2[Two]\nh1[####### no #no Set]\nh2[sub]\n");
    Block("a\nb  \nc\\\nd\n\ne", "p[a b\nc\nd]\np[e]\n");
    Block("**b** *i* ***bi*** __b__ _i_ snake_case_x 2 * 3 * 4", "p[*b][ ][/i][ ][*/bi][ ][*b][ ][/i][ snake_case_x 2 * 3 * 4]\n");
    Block("*a **b** c* **open *x*", "p[/a ][*/b][/ c][ **open ][/x]\n");
    Block("[t](http://a.b/c_(d) \"T\") <https://x.y> <me@x.y> [bad] [**b** c](<u v>)",
        "p[t@http://a.b/c_(d)][ ][https://x.y@https://x.y][ ][me@x.y@mailto:me@x.y][ [bad] ][*b@u v][ c@u v]\n");
    Block("![alt](i.png) [![badge](b.svg)](http://l) [r][Ref] [ref] ![x][ref]\n\n[ref]: http://r 'title'\n[^1]: note",
        "p[alt ][badge@http://l][ ][r@http://r][ ][ref@http://r][ x]\np[[^1]: note]\n");
    Block("`a_b_c` ``x`y`` `open \\*esc\\* &lt;&#65;&#x42;&amp;&#0;&bad;", "p[a_b_c x`y `open *esc* <AB&&#0;&bad;]\n");
    Block("$a_b$ and $$c_*d*$$ costs $5 and $6 *i*\n\n\\begin{align}\nx_1 *y*\n\\end{align}", "p[$a_b$ and $$c_*d*$$ costs $5 and $6 ][/i]\np[\\begin{align}\nx_1 *y*\n\\end{align}]\n");
    Block("- a\n- b\n  - c\n    more\n\n    para\n1. x\n2. y\n\nz", "u0[a]\nu0[b]\nu1[c more]\np[para]\no0[x]\no0[y]\np[z]\n");
    Block("* a\n\n      code\n* b\nlazy\n- - n", "u0[a]\nc:[code]\nu0[b lazy]\nu1[n]\n");
    Block("```python title\nx\n  y\n\n```\n~~~\n```\n~~~\n- ```sh\n  ls\n  ```\n\n    a\n\n    b\nend",
        "c:python[x\n  y\n]\nc:[```]\nc:sh[ls]\np[a]\np[b end]\n");
    Block("```\n\tx\n", "c:[\tx\n]\n");
    Block("    a\n\n      b\n\nc", "c:[a\n\n  b]\np[c]\n");
    Block("> q *i*\nlazy\n>\n> - l\n>> n\n\nout", "q[q ][/i][ lazy]\nu0[l]\nq[n]\np[out]\n");
    Block("a\n***\n_ _ _\nb", "p[a]\nhr\nhr\np[b]\n");
    Block("|a|**b**|\n|---|:-:|\n|1|x \\| y|\n|2|\n|3|4|5|\nend", "t{[a]|[*b]|}{[1]|[x | y]|}{[2]||}{[3]|[4][ | ][5]|}\np[end]\n");
    Block("a | b\nnot a rule", "p[a | b not a rule]\n");
    Block("<div>\n *x*\n</div>\n\n<b>t</b><br>u", "p[<div>\n *x*\n</div>]\np[<b>t</b>\nu]\n");
    auto counted = Document("3. a\n4. b\n9. c\n\n![x](y) <i>z</i> [d][d]\n\n<p>q\n\n[d]: u").counts;
    Check(counted.listStarts == 2 && counted.inlineImages == 1 && counted.htmlTags == 2 && counted.htmlBlocks == 1 && counted.linkDefinitions == 1, "document counts");
    Check(Document(std::string(256 * 1024 + 1, 'a')).counts.plainParagraphs == 1 && Document(std::string(256 * 1024, 'a')).counts.plainParagraphs == 0, "inline limit");
    std::string quotes(12, '>');
    Block(quotes + "x", "q[>>>>x]\n");

    const auto whole = nb::ToDocument(Bytes(Book(Text("# T") + "," + Code("\nx = 1\n", R"({"name":"stdout","output_type":"stream","text":"1\n"},{"data":{"text/markdown":"*m*"},"metadata":{},"output_type":"display_data"})") + "," + Text("r", "raw"))));
    Equal(Show(whole.document), "h1[T]\nc:python[x = 1]\nc:text[1]\np[/m]\nc:text[r]\n", "whole notebook");
}

void Rejections() {
    using nb::Error;
    Check(Fails("") == Error::truncated && Fails("  ") == Error::truncated && Fails("[1]") == Error::not_notebook && Fails("{}") == Error::not_notebook, "not a notebook");
    Check(Fails(R"({"nbformat":5,"cells":[]})") == Error::unsupported_version && Fails(R"({"nbformat":1,"cells":[]})") == Error::unsupported_version, "version");
    Check(Fails(R"({"nbformat":"4","cells":[]})") == Error::invalid_notebook && Fails(R"({"nbformat":4.5,"cells":[]})") == Error::invalid_notebook, "version type");
    Check(Fails(R"({"nbformat":4})") == Error::invalid_notebook && Fails(R"({"nbformat":4,"worksheets":[]})") == Error::invalid_notebook
        && Fails(R"({"nbformat":3,"cells":[]})") == Error::invalid_notebook && Fails(R"({"nbformat":4,"cells":[1]})") == Error::invalid_notebook, "missing cells");
    Check(Fails(Book(Text("x", "slide"))) == Error::unsupported_cell && Fails(Book(Text("x", "heading"))) == Error::unsupported_cell, "cell type");
    Check(Fails(Book(R"({"cell_type":"raw"})")) == Error::invalid_notebook && Fails(Book(R"({"source":"x"})")) == Error::invalid_notebook
        && Fails(Book(R"({"cell_type":"raw","source":5})")) == Error::invalid_notebook && Fails(Book(R"({"cell_type":"raw","source":["a",1]})")) == Error::invalid_notebook, "cell source");
    Check(Fails(Book(Code("x", R"({"output_type":"stream"})"))) == Error::invalid_notebook && Fails(Book(Code("x", R"({"output_type":"display_data"})"))) == Error::invalid_notebook
        && Fails(Book(Code("x", "7"))) == Error::invalid_notebook, "outputs");
    const auto unknown = nb::ToMarkdown(Bytes(Book(Code("x", R"({"output_type":"future"})"))));
    Check(unknown && unknown.counts.unknownOutputs == 1, "unknown output not counted");
    Check(Fails(Book("")) == Error::empty_notebook && Fails(Book(Code(""))) == Error::empty_notebook && nb::ToPython(Bytes(Book(""))).error == Error::empty_notebook, "empty");
    const auto wrapped = [](const std::string& value) { return "{\"x\":" + value + "," + Book(Text("t")).substr(1); };
    for (const char* good : {"0", "-0.5e+10", "1E5", "true", "null", "[]", "{}", "[1,[2,{}]]", "NaN", "-Infinity", "\"\\u00e9\\n\""})
        Check(Fails(wrapped(good)) == Error::none, std::string("valid JSON rejected: ") + good);
    for (const char* bad : {"01", "+1", ".5", "1.", "1e", "tru", "'a'", "[1,]", "{\"a\":1,}", "{\"a\" 1}", "{1:2}", "\"\\x\"", "\"\\u12g4\"", "\"\t\"", "[1 2]", "[}", "-", "undefined", ""})
        Check(Fails(wrapped(bad)) == Error::malformed_json, std::string("invalid JSON accepted: ") + bad);
    Check(Fails(Book(Text("t")) + "x") == Error::malformed_json && Fails(Book(Text("t")) + "{}") == Error::malformed_json, "trailing data accepted");
    Check(Fails("<<<<<<< HEAD\n" + Book(Text("t"))) == Error::malformed_json, "merge conflict accepted");
    for (const char* bad : {"\xff", "\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe2\x28\xa1", "\x80", "\xf0\x80\x80\x80"})
        Check(Fails(wrapped("\"" + std::string(bad) + "\"")) == Error::invalid_encoding, "invalid UTF-8 accepted");
}

void LimitBoundaries() {
    using nb::Error;
    const auto book = Book(Text("ab") + "," + Code("cd", R"({"name":"stdout","output_type":"stream","text":"e"},{"name":"stderr","output_type":"stream","text":"f"})"));
    nb::Limits limits;
    const auto size = nb::ToMarkdown(Bytes(book)).text.size();
    limits.maximumOutputBytes = size;
    Check(bool(nb::ToMarkdown(Bytes(book), {}, limits)), "output limit too tight");
    limits.maximumOutputBytes = size - 1;
    Check(nb::ToMarkdown(Bytes(book), {}, limits).error == Error::output_limit, "output limit ignored");
    limits = {};
    limits.maximumOutputBytes = nb::ToPython(Bytes(book)).text.size() - 1;
    Check(nb::ToPython(Bytes(book), limits).error == Error::output_limit, "Python output limit ignored");
    limits = {};
    limits.maximumSourceBytes = book.size();
    Check(bool(nb::ToMarkdown(Bytes(book), {}, limits)), "source limit too tight");
    limits.maximumSourceBytes = book.size() - 1;
    Check(nb::ToMarkdown(Bytes(book), {}, limits).error == Error::source_limit, "source limit ignored");
    limits = {};
    limits.maximumModelBytes = 6;
    Check(bool(nb::ToMarkdown(Bytes(book), {}, limits)), "model limit too tight");
    Check(nb::ToDocument(Bytes(book), {}, limits).error == Error::model_limit, "document model limit ignored");
    limits.maximumModelBytes = 5;
    Check(nb::ToMarkdown(Bytes(book), {}, limits).error == Error::model_limit, "model limit ignored");
    limits = {};
    limits.maximumItems = 2;
    Check(bool(nb::ToMarkdown(Bytes(book), {}, limits)), "item limit too tight");
    Check(nb::ToDocument(Bytes(book), {}, limits).error == Error::item_limit, "block limit ignored");
    limits.maximumItems = 1;
    Check(nb::ToMarkdown(Bytes(book), {}, limits).error == Error::item_limit, "item limit ignored");
    // Depth: the notebook object itself is one level.
    const auto nested = [](std::size_t depth) { return "{\"x\":" + std::string(depth, '[') + std::string(depth, ']') + "," + Book(Text("t")).substr(1); };
    Check(Fails(nested(255)) == Error::none && Fails(nested(256)) == Error::depth_limit && Fails(std::string(2'000'000, '[')) == Error::depth_limit, "depth limit");
}

// Every repeated construct must stay linear and bounded; the test's time limit is the judge.
void Hostile() {
    for (const char* unit : {"*a", "_a_*", "[", "](", "[a](", "[a](b ", "[a](b[", "[a](b \"", "![", "![a](b)", "`a", "``a`", "$a ", "$$", "\\$", "\\begin{", "<a", "<", "&#", "**a*",
             "*a_", "- ", "> ", ">", "1. ", "a|", "|", "\n|", "```\n", "[a]: b\n", "[a][", "[a][b]", "\\", "* a\n\n", "  - a\n", "#", "= \n", "    a\n", "<div>\n", "x\n=\n", "\tx", "%", "'", "\"\"\"", "(\n", "%%", "?\n", "\\\n"}) {
        std::string text;
        while (text.size() < 200'000) text += unit;
        for (const auto& source : {text, "|" + text + "\n", "a\n" + text}) {
            const auto book = Book(Text(source) + "," + Code(source));
            const auto document = nb::ToDocument(Bytes(book));
            Check(bool(document) || document.error == nb::Error::model_limit, std::string("hostile text failed: ") + unit);
            Check(bool(nb::ToMarkdown(Bytes(book))) && bool(nb::ToPython(Bytes(book))), "hostile text failed");
        }
    }
    // A long link target copied into many runs, and a wide table with many short rows.
    std::string link = "[", table = "|", rule = "|";
    for (int i = 0; i < 50'000; ++i) link += "*a*b";
    link += "](" + std::string(50'000, 'u') + ")";
    Check(nb::ToDocument(Bytes(Book(Text(link)))).error == nb::Error::model_limit, "link amplification admitted");
    for (int i = 0; i < 1000; ++i) { table += "a|"; rule += "-|"; }
    table += "\n" + rule;
    for (int i = 0; i < 50'000; ++i) table += "\n|";
    Check(nb::ToDocument(Bytes(Book(Text(table)))).error == nb::Error::model_limit, "table amplification admitted");
}

void AddMarkdownTargets(registry::Registry& formats) {
    registry::FormatInfo info; // stands in for the built-in owner of "markdown"
    info.id = "markdown"; info.name = "Markdown"; info.family = "document"; info.extensions = {"md"}; info.mediaType = "text/markdown";
    formats.addFormat(info);
    info.id = "picture"; info.name = "Test picture of the model"; info.extensions = {"picture"};
    formats.addFormat(info);
    registry::Encoder encoder;
    encoder.format = "picture"; encoder.model = "document";
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded result;
        const auto text = Show(registry::ModelAs<doc::Document>(model));
        const auto bytes = Bytes(text);
        result.bytes.assign(bytes.begin(), bytes.end());
        return result;
    };
    formats.addEncoder(std::move(encoder));
}

void Registry() {
    registry::Registry formats;
    arken_fmt_ipynb_register(formats);
    AddMarkdownTargets(formats);
    Check(formats.formatForFileName("My Book.IPYNB") == formats.format("ipynb") && formats.formatForFileName("a.py") == formats.format("py"), "format lookup");
    Check(formats.format("py")->mediaType == "text/x-python" && !formats.canConvert("py", "ipynb"), "py is write-only");
    Check(formats.samples().size() == 2, "samples");
    for (const auto& sample : formats.samples()) {
        Check(formats.format("ipynb")->sniff(sample.bytes), "sniff rejected its own sample");
        for (const char* target : {"markdown", "py", "picture"}) {
            const auto once = formats.convert("ipynb", target, sample.bytes), again = formats.convert("ipynb", target, sample.bytes);
            Check(bool(once) && once.bytes == again.bytes && once.report == again.report, sample.name + " to " + target);
            Check(once.route == (std::string(target) == "picture" ? "decode:document:encode" : "transcode"), "route");
        }
        registry::Options options;
        options.set("include_outputs", "false");
        for (const char* target : {"markdown", "picture"})
            Check(formats.convert("ipynb", target, sample.bytes, options).bytes.size() < formats.convert("ipynb", target, sample.bytes).bytes.size(), "include_outputs ignored");
        Check(formats.convert("ipynb", "py", sample.bytes, options).failure->code == "invalid_options", "py accepted include_outputs");
        options.set("include_outputs", "maybe");
        Check(formats.convert("ipynb", "markdown", sample.bytes, options).failure->code == "invalid_options", "bad option accepted");
    }
    const auto report = formats.convert("ipynb", "markdown", formats.samples()[0].bytes).report;
    bool image = false, version = false;
    for (const auto& [name, value] : report) {
        image = image || (name == "images_dropped" && value == "1");
        version = version || (name == "nbformat" && value == "4.5");
    }
    Check(image && version, "report");
    const std::string json = R"({"cells": 1})", array = R"(["nbformat", "cells"])";
    Check(!nb::Sniff(Bytes(json)) && !nb::Sniff(Bytes(array)) && !nb::Sniff({}), "sniff accepts other JSON");
}

void Sweeps() {
    registry::Registry formats;
    arken_fmt_ipynb_register(formats);
    std::uint32_t seed = 2026;
    const auto random = [&](std::size_t bound) {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<std::size_t>((seed >> 8) % bound);
    };
    std::vector<std::string> sources;
    for (const auto& sample : formats.samples()) sources.emplace_back(reinterpret_cast<const char*>(sample.bytes.data()), sample.bytes.size());
    sources.push_back(Book(Text("# H\n\n1. *a* **b** [l](u) `c`\n   - ![x](y)\n\n> q\n\n|a|b|\n|-|-|\n|1|2|\n\n```\nf\n```\n$x_1$ &amp; <br>\n\n[r]: u\n[r] <i>\n===") + ","
        + Code("%%time\nif x:\n    !ls\ny = %who\nz = '''\n%'''\nf?")));
    for (const auto& source : sources) {
        const auto body = source.substr(0, source.find_last_of('}') + 1);
        for (std::size_t cut = 0; cut < body.size(); ++cut) {
            const auto part = body.substr(0, cut);
            Check(Fails(part) == nb::Error::truncated, "prefix not reported as truncated");
            Check(!nb::ToPython(Bytes(part)), "prefix accepted");
        }
        static constexpr std::string_view interesting = "\"\\{}[]:,*_`#>|-$<&!%?'()\n\t \r\x1b\x80\xff" "0n";
        for (int round = 0; round < 6000; ++round) {
            auto bad = source;
            for (std::size_t edits = 1 + random(4); edits > 0; --edits) {
                const auto at = random(bad.size());
                switch (random(4)) {
                    case 0: bad[at] = static_cast<char>(random(256)); break;
                    case 1: bad[at] = interesting[random(interesting.size())]; break;
                    case 2: bad.erase(at, 1 + random(8)); break;
                    default: bad.insert(at, bad.substr(random(bad.size()), random(24)));
                }
                if (bad.empty()) bad = "{";
            }
            const auto a = nb::ToMarkdown(Bytes(bad)), b = nb::ToPython(Bytes(bad));
            const auto c = nb::ToDocument(Bytes(bad));
            Check(a.text.empty() == !a && b.text.empty() == !b && c.document.blocks.empty() == !c, "mutation gave a partial result");
            ++checks;
        }
    }
}
// Found in independent review.
void ReviewRegressions() {
    const auto piece = [](const std::string& text, const char* name = "stdout") {
        return std::string(R"({"output_type":"stream","name":")") + name + R"(","text":")" + text + "\"}";
    };
    const auto image = std::string(R"({"output_type":"display_data","metadata":{},"data":{"image/png":"AA=="}})");
    const auto lone = Book(Code("x", piece("a") + "," + piece("\\n") + "," + piece("b")));
    Equal(Markdown(lone), "```python\nx\n```\n\n```text\na\nb\n```\n", "a lone line break between stream pieces");
    const auto counted = nb::ToMarkdown(Bytes(lone)).counts;
    Check(counted.outputsWritten == 3 && counted.outputsWithoutText == 0, "stream pieces miscounted");
    Equal(Markdown(Book(Code("x", piece("  ") + "," + piece("b")))), "```python\nx\n```\n\n```text\n  b\n```\n", "indentation in its own piece");
    Equal(Markdown(Book(Code("x", piece("a\\u001b[3") + "," + piece("1mb\\r") + "," + piece("\\nc")))),
        "```python\nx\n```\n\n```text\nab\nc\n```\n", "an escape sequence and a line break split between pieces");
    Equal(Markdown(Book(Code("x", piece("a") + "," + image + "," + piece("b")))),
        "```python\nx\n```\n\n```text\na\n```\n\n```text\nb\n```\n", "streams around an image stay apart");
    const auto blank = nb::ToMarkdown(Bytes(Book(Code("x", piece(" ") + "," + piece("\\n") + "," + piece("e", "stderr"))))).counts;
    Check(blank.outputs == 3 && blank.outputsWithoutText == 2 && blank.outputsWritten == 1, "blank stream miscounted");
    Equal(Markdown(R"({"metadata":{},"nbformat":2,"worksheets":[{"cells":[{"cell_type":"code","input":["x"],"language":"python","outputs":[{"output_type":"stream","text":["1"]},{"output_type":"stream","text":["2"]}]}]}]})"),
        "```python\nx\n```\n\n```text\n1\n```\n\n```text\n2\n```\n", "version 2 stream pieces");
    Equal(Markdown(R"({"metadata":{},"nbformat":3,"nbformat_minor":0,"worksheets":[{"cells":[{"cell_type":"code","source":["x"],"language":"python","outputs":[]}]}]})"),
        "```python\nx\n```\n", "version 3 code under the version 4 name");
    Equal(Markdown(Book(Code("x", R"({"output_type":"error","ename":"A","ename":"B","evalue":"1","evalue":"2","traceback":[]})"))),
        "```python\nx\n```\n\n```text\nB: 2\n```\n", "duplicate error members");

    // A fence on a list item's own line closes inside the item or ends with it.
    const std::string listed = "1. ```\n   a\n   ```\n\n```\nb\n```";
    Equal(Markdown(Book(Text(listed))), listed + "\n", "fence in a list item");
    const std::string ended = "- ```\n  a\n\n```\nb\n```";
    Equal(Markdown(Book(Text(ended))), ended + "\n", "fence ended by its list item");
    Equal(Markdown(Book(Text("- ```\n  a\n  ```\n```\nb"))), "- ```\n  a\n  ```\n```\nb\n```\n", "open fence after a list item");

    // Commented text that starts with "%%" reads as a cell marker and is reported.
    Check(nb::ToPython(Bytes(Book(Text("a\n%% b\n%%") + "," + Text("%% c", "raw")))).counts.cellMarkers == 3, "commented markers not counted");
    Check(nb::ToPython(Bytes(Book(Code("%%bash\n# %% a")))).counts.cellMarkers == 0, "commented code miscounted");

    // The report shortens a language name between characters.
    registry::Registry target;
    arken_fmt_ipynb_register(target);
    std::string name(63, 'x');
    const auto book = Book(Code("x"), "{\"language_info\":{\"name\":\"" + name + "\xc3\xa9y\"}}");
    const auto encoded = target.transcoders()[0].run(Bytes(book), {}, {});
    Check(bool(encoded), "long language rejected");
    for (const auto& [key, value] : encoded.report)
        if (key == "language") Equal(value, name, "language cut inside a character");

    // Link definitions are part of the document model's budget.
    std::string many;
    for (int i = 0; i < 2000; ++i) many += "[" + std::to_string(i) + "]: b\n";
    nb::Limits limits;
    limits.maximumModelBytes = 100'000;
    Check(nb::ToDocument(Bytes(Book(Text(many + "\ntext"))), {}, limits).error == nb::Error::model_limit, "definitions outside the budget");
    Check(bool(nb::ToDocument(Bytes(Book(Text(many + "\ntext"))))), "definitions rejected");
}
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(nb::revision).c_str()); return 0; }
    try {
        MarkdownRoute();
        OldVersions();
        PythonRoute();
        Blocks();
        Rejections();
        LimitBoundaries();
        Hostile();
        Registry();
        ReviewRegressions();
        Sweeps();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Notebook format checks passed: %u\n", checks);
    return 0;
}
