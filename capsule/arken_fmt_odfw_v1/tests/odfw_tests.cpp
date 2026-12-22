#include "arken_fmt_odfw_v1/odfw.hpp"
#include "arken_document_extraction_v1/kit.hpp"
#include "arken_document_extraction_v1/text_documents.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>

namespace {
namespace odfw = arken::fmt::odfw;
namespace registry = arken::file_conversion::v1::registry;
namespace doc = arken::document::v1;
namespace tab = arken::document::v1::tabular;
namespace kit = arken::document::v1::kit;
using K = doc::BlockKind;
using C = tab::CellKind;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}

// ---- Models ----
doc::Run R(std::string text, bool bold = false, bool italic = false, std::string link = {}) { return {std::move(text), std::move(link), bold, italic}; }
doc::Block B(K kind, std::vector<doc::Run> runs, unsigned level = 0, bool ordered = false) {
    doc::Block block;
    block.kind = kind;
    block.level = static_cast<std::uint8_t>(level);
    block.ordered = ordered;
    block.runs = std::move(runs);
    return block;
}
doc::Block T(std::vector<doc::Row> rows) {
    doc::Block block;
    block.kind = K::table;
    block.rows = std::move(rows);
    return block;
}
std::string Dump(const std::vector<doc::Run>& runs) {
    std::string out;
    for (const auto& run : runs) out += std::string("{") + (run.bold ? "b" : "") + (run.italic ? "i" : "") + "|" + run.link + "|" + run.text + "}";
    return out;
}
std::string Dump(const doc::Document& document) {
    std::string out;
    for (const auto& block : document.blocks) {
        out += std::to_string(int(block.kind)) + "/" + std::to_string(block.level) + (block.ordered ? "o" : "") + " " + block.language + Dump(block.runs);
        for (const auto& row : block.rows) {
            out += "\n  [";
            for (const auto& cell : row) out += Dump(cell) + ",";
            out += "]";
        }
        out += "\n";
    }
    return out;
}
// What the built-in ODT reader returns for a written run list: equal neighbours merged, line
// breaks before the first and after the last visible text dropped, CR LF and CR as LF.
bool Admitted(const std::string& link) {
    for (const char* prefix : {"http:", "https:", "mailto:", "#", "../", "ftp:"})
        if (link.rfind(prefix, 0) == 0) return true;
    return false;
}
std::vector<doc::Run> Normal(const std::vector<doc::Run>& runs, bool code = false) {
    std::vector<doc::Run> out;
    bool visible = false, cr = false;
    for (const auto& run : runs)
        for (const char raw : run.text) {
            const char c = raw == '\r' ? '\n' : raw;
            const bool skip = raw == '\n' && cr;
            cr = raw == '\r';
            if (skip || (c == '\n' && !visible)) continue;
            visible = visible || (c != ' ' && c != '\t' && c != '\n');
            const auto link = code || !Admitted(run.link) ? std::string() : run.link;
            const bool bold = run.bold && !code, italic = run.italic && !code;
            if (out.empty() || out.back().bold != bold || out.back().italic != italic || out.back().link != link) out.push_back({"", link, bold, italic});
            out.back().text.push_back(c);
        }
    while (!out.empty()) {
        auto& text = out.back().text;
        while (!text.empty() && text.back() == '\n') text.pop_back();
        if (!text.empty()) break;
        out.pop_back();
    }
    if (!visible) out.clear();
    return out;
}
doc::Document Normal(const doc::Document& source) {
    doc::Document out;
    for (const auto& block : source.blocks) {
        if (block.kind == K::thematic_break) continue;
        doc::Block now;
        now.kind = block.kind == K::block_quote || block.kind == K::code_block ? K::paragraph : block.kind;
        if (now.kind == K::list_item) {
            now.level = block.level;
            now.ordered = block.ordered;
        }
        if (now.kind == K::heading) now.level = std::clamp<std::uint8_t>(block.level, 1, 6);
        if (block.kind == K::table) {
            std::size_t width = 0;
            for (const auto& row : block.rows) {
                doc::Row cells;
                for (const auto& cell : row) cells.push_back(Normal(cell));
                while (!cells.empty() && cells.back().empty()) cells.pop_back();
                width = std::max(width, cells.size());
                now.rows.push_back(std::move(cells));
            }
            while (!now.rows.empty() && now.rows.back().empty()) now.rows.pop_back();
            for (auto& row : now.rows) row.resize(width);
            if (now.rows.empty()) continue;
        } else {
            now.runs = Normal(block.runs, block.kind == K::code_block);
            if (now.runs.empty()) continue;
        }
        out.blocks.push_back(std::move(now));
    }
    return out;
}
doc::Document ReadOdt(const std::vector<std::byte>& bytes, const std::string& what) {
    doc::TextDocumentOptions options;
    options.extract.maximumSourceBytes = 64u << 20;
    options.extract.maximumTextBytes = 64u << 20;
    options.extract.zip = kit::ZipLimitsFor(64u << 20, 512u << 20);
    options.extract.xml = {256, 64, 256, 64u << 20, 20'000'000, 256u << 20};
    auto read = doc::ExtractTextDocument(doc::TextDocumentFormat::odt, bytes, options);
    Check(bool(read), what + ": the ODT reader rejects the output: " + std::string(doc::ErrorCode(read.error)));
    return std::move(read.document);
}
tab::ReadResult ReadOds(const std::vector<std::byte>& bytes, const std::string& what) {
    tab::ReadOptions options;
    options.maximumSourceBytes = 64u << 20;
    options.zip = kit::ZipLimitsFor(64u << 20, 512u << 20);
    options.xml = {256, 64, 256, 64u << 20, 20'000'000, 256u << 20};
    auto read = tab::ReadOds(bytes, options);
    Check(bool(read), what + ": the ODS reader rejects the output: " + std::string(tab::ErrorCode(read.error)));
    return read;
}
std::string Part(const std::vector<std::byte>& bytes, std::string_view name) {
    kit::ZipReader zip;
    Check(zip.Open(bytes, kit::ZipLimitsFor(64u << 20, 512u << 20)) == doc::Error::none, "package does not open");
    const auto* member = zip.Find(name);
    Check(member != nullptr, "missing member " + std::string(name));
    auto text = zip.ReadText(*member);
    Check(bool(text), "unreadable member " + std::string(name));
    return std::move(text.text);
}
bool Holds(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }
std::size_t Occurrences(const std::string& text, std::string_view part) {
    std::size_t count = 0;
    for (auto at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) ++count;
    return count;
}

// ---- Fixtures shared with the oracle script ----
doc::Document RichDocument() {
    doc::Document d;
    auto& b = d.blocks;
    b.push_back(B(K::heading, {R("Report & <Summary>")}, 1));
    b.push_back(B(K::paragraph, {R("Plain, "), R("bold", true), R(", "), R("italic", false, true), R(" and "), R("both", true, true), R(".")}));
    b.push_back(B(K::heading, {R("Unicode "), R("\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80", true)}, 2));
    b.push_back(B(K::paragraph, {R("See "), R("the ", false, false, "https://example.org/?a=1&b=\"2\""), R("site", true, false, "https://example.org/?a=1&b=\"2\""), R(" or "),
                                 R("mail", false, false, "mailto:a@example.org"), R(".")}));
    b.push_back(B(K::paragraph, {R("  two  leading, three   inner, trailing  "), R(" more\ttab \n after break ", true), R("end ")}));
    b.push_back(B(K::list_item, {R("first")}, 0, true));
    b.push_back(B(K::list_item, {R("second")}, 0, true));
    b.push_back(B(K::list_item, {R("nested bullet")}, 1, false));
    b.push_back(B(K::list_item, {R("deep number")}, 2, true));
    b.push_back(B(K::list_item, {R("nested number")}, 1, true));
    b.push_back(B(K::list_item, {R("third")}, 0, true));
    b.push_back(B(K::list_item, {R("bullet\nwith break")}, 0, false));
    b.push_back(B(K::paragraph, {R("Between lists.")}));
    b.push_back(B(K::list_item, {R("restarts")}, 0, true));
    b.push_back(T({{{R("Name")}, {R("Qty", true)}}, {{R("a b")}, {}}, {{}, {R("x\ny")}}}));
    b.push_back(B(K::block_quote, {R("Quoted "), R("words", false, true)}));
    b.push_back(B(K::thematic_break, {}));
    auto code = B(K::code_block, {R("int main() {\n    return  0;\n\n\t// done\n}\n")});
    code.language = "cpp";
    b.push_back(code);
    b.push_back(B(K::heading, {R("Level six")}, 6));
    b.push_back(B(K::list_item, {R("starts deep")}, 3, true));
    b.push_back(B(K::list_item, {R("then shallower")}, 1, true));
    b.push_back(B(K::list_item, {R("deepest")}, 8, false));
    return d;
}
tab::TableCell Cell(C kind, std::string value, std::string formatted = {}) { return {kind, std::move(value), std::move(formatted)}; }
tab::Table RichTable() {
    tab::Table t;
    t.columns = 5;
    const tab::TableCell none;
    t.rows = {
        {Cell(C::text, "text"), Cell(C::text, "number"), Cell(C::text, "boolean"), Cell(C::text, "moment"), Cell(C::text, "error")},
        {Cell(C::text, "a & <b> \"q\" 'r'"), Cell(C::number, "1234.50", "1,234.50 \xE2\x82\xAC"), Cell(C::boolean, "TRUE"), Cell(C::date, "2024-02-29"), Cell(C::error, "#DIV/0!")},
        {Cell(C::text, "  lead  two\ttab "), Cell(C::number, "-0.001"), Cell(C::boolean, "FALSE"), Cell(C::date, "2024-02-29T23:59:58"), none},
        {Cell(C::text, "line one\n\n line three\n"), Cell(C::number, "1E-3"), none, Cell(C::date, "1999-12-31T00:00:00.125"), none},
        {none, none, none, none, none},
        {Cell(C::text, "=1+1"), Cell(C::number, "12345678901234567890"), none, Cell(C::date, "07:08:09"), none},
        {Cell(C::text, "\xE6\x97\xA5\xE6\x9C\xAC"), Cell(C::number, ".5"), none, Cell(C::date, "125:00:00.500"), Cell(C::error, "#N/A")},
        {Cell(C::text, "007"), none, none, Cell(C::date, "1969-07-20", "July 20, 1969"), none},
    };
    return t;
}
std::string Dump(const tab::Table& table) {
    std::string out = std::to_string(table.columns) + "\n";
    for (const auto& row : table.rows) {
        for (const auto& cell : row) out += std::to_string(int(cell.kind)) + "<" + cell.value + "|" + cell.formatted + "> ";
        out += "\n";
    }
    return out;
}

// ---- Checks ----
void Documents() {
    const auto model = RichDocument();
    odfw::OdtOptions options;
    options.title = "A \"title\" & more";
    const auto written = odfw::WriteOdt(model, options);
    Check(bool(written), "ODT write failed");
    Check(odfw::WriteOdt(model, options).bytes == written.bytes, "ODT output is not deterministic");
    Check(written.report.links == 2 && !written.report.linksDropped && written.report.codeLanguagesDropped == 1 && !written.report.charactersReplaced
              && !written.report.raggedRows && !written.report.levelsAdjusted,
        "ODT report");
    const auto read = ReadOdt(written.bytes, "rich document");
    Check(Dump(read) == Dump(Normal(model)), "ODT round trip differs:\n" + Dump(read) + "---\n" + Dump(Normal(model)));
    Check(Dump(ReadOdt(odfw::WriteOdt(read).bytes, "second generation")) == Dump(read), "second generation differs");

    const auto content = Part(written.bytes, "content.xml");
    for (const std::string_view part : {
             "<text:h text:style-name=\"Heading_20_1\" text:outline-level=\"1\">Report &amp; &lt;Summary&gt;</text:h>",
             "Plain, <text:span text:style-name=\"T1\">bold</text:span>, <text:span text:style-name=\"T2\">italic</text:span> and <text:span text:style-name=\"T3\">both</text:span>.",
             "xlink:href=\"https://example.org/?a=1&amp;b=&quot;2&quot;\"",
             ">the <text:span text:style-name=\"T1\">site</text:span></text:a> or ",
             "<text:p text:style-name=\"Text_20_body\"><text:s text:c=\"2\"/>two <text:s/>leading, three <text:s text:c=\"2\"/>inner, trailing <text:s/>"
             "<text:span text:style-name=\"T1\"><text:s/>more<text:tab/>tab<text:s/><text:line-break/><text:s/>after break </text:span>end<text:s/></text:p>",
             "<text:p text:style-name=\"Quotations\">Quoted <text:span text:style-name=\"T2\">words</text:span></text:p>",
             "<text:p text:style-name=\"Horizontal_20_Line\"/>",
             "<text:p text:style-name=\"Preformatted_20_Text\">int main() {<text:line-break/><text:s text:c=\"4\"/>return <text:s/>0;<text:line-break/><text:line-break/><text:tab/>// done<text:line-break/>}</text:p>",
             "<table:table-header-rows><table:table-row>",
         })
        Check(Holds(content, part), "content.xml lacks " + std::string(part) + " in " + content);
    Check(Occurrences(content, "<text:list ") == Occurrences(content, "</text:list>") && Occurrences(content, "<text:list-item>") == Occurrences(content, "</text:list-item>"), "unbalanced lists");
    Check(!Holds(content, "PageBreak\"/>"), "page break without the option");

    // The package itself.
    const auto raw = kit::AsText(written.bytes);
    Check(raw.substr(30, 8) == "mimetype" && raw.substr(38, 39) == "application/vnd.oasis.opendocument.text" && raw.substr(77, 2) == "PK", "mimetype is not the first stored member");
    kit::ZipReader zip;
    Check(zip.Open(written.bytes) == doc::Error::none && zip.Members().size() == 5 && zip.Members()[0].method == 0, "member list");
    const auto manifest = Part(written.bytes, "META-INF/manifest.xml");
    for (const auto& member : zip.Members())
        Check(member.name == "mimetype" || member.name == "META-INF/manifest.xml" || Holds(manifest, "manifest:full-path=\"" + member.name + "\""), "member missing from the manifest");
    const auto meta = Part(written.bytes, "meta.xml");
    Check(Holds(meta, "<dc:title>A \"title\" &amp; more</dc:title>") && !Holds(meta, "date"), "meta.xml");
    for (const char* part : {"META-INF/manifest.xml", "content.xml", "styles.xml", "meta.xml"}) {
        kit::XmlTree tree;
        Check(tree.Parse(Part(written.bytes, part)) == doc::Error::none, std::string("not well formed: ") + part);
    }

    // Options.
    options = {};
    options.thematicBreak = odfw::ThematicBreak::page_break;
    options.pageSize = odfw::PageSize::letter;
    options.tableHeader = false;
    const auto other = odfw::WriteOdt(model, options);
    Check(bool(other), "ODT options");
    const auto otherContent = Part(other.bytes, "content.xml");
    Check(Holds(otherContent, "<text:p text:style-name=\"PageBreak\"/>") && !Holds(otherContent, "Horizontal_20_Line\"/>") && !Holds(otherContent, "table-header-rows"), "ODT option output");
    Check(Holds(Part(other.bytes, "styles.xml"), "fo:page-width=\"21.59cm\"") && !Holds(Part(other.bytes, "meta.xml"), "dc:title>"), "page size or title");
    Check(Dump(ReadOdt(other.bytes, "options")) == Dump(Normal(model)), "options changed the text");
}
void DocumentEdges() {
    const auto write = [](doc::Document d) { return odfw::WriteOdt(d); };
    const auto body = [](const odfw::OdtResult& r) {
        const auto content = Part(r.bytes, "content.xml");
        const auto from = content.find("<office:text>") + 13;
        return content.substr(from, content.find("</office:text>") - from);
    };
    const std::string p = "<text:p text:style-name=\"Text_20_body\">";
    Check(body(write({})) == "<text:p text:style-name=\"Text_20_body\"/>", "empty document");
    Check(ReadOdt(write({}).bytes, "empty").blocks.empty(), "empty document reads back");
    // White space at every position, also across runs.
    const std::vector<std::pair<std::vector<doc::Run>, std::string>> texts{
        {{R(" ")}, "<text:s/>"}, {{R("a ")}, "a<text:s/>"}, {{R("a"), R(" ", true), R("b")}, "a<text:span text:style-name=\"T1\"> </text:span>b"},
        {{R("a "), R(" b", true)}, "a <text:span text:style-name=\"T1\"><text:s/>b</text:span>"},
        {{R("a "), R("\nb", true)}, "a<text:s/><text:span text:style-name=\"T1\"><text:line-break/>b</text:span>"},
        {{R("a "), R("", true), R("b")}, "a b"}, {{R("a\r"), R("\nb")}, "a<text:line-break/>b"}, {{R("a\rb\r\nc\n\rd")}, "a<text:line-break/>b<text:line-break/>c<text:line-break/><text:line-break/>d"},
        {{R("a\t b")}, "a<text:tab/><text:s/>b"}, {{R("a \tb")}, "a<text:s/><text:tab/>b"},
        {{R("a" + std::string(2502, ' ') + "b")}, "a <text:s text:c=\"1000\"/><text:s text:c=\"1000\"/><text:s text:c=\"501\"/>b"},
        {{R("\xC2\xA0x\xE2\x80\xA8")}, "\xC2\xA0x\xE2\x80\xA8"},
    };
    for (const auto& [runs, expected] : texts) {
        const auto written = write({{B(K::paragraph, runs)}});
        Check(bool(written) && body(written) == p + expected + "</text:p>", "white space: " + body(written) + " instead of " + expected);
        Check(Dump(ReadOdt(written.bytes, "white space")) == Dump(Normal(doc::Document{{B(K::paragraph, runs)}})), "white space round trip: " + expected);
    }
    // Characters XML cannot carry, and invalid UTF-8.
    auto written = write({{B(K::paragraph, {R(std::string("a\x01\xFF\x00z", 5)), R("\xEF\xBF\xBF")})}});
    Check(body(written) == p + "a\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBDz\xEF\xBF\xBD</text:p>" && written.report.charactersReplaced == 4, "replacement characters");
    // Long text crosses the escaping pieces without splitting a character.
    std::string longText;
    for (int i = 0; i < 50'000; ++i) longText += i % 3 ? "\xF0\x9F\x98\x80" : "&x";
    written = write({{B(K::paragraph, {R(longText)})}});
    Check(!written.report.charactersReplaced && ReadOdt(written.bytes, "long").blocks.at(0).runs.at(0).text == longText, "long text");
    // Links.
    const std::vector<std::pair<std::string, bool>> links{{"http://a", true}, {"HTTPS://a", true}, {"#mark", true}, {"../b.odt", true}, {"dir/a:b", true}, {"tel:+1", true},
        {"javascript:alert(1)", false}, {"JaVaScRiPt:x", false}, {"java\nscript:x", false}, {" javascript:x", false}, {"file:///etc/passwd", false}, {"data:text/html,x", false},
        {"vnd.sun.star.script:x?language=Basic", false}, {"macro:///a.b.c", false}, {"//host/share", false}, {"\\\\host\\share", false}, {"/\\host", false}, {"http://a\xFF", false}};
    for (const auto& [link, admitted] : links) {
        written = write({{B(K::paragraph, {R("t", false, false, link), R("u", true, false, link)})}});
        Check(bool(written) && written.report.links == (admitted ? 1u : 0u) && written.report.linksDropped == (admitted ? 0u : 1u)
                  && Holds(body(written), "<text:a ") == admitted && Holds(body(written), "t<text:span text:style-name=\"T1\">u</text:span>"),
            "link policy: " + link);
    }
    // Lists: every order of three levels and both kinds stays balanced and reads back.
    std::uint32_t seed = 7;
    for (int round = 0; round < 300; ++round) {
        doc::Document d;
        for (int i = 0; i < 12; ++i) {
            seed = seed * 1664525u + 1013904223u;
            const auto pick = seed >> 16;
            if (pick % 11 == 0) d.blocks.push_back(B(K::paragraph, {R("p" + std::to_string(i))}));
            else d.blocks.push_back(B(K::list_item, {R("i" + std::to_string(i))}, pick / 11 % 9, pick / 99 % 2));
        }
        Check(Dump(ReadOdt(write(d).bytes, "lists")) == Dump(d), "list structure changed:\n" + Dump(d));
    }
    Check(body(write({{B(K::list_item, {}, 0, true)}})) == "<text:list text:style-name=\"Numbering_20_1\"><text:list-item><text:p text:style-name=\"List_20_Contents\"></text:p></text:list-item></text:list>", "empty item");
    // Levels outside the model's range.
    written = write({{B(K::heading, {R("h")}, 0), B(K::heading, {R("h")}, 9), B(K::list_item, {R("i")}, 200, true)}});
    Check(written.report.levelsAdjusted == 3 && ReadOdt(written.bytes, "levels").blocks.back().level == 8, "levels");
    // Tables: ragged, empty, single row.
    written = write({{T({{{R("a")}, {R("b")}, {R("c")}}, {}, {{R("d")}}}), T({}), T({{}, {}}), T({{{R("only")}}})}});
    Check(written.report.raggedRows == 2 && written.report.emptyTablesDropped == 2 && Occurrences(body(written), "<table:table-cell ") == 10
              && Occurrences(body(written), "table-header-rows>") == 2 && Holds(body(written), "table:name=\"Table2\""),
        "tables");
    Check(ReadOdt(written.bytes, "tables").blocks.size() == 2, "tables read back");
    Check(body(write({{T({})}})) == "<text:p text:style-name=\"Text_20_body\"/>", "only an empty table");
    // Code: only the last line end is a terminator.
    Check(body(write({{B(K::code_block, {R("a\n\n"), R("")})}})) == "<text:p text:style-name=\"Preformatted_20_Text\">a<text:line-break/></text:p>", "code terminator");
    Check(body(write({{B(K::code_block, {R("a\r\n", true, false, "http://x")})}})) == "<text:p text:style-name=\"Preformatted_20_Text\">a</text:p>", "code CR LF");
    for (const auto& runs : std::vector<std::vector<doc::Run>>{{R("a\r"), R(""), R("\n"), R("")}, {R("a\r")}, {R("a"), R("\r\n")}, {R("a"), R("\n")}})
        Check(body(write({{B(K::code_block, runs)}})) == "<text:p text:style-name=\"Preformatted_20_Text\">a</text:p>", "code line end across runs: " + Dump(runs));
    Check(body(write({{B(K::code_block, {R("a\r"), R("\r"), R("\n")})}})) == "<text:p text:style-name=\"Preformatted_20_Text\">a<text:line-break/></text:p>", "code CR before a split CR LF");
    Check(body(write({{B(K::code_block, {R("\n")})}})) == "<text:p text:style-name=\"Preformatted_20_Text\"></text:p>", "code of one line end");
    auto unknown = B(K::paragraph, {R("x")});
    unknown.kind = static_cast<K>(99);
    const auto failed = write({{B(K::paragraph, {R("kept")}), unknown}});
    Check(failed.error == odfw::Error::invalid_model && failed.bytes.empty(), "unknown block kind");
}
void Tables() {
    const auto model = RichTable();
    const auto written = odfw::WriteOds(model);
    Check(bool(written) && odfw::WriteOds(model).bytes == written.bytes, "ODS write");
    const auto& r = written.report;
    Check(r.rows == 8 && r.columns == 5 && r.errorCells == 2 && r.numbersBeyondDouble == 1 && !r.numbersAsText && !r.datesAsText && !r.booleansAsText && !r.displayTextDropped && !r.raggedRows
              && !r.sheetNameAdjusted, "ODS report");
    const auto read = ReadOds(written.bytes, "rich table");
    Check(read.table.rows == model.rows && read.table.columns == model.columns, "ODS round trip differs:\n" + Dump(read.table) + "---\n" + Dump(model));
    Check(read.report.formulas == 0 && read.report.trimmedRepeatedCells == 0 && read.report.sheets.size() == 1 && read.report.sheets[0].name == "Sheet1", "ODS read report");
    const auto content = Part(written.bytes, "content.xml");
    for (const std::string_view part : {"office:value-type=\"float\" office:value=\"1234.50\"><text:p>1,234.50 \xE2\x82\xAC</text:p>", "office:boolean-value=\"true\"><text:p>TRUE</text:p>",
             "office:value-type=\"date\" office:date-value=\"2024-02-29T23:59:58\"", "office:value-type=\"time\" office:time-value=\"PT125H00M00.500S\"",
             "<text:p>line one</text:p><text:p></text:p><text:p><text:s/>line three</text:p><text:p></text:p>", "calcext:value-type=\"error\"><text:p>#DIV/0!</text:p>",
             "<text:p>=1+1</text:p>", "<text:p><text:s text:c=\"2\"/>lead <text:s/>two<text:tab/>tab<text:s/></text:p>"})
        Check(Holds(content, part), "ODS content lacks " + std::string(part));
    Check(!Holds(content, "formula") && !Holds(content, "table-cell table:number-columns-repeated"), "formula or cell padding written");
    Check(Occurrences(content, "<table:table-cell") == 40, "cell count");
    const auto raw = kit::AsText(written.bytes);
    Check(raw.substr(38, 46) == "application/vnd.oasis.opendocument.spreadsheet" && raw.substr(84, 2) == "PK", "ODS mimetype");

    // One cell each: what is written and what is counted.
    struct Case {
        tab::TableCell cell, expected;
        std::uint64_t odfw::OdsReport::*counter;
    };
    using Report = odfw::OdsReport;
    const auto text = [](std::string value) { return Cell(C::text, std::move(value)); };
    const std::vector<Case> cases{
        {Cell(C::number, "+5"), Cell(C::number, "5"), nullptr}, {Cell(C::number, "5."), Cell(C::number, "5."), nullptr}, {Cell(C::number, "-0"), Cell(C::number, "-0"), nullptr},
        {Cell(C::number, "4.9E-324"), Cell(C::number, "4.9E-324"), nullptr}, {Cell(C::number, "1.7976931348623157e308"), Cell(C::number, "1.7976931348623157e308"), nullptr},
        {Cell(C::number, "0.10000000000000001"), Cell(C::number, "0.10000000000000001"), nullptr}, {Cell(C::number, "0e999999"), Cell(C::number, "0e999999"), nullptr},
        {Cell(C::number, "100000000000000000000000"), Cell(C::number, "100000000000000000000000"), nullptr},
        {Cell(C::number, "0.123456789012345678"), Cell(C::number, "0.123456789012345678"), &Report::numbersBeyondDouble},
        {Cell(C::number, "1e999"), text("1e999"), &Report::numbersAsText}, {Cell(C::number, "1e-999"), text("1e-999"), &Report::numbersAsText},
        {Cell(C::number, "9" + std::string(400, '0')), text("9" + std::string(400, '0')), &Report::numbersAsText},
        {Cell(C::number, "NaN"), text("NaN"), &Report::numbersAsText}, {Cell(C::number, "0x10"), text("0x10"), &Report::numbersAsText}, {Cell(C::number, "1 "), text("1 "), &Report::numbersAsText},
        {Cell(C::number, "1,5"), text("1,5"), &Report::numbersAsText}, {Cell(C::number, "."), text("."), &Report::numbersAsText}, {Cell(C::number, "-"), text("-"), &Report::numbersAsText},
        {Cell(C::number, "+-1"), text("+-1"), &Report::numbersAsText}, {Cell(C::number, "1e"), text("1e"), &Report::numbersAsText}, {Cell(C::number, ""), {}, &Report::numbersAsText},
        {Cell(C::boolean, "true"), Cell(C::boolean, "TRUE"), nullptr}, {Cell(C::boolean, "FALSE", "0"), Cell(C::boolean, "FALSE"), &Report::displayTextDropped},
        {Cell(C::boolean, "TRUE", "WAHR"), Cell(C::boolean, "TRUE", "WAHR"), nullptr}, {Cell(C::boolean, "yes"), text("yes"), &Report::booleansAsText},
        {Cell(C::date, "2020-01-01", "43831"), Cell(C::date, "2020-01-01"), &Report::displayTextDropped}, {Cell(C::date, "2000-02-29"), Cell(C::date, "2000-02-29"), nullptr},
        {Cell(C::date, "1900-02-29"), text("1900-02-29"), &Report::datesAsText}, {Cell(C::date, "2023-02-29"), text("2023-02-29"), &Report::datesAsText},
        {Cell(C::date, "2023-13-01"), text("2023-13-01"), &Report::datesAsText}, {Cell(C::date, "2023-04-31"), text("2023-04-31"), &Report::datesAsText},
        {Cell(C::date, "0000-01-01"), text("0000-01-01"), &Report::datesAsText}, {Cell(C::date, "-0044-03-15"), Cell(C::date, "-0044-03-15"), nullptr},
        {Cell(C::date, "-0004-02-29"), Cell(C::date, "-0004-02-29"), nullptr}, {Cell(C::date, "-0001-02-29"), Cell(C::date, "-0001-02-29"), nullptr},
        {Cell(C::date, "-0003-02-29"), text("-0003-02-29"), &Report::datesAsText}, {Cell(C::date, "-0100-02-29"), text("-0100-02-29"), &Report::datesAsText},
        {Cell(C::date, "12024-01-01"), Cell(C::date, "12024-01-01"), nullptr}, {Cell(C::date, "2020-01-01T24:00:00"), text("2020-01-01T24:00:00"), &Report::datesAsText},
        {Cell(C::date, "2020-01-01T00:00:00Z"), text("2020-01-01T00:00:00Z"), &Report::datesAsText}, {Cell(C::date, "2020-01-01 00:00:00"), text("2020-01-01 00:00:00"), &Report::datesAsText},
        {Cell(C::date, "2020-01-01T10:20"), text("2020-01-01T10:20"), &Report::datesAsText}, {Cell(C::date, "2020-1-1"), text("2020-1-1"), &Report::datesAsText},
        {Cell(C::date, "10:60:00"), text("10:60:00"), &Report::datesAsText}, {Cell(C::date, "10:00:60"), text("10:00:60"), &Report::datesAsText}, {Cell(C::date, "1:00:00"), text("1:00:00"), &Report::datesAsText},
        {Cell(C::date, "10:00:00."), text("10:00:00."), &Report::datesAsText}, {Cell(C::date, "tomorrow"), text("tomorrow"), &Report::datesAsText}, {Cell(C::date, ""), {}, &Report::datesAsText},
        {Cell(C::date, "23:59:59.999"), Cell(C::date, "23:59:59.999"), nullptr}, {Cell(C::date, "2020-01-01T23:59:59.123456789"), Cell(C::date, "2020-01-01T23:59:59.123456789"), nullptr},
        {Cell(C::text, ""), {}, nullptr}, {Cell(C::text, "x", "shown"), text("x"), &Report::displayTextDropped}, {Cell(C::text, "a\rb\r\nc"), text("a\nb\nc"), nullptr},
        {Cell(C::error, "#REF!"), Cell(C::error, "#REF!"), &Report::errorCells}, {text(std::string("a\0b", 3)), text("a\xEF\xBF\xBD" "b"), &Report::charactersReplaced},
    };
    static constexpr std::uint64_t Report::*counters[] = {&Report::charactersReplaced, &Report::raggedRows, &Report::errorCells, &Report::numbersAsText, &Report::numbersBeyondDouble,
        &Report::booleansAsText, &Report::datesAsText, &Report::displayTextDropped};
    for (const auto& item : cases) {
        const auto one = odfw::WriteOds(tab::Table{{{item.cell}}, 1});
        const auto label = "cell " + item.cell.value;
        Check(bool(one), label);
        const auto back = ReadOds(one.bytes, label).table;
        if (item.expected.kind == C::empty) Check(back.rows.empty(), label + " should read as empty");
        else Check(back.rows.size() == 1 && back.rows[0].size() == 1 && back.rows[0][0] == item.expected, label + " reads as " + Dump(back));
        for (const auto counter : counters) Check(one.report.*counter == (counter == item.counter ? 1u : 0u), label + ": counters");
    }
    // Shape: empty, ragged and all-empty tables.
    Check(ReadOds(odfw::WriteOds({}).bytes, "empty").table.rows.empty(), "empty table");
    tab::Table ragged{{{Cell(C::text, "a")}, {Cell(C::text, "b"), Cell(C::text, "c"), Cell(C::text, "d")}, {}}, 2};
    const auto padded = odfw::WriteOds(ragged);
    Check(bool(padded) && padded.report.raggedRows == 2 && padded.report.columns == 3 && Occurrences(Part(padded.bytes, "content.xml"), "<table:table-cell") == 9, "ragged table");
    // Sheet names.
    odfw::OdsOptions options;
    for (const auto& [name, expected] : std::map<std::string, std::string>{{"Q1 & <Q2> \"x\"", "Q1 & <Q2> \"x\""}, {"a/b[1]:c", "a_b_1__c"}, {"'q'", "_q_"}, {"it's", "it's"}, {"\xE8\xA1\xA8", "\xE8\xA1\xA8"}}) {
        options.sheetName = name;
        const auto named = odfw::WriteOds(model, options);
        Check(bool(named) && named.report.sheetNameAdjusted == (name != expected) && ReadOds(named.bytes, "name").report.sheets.at(0).name == expected, "sheet name " + name);
    }
    for (const std::string& name : {std::string(), std::string("a\nb"), std::string("\xFF"), std::string(1025, 'a')}) {
        options.sheetName = name;
        Check(odfw::WriteOds(model, options).error == odfw::Error::invalid_options, "bad sheet name accepted");
    }
    options.sheetName = std::string(1024, 'a');
    Check(bool(odfw::WriteOds(model, options)), "longest sheet name");
    tab::Table unknown{{{Cell(static_cast<C>(77), "x")}}, 1};
    Check(odfw::WriteOds(unknown).error == odfw::Error::invalid_model, "unknown cell kind");
}
void LimitChecks() {
    const auto document = RichDocument();
    const auto table = RichTable();
    const auto odt = odfw::WriteOdt(document);
    const auto ods = odfw::WriteOds(table);
    odfw::Limits limits;
    const auto both = [&](odfw::Error text, odfw::Error sheet, const std::string& what) {
        const auto a = odfw::WriteOdt(document, {}, limits);
        const auto b = odfw::WriteOds(table, {}, limits);
        Check(a.error == text && a.bytes.empty() == (text != odfw::Error::none), what + " (ODT): " + std::string(odfw::ErrorCode(a.error)));
        Check(b.error == sheet && b.bytes.empty() == (sheet != odfw::Error::none), what + " (ODS): " + std::string(odfw::ErrorCode(b.error)));
        limits = {};
    };
    using E = odfw::Error;
    limits.maximumOutputBytes = odt.bytes.size(); both(E::none, ods.bytes.size() > odt.bytes.size() ? E::output_limit : E::none, "output at bound");
    limits.maximumOutputBytes = std::min(odt.bytes.size(), ods.bytes.size()) - 1; both(E::output_limit, E::output_limit, "output below bound");
    limits.maximumOutputBytes = 0; both(E::output_limit, E::output_limit, "no output");
    const auto odtContent = Part(odt.bytes, "content.xml").size(), odsContent = Part(ods.bytes, "content.xml").size();
    limits.maximumContentBytes = odtContent; both(E::none, odsContent > odtContent ? E::content_limit : E::none, "content at bound");
    limits.maximumContentBytes = odtContent - 1; both(E::content_limit, odsContent > odtContent - 1 ? E::content_limit : E::none, "content below bound");
    limits.maximumContentBytes = odsContent - 1; both(odtContent > odsContent - 1 ? E::content_limit : E::none, E::content_limit, "content below bound");
    for (std::uint64_t n : {0u, 1u, 37u, 1000u, 3000u}) { limits.maximumContentBytes = n; both(E::content_limit, E::content_limit, "small content"); }
    limits.maximumItems = document.blocks.size(); both(E::none, E::none, "items at bound");
    limits.maximumItems = document.blocks.size() - 1; both(E::item_limit, E::none, "items below bound");
    limits.maximumCells = 40; both(E::none, E::none, "cells at bound");
    limits.maximumCells = 39; both(E::none, E::cell_limit, "cells below bound");
    limits.maximumCells = 5; both(E::cell_limit, E::cell_limit, "document cells below bound");
    limits.maximumCells = 0; both(E::cell_limit, E::cell_limit, "no cells");
    limits.maximumRows = 8; both(E::none, E::none, "rows at bound");
    limits.maximumRows = 7; both(E::none, E::row_limit, "rows below bound");
    limits.maximumColumns = 5; both(E::none, E::none, "columns at bound");
    limits.maximumColumns = 4; both(E::none, E::column_limit, "columns below bound");
    // Declared or ragged shapes whose padding would be enormous fail before any work.
    Check(odfw::WriteOds(tab::Table{{{}}, std::uint64_t(1) << 60}).error == E::column_limit, "absurd column count");
    tab::Table wide{std::vector<std::vector<tab::TableCell>>(1000), 16'384};
    Check(odfw::WriteOds(wide).error == E::cell_limit, "padding beyond the cell limit");
    std::vector<doc::Row> rows(1000);
    rows[0].resize(16'384);
    Check(odfw::WriteOdt({{T(rows)}}).error == E::cell_limit, "document padding beyond the cell limit");
    // The cell budget spans all tables of a document.
    limits.maximumCells = 3;
    Check(odfw::WriteOdt({{T({{{}, {}}}), T({{{}, {}}})}}, {}, limits).error == E::cell_limit, "cell budget per document");
    odfw::OdtOptions options;
    options.title = std::string(1025, 'x');
    Check(odfw::WriteOdt(document, options).error == E::invalid_options, "long title");
    options.title = "a\tb";
    Check(odfw::WriteOdt(document, options).error == E::invalid_options, "title with a control character");
    for (int e = 0; e <= int(E::internal); ++e)
        Check(!odfw::ErrorCode(E(e)).empty() && !odfw::ErrorMessage(E(e)).empty() && (e == int(E::internal) || odfw::ErrorCode(E(e)) != "internal_failure"), "error text");
}
// Models with arbitrary bytes, shapes and kinds: always a typed failure or a file the built-in reader accepts.
void Sweep(unsigned rounds) {
    std::uint32_t seed = 20'240'229;
    const auto next = [&](std::uint32_t bound) {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<std::uint32_t>((std::uint64_t(seed) * bound) >> 32);
    };
    static const std::vector<std::string> pieces{" ", "  ", "\n", "\r", "\t", "&", "<", "]]>", "\"", "x", "word", "\xC3\xA9", "\xFF", "\xE2\x82", std::string(1, '\0'), "\x1B", "0", "1", "-", ":", "T", ".", "e", "2020-01-01",
        "10:00:00", "true", "http://a", "javascript:", "\xEF\xBF\xBE", "\xED\xA0\x80"};
    const auto text = [&] {
        std::string out;
        for (auto n = next(6); n; --n) out += pieces[next(static_cast<std::uint32_t>(pieces.size()))];
        return out;
    };
    unsigned accepted = 0;
    for (unsigned round = 0; round < rounds; ++round) {
        doc::Document d;
        const auto runs = [&] {
            std::vector<doc::Run> out;
            for (auto n = next(4); n; --n) out.push_back({text(), next(4) ? std::string() : text(), next(2) == 0, next(2) == 0});
            return out;
        };
        for (auto n = next(8); n; --n) {
            auto block = B(static_cast<K>(next(100) ? next(7) : 7 + next(200)), runs(), next(20) ? next(10) : next(256), next(2) == 0);
            block.language = next(5) ? "" : text();
            if (block.kind == K::table)
                for (auto r = next(4); r; --r) {
                    block.rows.emplace_back();
                    for (auto c = next(4); c; --c) block.rows.back().push_back(runs());
                }
            d.blocks.push_back(std::move(block));
        }
        const auto odt = odfw::WriteOdt(d);
        if (odt) {
            ++accepted;
            const auto once = ReadOdt(odt.bytes, "sweep");
            const auto again = odfw::WriteOdt(once);
            Check(bool(again) && Dump(ReadOdt(again.bytes, "sweep again")) == Dump(once), "a second generation changed the document:\n" + Dump(once));
        } else {
            Check(odt.error == odfw::Error::invalid_model && odt.bytes.empty(), "unexpected sweep failure");
        }
        tab::Table t;
        t.columns = next(5);
        for (auto r = next(5); r; --r) {
            t.rows.emplace_back();
            for (auto c = next(5); c; --c) t.rows.back().push_back(Cell(static_cast<C>(next(100) ? next(6) : 6 + next(200)), text(), next(3) ? "" : text()));
        }
        const auto ods = odfw::WriteOds(t);
        if (ods) {
            ++accepted;
            const auto once = ReadOds(ods.bytes, "sweep").table;
            const auto again = odfw::WriteOds(once);
            Check(bool(again) && ReadOds(again.bytes, "sweep again").table.rows == once.rows, "a second generation changed the table:\n" + Dump(once));
        } else {
            Check(ods.error == odfw::Error::invalid_model && ods.bytes.empty(), "unexpected sweep failure");
        }
    }
    Check(accepted > rounds, "the sweep hardly produced a file");
}
void RegistryRoutes() {
    // The odt and ods ids are built in: the capsule must not register them again.
    registry::Registry only;
    arken_fmt_odfw_register(only);
    Check(only.formats().empty() && only.encoders().size() == 2 && only.decoders().empty() && only.samples().empty(), "registrations");
    registry::Registry formats;
    const auto add = [&](std::string id, std::string family, std::string media) {
        registry::FormatInfo info;
        info.id = id; info.name = id; info.family = std::move(family); info.extensions = {id}; info.mediaType = std::move(media);
        formats.addFormat(std::move(info));
    };
    add("odt", "document", "application/vnd.oasis.opendocument.text");
    add("ods", "table", "application/vnd.oasis.opendocument.spreadsheet");
    registry::Decoder text;
    text.format = "odt"; text.model = "document";
    text.run = [](registry::Bytes bytes, const registry::Options&, const registry::Limits&) {
        auto read = doc::ExtractTextDocument(doc::TextDocumentFormat::odt, bytes);
        if (!read) return registry::DecodeFailure(std::string(doc::ErrorCode(read.error)), "rejected");
        registry::Decoded out;
        out.model = registry::MakeModel(registry::kind::document, std::move(read.document));
        return out;
    };
    formats.addDecoder(text);
    registry::Decoder sheet;
    sheet.format = "ods"; sheet.model = "table";
    sheet.run = [](registry::Bytes bytes, const registry::Options&, const registry::Limits&) {
        auto read = tab::ReadOds(bytes);
        if (!read) return registry::DecodeFailure(std::string(tab::ErrorCode(read.error)), "rejected");
        registry::Decoded out;
        out.model = registry::MakeModel(registry::kind::table, std::move(read.table));
        return out;
    };
    formats.addDecoder(sheet);
    arken_fmt_odfw_register(formats);
    const auto odt = odfw::WriteOdt(RichDocument()).bytes;
    const auto ods = odfw::WriteOds(RichTable()).bytes;
    const auto a = formats.convert("odt", "odt", odt);
    const auto b = formats.convert("ods", "ods", ods);
    Check(bool(a) && a.route == "decode:document:encode" && a.mediaType == "application/vnd.oasis.opendocument.text" && a.lossy && a.report.size() == 7, "ODT route");
    Check(bool(b) && b.bytes == ods && b.route == "decode:table:encode" && b.report.size() == 11, "ODS route");
    Check(formats.convert("odt", "odt", a.bytes).bytes == a.bytes, "ODT route is not stable");
    const auto code = [&](const char* format, const char* name, const std::string& value, const registry::Limits& limits = {}) {
        registry::Options options;
        if (*name) options.set(name, value);
        const auto done = formats.convert(format, format, *format == 'o' && format[2] == 't' ? odt : ods, options, limits);
        return done ? std::string("ok") : done.failure->code;
    };
    Check(code("odt", "thematic_breaks", "page_break") == "ok" && code("odt", "thematic_breaks", "none") == "invalid_options", "thematic_breaks");
    Check(code("odt", "page_size", "letter") == "ok" && code("odt", "page_size", "a5") == "invalid_options", "page_size");
    Check(code("odt", "repeat_table_header", "false") == "ok" && code("odt", "repeat_table_header", "no") == "invalid_options", "repeat_table_header");
    Check(code("odt", "title", "T") == "ok" && code("odt", "title", "a\nb") == "invalid_options" && code("ods", "title", "T") == "ok", "title");
    Check(code("ods", "sheet_name", "Data") == "ok" && code("ods", "sheet_name", "") == "invalid_options" && code("ods", "page_size", "a4") == "invalid_options", "sheet_name");
    registry::Limits limits;
    limits.maximumOutputBytes = 100; Check(code("odt", "", "", limits) == "output_limit" && code("ods", "", "", limits) == "output_limit", "registry output limit"); limits = {};
    limits.maximumModelBytes = 100; Check(code("odt", "", "", limits) == "content_limit", "registry model limit"); limits = {};
    limits.maximumItems = 3; Check(code("odt", "", "", limits) == "item_limit" && code("ods", "", "", limits) == "cell_limit", "registry item limit");
    const auto wrong = only.encoders()[0].run(registry::MakeModel("table", tab::Table{}), {}, {});
    Check(!wrong && wrong.failure->code == "invalid_model", "wrong model kind");
}

// ---- Tool modes for the oracle script and the corpus run ----
namespace fs = std::filesystem;
void Save(const fs::path& path, const std::vector<std::byte>& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("cannot write " + path.string());
}
int Emit(const fs::path& directory) {
    fs::create_directories(directory);
    odfw::OdtOptions options;
    options.title = "Oracle & title";
    Save(directory / "rich.odt", odfw::WriteOdt(RichDocument(), options).bytes);
    options.thematicBreak = odfw::ThematicBreak::page_break;
    options.pageSize = odfw::PageSize::letter;
    options.tableHeader = false;
    Save(directory / "options.odt", odfw::WriteOdt(RichDocument(), options).bytes);
    Save(directory / "empty.odt", odfw::WriteOdt({}).bytes);
    odfw::OdsOptions sheet;
    sheet.sheetName = "Data & <more>";
    Save(directory / "rich.ods", odfw::WriteOds(RichTable(), sheet).bytes);
    Save(directory / "empty.ods", odfw::WriteOds({}).bytes);
    return 0;
}
// Reads every document and workbook below `source` with the built-in readers, writes it and reads it back.
int Corpus(const fs::path& source, const fs::path& target) {
    std::map<std::string, std::map<std::string, unsigned>> counts;
    unsigned failures = 0;
    fs::create_directories(target);
    std::vector<fs::path> files;
    for (const auto& entry : fs::recursive_directory_iterator(source))
        if (entry.is_regular_file() && !entry.is_symlink()) files.push_back(entry.path());
    std::sort(files.begin(), files.end());
    unsigned index = 0;
    for (const auto& path : files) {
        auto extension = path.extension().string();
        std::ifstream in(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), {});
        const auto bytes = kit::AsBytes(text);
        auto& count = counts[extension];
        const auto name = std::to_string(++index) + "-" + path.stem().string();
        try {
            if (extension == ".odt" || extension == ".epub" || extension == ".pptx" || extension == ".odp" || extension == ".docx" || extension == ".rtf") {
                using F = doc::TextDocumentFormat;
                doc::Document model;
                if (extension == ".docx" || extension == ".rtf") {
                    auto read = extension == ".docx" ? doc::ExtractDocx(bytes) : doc::ExtractRtf(bytes);
                    if (!read) { ++count["source rejected"]; continue; }
                    model = std::move(read.document);
                } else {
                    auto read = doc::ExtractTextDocument(extension == ".odt" ? F::odt : extension == ".epub" ? F::epub : extension == ".odp" ? F::odp : F::pptx, bytes);
                    if (!read) { ++count["source rejected"]; continue; }
                    model = std::move(read.document);
                }
                const auto written = odfw::WriteOdt(model);
                Check(bool(written), "write failed: " + std::string(odfw::ErrorCode(written.error)));
                count["links dropped"] += static_cast<unsigned>(written.report.linksDropped);
                count["characters replaced"] += static_cast<unsigned>(written.report.charactersReplaced);
                Save(target / (name + ".odt"), written.bytes);
                auto expected = model;
                const auto read = ReadOdt(written.bytes, "read back");
                if (written.report.linksDropped || written.report.links) { // Compare targets by count, text exactly.
                    const auto unlink = [](doc::Document d) {
                        for (auto& block : d.blocks) {
                            for (auto& run : block.runs) run.link.clear();
                            for (auto& row : block.rows)
                                for (auto& cell : row)
                                    for (auto& run : cell) run.link.clear();
                        }
                        return Normal(d);
                    };
                    Check(Dump(unlink(read)) == Dump(unlink(model)), "round trip differs");
                } else {
                    Check(Dump(read) == Dump(Normal(model)), "round trip differs");
                }
            } else if (extension == ".ods" || extension == ".xlsx" || extension == ".csv") {
                const auto read = extension == ".ods" ? tab::ReadOds(bytes) : extension == ".xlsx" ? tab::ReadXlsx(bytes) : tab::ReadCsv(bytes);
                if (!read) { ++count["source rejected"]; continue; }
                const auto written = odfw::WriteOds(read.table);
                Check(bool(written), "write failed: " + std::string(odfw::ErrorCode(written.error)));
                const auto& r = written.report;
                count["cells"] += static_cast<unsigned>(r.rows * r.columns);
                count["dates as text"] += static_cast<unsigned>(r.datesAsText);
                count["numbers as text"] += static_cast<unsigned>(r.numbersAsText);
                count["characters replaced"] += static_cast<unsigned>(r.charactersReplaced);
                Save(target / (name + ".ods"), written.bytes);
                const auto back = ReadOds(written.bytes, "read back").table;
                for (std::size_t row = 0; row < read.table.rows.size(); ++row)
                    for (std::size_t c = 0; c < read.table.columns; ++c) {
                        const auto& was = read.table.rows[row][c];
                        const auto now = row < back.rows.size() && c < back.columns ? back.rows[row][c] : tab::TableCell{};
                        const bool typed = r.datesAsText + r.numbersAsText == 0;
                        Check((was.kind == now.kind || !typed || was.value.empty()) && (was.value == now.value || was.value.find('\r') != std::string::npos || r.charactersReplaced),
                            "cell " + std::to_string(row) + "," + std::to_string(c) + " differs: " + was.value + " / " + now.value);
                        if (extension == ".ods" && now.formatted != was.formatted) ++count["display text changed"];
                    }
            } else {
                continue;
            }
            ++count["converted"];
        } catch (const std::exception& error) {
            ++failures;
            std::printf("FAILED %s: %.600s\n", path.string().c_str(), error.what());
        }
    }
    for (const auto& [extension, values] : counts)
        for (const auto& [name, value] : values) std::printf("%s %s: %u\n", extension.c_str(), name.c_str(), value);
    std::printf("failures: %u\n", failures);
    return failures ? 1 : 0;
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 2 && !std::strcmp(argv[1], "--version")) { std::printf("%s\n", std::string(odfw::revision).c_str()); return 0; }
        if (argc == 3 && !std::strcmp(argv[1], "--emit")) return Emit(argv[2]);
        if (argc == 4 && !std::strcmp(argv[1], "--corpus")) return Corpus(argv[2], argv[3]);
        if (argc == 3 && !std::strcmp(argv[1], "--sweep")) { Sweep(static_cast<unsigned>(std::stoul(argv[2]))); return 0; }
        if (argc != 1) { std::fprintf(stderr, "unknown arguments\n"); return 2; }
        Documents();
        DocumentEdges();
        Tables();
        LimitChecks();
        Sweep(2000);
        RegistryRoutes();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("OpenDocument writer checks passed: %u\n", checks);
    return 0;
}
