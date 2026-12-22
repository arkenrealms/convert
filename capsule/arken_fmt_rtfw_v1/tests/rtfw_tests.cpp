#include "arken_document_extraction_v1/text_documents.hpp"
#include "arken_fmt_rtfw_v1/rtfw.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>

// No arguments: every check. --corpus OUT FILE...: decodes real documents with the built-in
// readers, writes OUT/<n>.rtf and checks that the RTF reads back equal.
// OUT/<n>.md and .txt hold what an external reader should recover (.md with list numbers, .txt the bare text).
// --markdown FILE.docx...: writes FILE.docx.md, to compare what LibreOffice made of <n>.rtf.
// --demo OUT.rtf: the document used for the external readers.
namespace {
namespace doc = arken::document::v1;
namespace rtfw = arken::fmt::rtfw;
namespace registry = arken::file_conversion::v1::registry;
using Kind = doc::BlockKind;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
std::string Text(std::span<const std::byte> b) { return {reinterpret_cast<const char*>(b.data()), b.size()}; }
std::vector<std::byte> Bytes(std::string_view s) {
    std::vector<std::byte> out;
    for (const char c : s) out.push_back(static_cast<std::byte>(c));
    return out;
}
doc::Run R(std::string text, bool bold = false, bool italic = false, std::string link = {}) {
    doc::Run run;
    run.text = std::move(text); run.link = std::move(link); run.bold = bold; run.italic = italic;
    return run;
}
doc::Block B(Kind kind, std::vector<doc::Run> runs = {}, int level = 0, bool ordered = false) {
    doc::Block block;
    block.kind = kind; block.runs = std::move(runs); block.level = static_cast<std::uint8_t>(level); block.ordered = ordered;
    return block;
}
doc::Block T(std::vector<doc::Row> rows) {
    doc::Block block;
    block.kind = Kind::table; block.rows = std::move(rows);
    return block;
}

// ---- What the built-in RTF reader must return for a model ----
bool Visible(const std::vector<doc::Run>& runs) {
    for (const auto& run : runs) if (run.text.find_first_not_of(" \t\r\n") != std::string::npos) return true;
    return false;
}
bool Linkable(const std::string& url) {
    const auto lower = [&] { auto s = url; for (auto& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32); return s; }();
    std::size_t scheme = 0;
    for (const std::string s : {"http://", "https://", "mailto:"}) if (lower.rfind(s, 0) == 0) scheme = s.size();
    if (!scheme || url.size() <= scheme) return false;
    std::size_t size = 12;
    for (const char c : url) {
        if ((c >= 0 && c < 0x20) || c == 0x7f) return false;
        size += c == '"' || c == '\\' ? 2 : 1;
    }
    return size <= 4096;
}
std::vector<doc::Run> Normal(const std::vector<doc::Run>& runs, bool plain = false) {
    std::vector<doc::Run> out;
    bool cr = false;
    for (const auto& run : runs) {
        std::string text;
        for (const char c : run.text) {
            if (!(c == '\n' && cr)) {
                if (c == '\n' || c == '\r') text.push_back('\n');
                else if (c < 0 || c >= 0x20 || c == '\t') text.push_back(c);
            }
            cr = c == '\r';
        }
        if (text.empty()) continue;
        const bool bold = run.bold && !plain, italic = run.italic && !plain;
        const auto link = !plain && Linkable(run.link) ? run.link : std::string();
        if (!out.empty() && out.back().bold == bold && out.back().italic == italic && out.back().link == link) out.back().text += text;
        else out.push_back(R(text, bold, italic, link));
    }
    return out;
}
// Lists read back as bullets, quotes and code as paragraphs; rules and blank blocks are layout.
doc::Document Expected(const doc::Document& model, bool numbered = false) {
    doc::Document out;
    for (const auto& block : model.blocks) {
        if (block.kind == Kind::thematic_break) continue;
        doc::Block next;
        if (block.kind == Kind::table) {
            next.kind = Kind::table;
            for (const auto& row : block.rows) {
                if (row.empty()) continue;
                doc::Row cells;
                for (const auto& cell : row) { auto runs = Normal(cell); cells.push_back(Visible(runs) ? runs : doc::Cell{}); }
                next.rows.push_back(std::move(cells));
            }
            if (!next.rows.empty()) out.blocks.push_back(std::move(next));
            continue;
        }
        auto source = block.runs;
        if (block.kind == Kind::code_block) // The line breaks that end the block are not content.
            while (!source.empty()) {
                auto& text = source.back().text;
                while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
                if (!text.empty()) break;
                source.pop_back();
            }
        next.runs = Normal(source, block.kind == Kind::code_block);
        if (!Visible(next.runs)) continue;
        if (block.kind == Kind::heading) { next.kind = Kind::heading; next.level = static_cast<std::uint8_t>(std::clamp<int>(block.level, 1, 6)); }
        if (block.kind == Kind::list_item) { next.kind = Kind::list_item; next.level = std::min<std::uint8_t>(block.level, 8); next.ordered = numbered && block.ordered; }
        out.blocks.push_back(std::move(next));
    }
    return out;
}
bool Same(const std::vector<doc::Run>& a, const std::vector<doc::Run>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const doc::Run& x, const doc::Run& y) {
        return x.text == y.text && x.link == y.link && x.bold == y.bold && x.italic == y.italic; });
}
std::string Dump(const doc::Block& block) {
    std::string out = std::to_string(static_cast<int>(block.kind)) + "/" + std::to_string(block.level);
    const auto add = [&](const std::vector<doc::Run>& runs) {
        for (const auto& run : runs) out += " [" + run.text + (run.bold ? "|b" : "") + (run.italic ? "|i" : "") + (run.link.empty() ? "" : "|" + run.link) + "]";
    };
    add(block.runs);
    for (const auto& row : block.rows) { out += "\n row"; for (const auto& cell : row) { out += " cell"; add(cell); } }
    return out.substr(0, 4000);
}
std::string Difference(const doc::Document& a, const doc::Document& b) {
    for (std::size_t i = 0; i < std::min(a.blocks.size(), b.blocks.size()); ++i) {
        const auto& x = a.blocks[i];
        const auto& y = b.blocks[i];
        bool same = x.kind == y.kind && x.level == y.level && x.ordered == y.ordered && x.language == y.language
            && Same(x.runs, y.runs) && x.rows.size() == y.rows.size();
        for (std::size_t r = 0; same && r < x.rows.size(); ++r)
            same = std::equal(x.rows[r].begin(), x.rows[r].end(), y.rows[r].begin(), y.rows[r].end(), Same);
        if (!same) return "block " + std::to_string(i) + " differs:\n" + Dump(x) + "\n" + Dump(y);
    }
    return a.blocks.size() == b.blocks.size() ? "" : "block count " + std::to_string(a.blocks.size()) + " vs " + std::to_string(b.blocks.size());
}
doc::ExtractResult Reread(std::span<const std::byte> bytes) {
    doc::ExtractOptions options;
    options.maximumSourceBytes = 256ull << 20;
    options.maximumTextBytes = 256ull << 20;
    options.rtf.maximumTokens = 256'000'000;
    return doc::ExtractRtf(bytes, options);
}

// ---- An independent reading of the list tables ----
long Parameter(std::string_view whole, std::size_t from, std::size_t to, std::string_view word) {
    const auto s = whole.substr(from, to - from);
    for (auto at = s.find(word); at != std::string_view::npos; at = s.find(word, at + 1)) {
        const auto next = at + word.size() < s.size() ? s[at + word.size()] : ' ';
        if (next >= '0' && next <= '9') return std::stol(std::string(s.substr(at + word.size(), 9)));
    }
    return -1;
}
// Numbers every list paragraph the way Word and LibreOffice do (a level restarts after a
// shallower paragraph of the same list) and compares with the marker text and the model.
void CheckNumbering(const std::string& rtf, const doc::Document& model, bool capped = false) {
    std::map<long, std::array<long, 9>> kinds;
    const auto tableEnd = rtf.find("\\listoverridetable");
    for (auto at = rtf.find("{\\list\\"); at != std::string::npos && at < tableEnd;) {
        const auto next = std::min(rtf.find("{\\list\\", at + 1), tableEnd);
        std::array<long, 9> kind{};
        auto level = at;
        for (auto& k : kind) { level = rtf.find("{\\listlevel", level + 1); Check(level < next, "nine list levels"); k = Parameter(rtf, level, next, "\\levelnfc"); }
        kinds[Parameter(rtf, at, next, "\\listid")] = kind;
        at = next == tableEnd ? std::string::npos : next;
    }
    std::map<long, std::array<long, 9>> counters;
    std::array<long, 9> wanted{};
    std::size_t at = 0;
    for (const auto& block : model.blocks) {
        if (block.kind != Kind::list_item) { wanted = {}; continue; }
        const auto level = std::min<std::size_t>(block.level, 8);
        at = rtf.find("\\pard\\plain\\s15\\ls", at + 1);
        Check(at != std::string::npos, "list paragraph missing");
        const auto end = rtf.find('\n', at);
        const auto list = Parameter(rtf, at, end, "\\ls"), shown = Parameter(rtf, at, end, "\\ilvl");
        Check(shown == static_cast<long>(level) && kinds.count(list), "list level or definition");
        for (auto deeper = level + 1; deeper < 9; ++deeper) wanted[deeper] = counters[list][deeper] = 0;
        Check((kinds[list][level] == 0) == block.ordered, "list marker kind");
        wanted[level] = block.ordered ? wanted[level] + 1 : 0;
        const auto number = ++counters[list][level];
        const auto marker = "{\\pntext\\f0 " + (block.ordered ? std::to_string(wanted[level]) + ".\\tab}" : std::string("\\u8226\\'95\\tab}"));
        Check(rtf.find(marker, at) < end, "marker text");
        if (block.ordered && !capped) Check(number == wanted[level], "list numbering restarts wrongly");
    }
}

rtfw::EncodeResult RoundTrip(const doc::Document& model, const std::string& what, const rtfw::Options& options = {}) {
    auto encoded = rtfw::Encode(model, options);
    Check(bool(encoded), what + ": encode failed: " + std::string(rtfw::ErrorCode(encoded.error)));
    const auto text = Text(encoded.bytes);
    Check(text.rfind("{\\rtf1\\ansi\\ansicpg1252", 0) == 0, what + ": header");
    for (const char c : text) if (!(c == '\n' || (c >= 0x20 && c < 0x7f))) Check(false, what + ": output is not printable ASCII");
    const auto read = Reread(encoded.bytes);
    Check(bool(read), what + ": unreadable: " + std::string(doc::ErrorCode(read.error)));
    const auto difference = Difference(Expected(model), read.document);
    Check(difference.empty(), what + ": " + difference);
    CheckNumbering(text, model, encoded.report.numberedListsContinued != 0);
    const auto again = rtfw::Encode(model, options);
    Check(again.bytes == encoded.bytes, what + ": not deterministic");
    return encoded;
}

doc::Document Demo() {
    doc::Document d;
    auto& b = d.blocks;
    for (int level = 1; level <= 6; ++level) b.push_back(B(Kind::heading, {R("Heading "), R(std::to_string(level), level % 2 == 0)}, level));
    b.push_back(B(Kind::paragraph, {R("Plain "), R("bold", true), R(" "), R("italic", false, true), R(" "), R("both", true, true), R(" end.")}));
    b.push_back(B(Kind::paragraph, {R("Braces {a} \\back\\slash; caf\xc3\xa9 \xe2\x82\xac \xe2\x80\x9cquoted\xe2\x80\x9d \xce\xa9 \xd0\x96 \xe6\xbc\xa2\xe5\xad\x97 \xf0\x9f\x98\x80 1\xe2\x80\x93" "2.")}));
    b.push_back(B(Kind::paragraph, {R("See "), R("the ", false, false, "https://example.com/a?b=1&c={d}"), R("site", true, false, "https://example.com/a?b=1&c={d}"),
        R(" or "), R("mail", false, false, "mailto:a@example.com"), R(" not "), R("this", false, false, "javascript:alert(1)"), R(".")}));
    const auto item = [&](int level, bool ordered, std::string text) { b.push_back(B(Kind::list_item, {R(std::move(text))}, level, ordered)); };
    item(0, true, "One"); item(1, true, "One one"); item(1, true, "One two"); item(2, false, "Dot"); item(0, true, "Two"); item(1, true, "Two one"); item(0, true, "Three");
    b.push_back(B(Kind::paragraph, {R("Next list")}));
    item(0, true, "Again one"); item(0, true, "Again two");
    b.push_back(B(Kind::paragraph, {R("Bullets")}));
    item(0, false, "Bullet"); item(1, false, "Nested"); item(2, true, "Deep number"); item(2, true, "Deep number two"); item(1, false, "Nested b"); item(2, true, "Deep restarted"); item(0, false, "Last");
    b.push_back(B(Kind::block_quote, {R("Quoted first line\nsecond line")}));
    auto code = B(Kind::code_block, {R("int main() {\n\treturn 0; // \\n\n}\n")});
    code.language = "cpp";
    b.push_back(code);
    b.push_back(B(Kind::thematic_break));
    b.push_back(T({{{R("Name", true)}, {R("Value", true)}, {R("Notes", true)}},
        {{R("alpha")}, {R("1")}, {R("a rather long cell that needs more room than the other two columns of this table do")}},
        {{R("beta\nsecond")}, {}, {R("link", false, false, "http://example.org/")}}}));
    b.push_back(T({{{R("Second table")}}, {{R("a")}, {R("b")}}}));
    return d;
}

void Exact() {
    doc::Document d;
    d.blocks.push_back(B(Kind::paragraph, {R("a{b}\\c\t\xc3\xa9\xe2\x82\xac\xef\xbf\xbd\xf0\x9f\x98\x80\n1")}));
    const auto text = Text(RoundTrip(d, "escapes").bytes);
    Check(text.find("\\pard\\plain\\s0\\sa160\\f0\\fs22 a\\{b\\}\\\\c\\tab \\u233\\'e9\\u8364\\'80\\u-3?\\u-10179?\\u-8704?\\line 1\\par\n}\n") != std::string::npos, "escape text: " + text);
    Check(text.find("\\listtable") == std::string::npos, "list table without lists");
    Check(text.find("\\paperw11906\\paperh16838") != std::string::npos, "A4 page");
    rtfw::Options letter;
    letter.page = rtfw::PageSize::letter;
    Check(Text(RoundTrip(d, "letter", letter).bytes).find("\\paperw12240\\paperh15840") != std::string::npos, "letter page");

    d.blocks = {B(Kind::paragraph, {R("x", false, false, "https://e.com/\"q\"\\p\xc3\xa9")})};
    Check(Text(RoundTrip(d, "link").bytes).find("{\\field{\\*\\fldinst{HYPERLINK \"https://e.com/\\\\\"q\\\\\"\\\\\\\\p\\u233\\'e9\"}}{\\fldrslt{\\cs16\\ul\\cf2 x}}}") != std::string::npos, "link field");

    // Every scalar class, and the CP1252 fallbacks as Python's codec gives them.
    d.blocks.clear();
    std::string all;
    for (std::uint32_t c = 1; c <= 0x10ffff; c += c < 0x3000 ? 1 : 251) {
        if (c >= 0xd800 && c <= 0xdfff) continue;
        if (c < 0x80) all.push_back(static_cast<char>(c));
        else if (c < 0x800) { all.push_back(static_cast<char>(0xc0 | (c >> 6))); all.push_back(static_cast<char>(0x80 | (c & 63))); }
        else if (c < 0x10000) { all.push_back(static_cast<char>(0xe0 | (c >> 12))); all.push_back(static_cast<char>(0x80 | ((c >> 6) & 63))); all.push_back(static_cast<char>(0x80 | (c & 63))); }
        else { all.push_back(static_cast<char>(0xf0 | (c >> 18))); all.push_back(static_cast<char>(0x80 | ((c >> 12) & 63))); all.push_back(static_cast<char>(0x80 | ((c >> 6) & 63))); all.push_back(static_cast<char>(0x80 | (c & 63))); }
    }
    d.blocks.push_back(B(Kind::paragraph, {R(all)}));
    Check(RoundTrip(d, "all scalars").report.controlCharactersDropped == 28, "control characters counted");
    d.blocks = {B(Kind::paragraph, {R("a\r\nb\rc\r"), R("\nd", true)})};
    Check(Text(RoundTrip(d, "line ends").bytes).find("a\\line b\\line c\\line {\\b d}") != std::string::npos, "line ends");
    // A CR LF pair split at a link boundary is still one line break.
    d.blocks = {B(Kind::paragraph, {R("a\r"), R("\nb", false, false, "https://e.com/"), R("c\r", false, false, "https://e.com/"), R("\nd", false, false, "https://f.com/")})};
    const auto split = Text(RoundTrip(d, "line end before a link").bytes);
    Check(split.find("a\\line {\\field{\\*\\fldinst{HYPERLINK \"https://e.com/\"}}{\\fldrslt{\\cs16\\ul\\cf2 bc\\line }}}") != std::string::npos, "split line end");
}

void Structure() {
    const auto demo = Demo();
    const auto encoded = RoundTrip(demo, "demo");
    const auto& r = encoded.report;
    Check(r.links == 3 && r.linksDropped == 1 && r.codeLanguagesDropped == 1 && r.numberedLists == 6 && r.lossy(), "demo report");
    const auto text = Text(encoded.bytes);
    for (int level = 1; level <= 6; ++level) {
        const auto n = std::to_string(level);
        Check(text.find("\\outlinelevel" + std::to_string(level - 1) + "\\f0\\fs") != std::string::npos && text.find(" heading " + n + ";}") != std::string::npos, "heading style " + n);
    }
    Check(text.find("\\li720\\ri720") != std::string::npos && text.find("\\f1\\fs20\\noproof int main() \\{\\line \\tab return 0; // \\\\n\\line \\}\\par") != std::string::npos, "quote and code");
    Check(text.find("\\brdrb\\brdrs\\brdrw10\\brsp20\\brdrcf3\\f0\\fs22 \\par") != std::string::npos, "thematic break");
    Check(text.find("\\row\n\\pard\\plain\\f0\\fs8\\par\n\\trowd") != std::string::npos, "adjacent tables stay apart");
    Check(text.find("\\row\n\\pard\\plain\\f0\\fs8\\par\n}\n") != std::string::npos, "a paragraph follows the last table");

    // Column edges: increasing, inside the text area, wider for longer content, any column count.
    for (const std::size_t columns : {1u, 2u, 7u, 40u, 63u, 64u, 300u, 40000u}) {
        doc::Row row;
        for (std::size_t c = 0; c < columns; ++c) row.push_back({R(std::string(c % 7 * 9 + 1, 'x'))});
        doc::Document d;
        d.blocks.push_back(T({row, {{R("spanning")}}}));
        const auto table = RoundTrip(d, "columns");
        Check(table.report.wideTables == (columns > 63 ? 1u : 0u), "wide table counted");
        const auto rtf = Text(table.bytes);
        long last = 0;
        std::size_t seen = 0;
        for (auto at = rtf.find("\\cellx"); seen < columns; at = rtf.find("\\cellx", at + 1), ++seen) {
            const auto edge = std::stol(rtf.substr(at + 6, 9));
            Check(edge > last, "column edges increase");
            last = edge;
        }
        Check(last <= (columns <= 20 ? 9026 : 40000), "table width");
    }
    // Degenerate content.
    doc::Document d;
    d.blocks = {B(Kind::paragraph), B(Kind::heading, {R("")}, 2), T({}), T({{}, {}}), B(Kind::code_block, {R("\n\n")}), B(Kind::paragraph, {R("", false, false, "https://e.com/")})};
    Check(rtfw::Encode(d).error == rtfw::Error::empty_document, "empty document accepted");
    d.blocks.push_back(B(Kind::heading, {R("H")}, 0));
    d.blocks.push_back(B(Kind::heading, {R("H")}, 200));
    d.blocks.push_back(B(Kind::list_item, {R("L")}, 200));
    d.blocks.push_back(B(Kind::list_item, {}, 0, true));
    d.blocks.push_back(B(Kind::list_item, {R("two")}, 0, true));
    d.blocks.push_back(T({{}, {{R("x")}}, {{}}}));
    d.blocks.push_back(B(Kind::paragraph));
    d.blocks.push_back(T({{{}}, {{R(" ")}, {}}}));
    const auto odd = RoundTrip(d, "degenerate").report;
    Check(odd.emptyBlocksDropped == 7 && odd.emptyRowsDropped == 3 && odd.headingLevelsClamped == 2 && odd.listLevelsClamped == 1 && odd.linksDropped == 1, "degenerate report");
    // Text made only of dropped control characters is no text: never an empty success or an invisible link.
    d.blocks = {B(Kind::paragraph, {R("\x01\x02")}), B(Kind::heading, {R("\x0b")}, 1), B(Kind::code_block, {R("\x1b\n")})};
    Check(rtfw::Encode(d).error == rtfw::Error::empty_document, "control characters accepted as text");
    d.blocks.push_back(B(Kind::paragraph, {R("x"), R("\x01", false, false, "https://e.com/")}));
    const auto controls = RoundTrip(d, "control-only blocks").report;
    Check(controls.emptyBlocksDropped == 3 && controls.controlCharactersDropped == 5 && controls.links == 0 && controls.linksDropped == 1, "control-only report");
}

// ---- Random documents ----
struct Random {
    std::uint32_t state;
    std::uint32_t operator()(std::uint32_t n) { state = state * 1664525u + 1013904223u; return (state >> 8) % n; }
};
std::string RandomText(Random& random) {
    static const std::array<std::string, 24> pieces = {"a", "word ", " ", "  ", "\n", "\t", "\\", "{", "}", "\\'e9", "\\par ", "\xc3\xa9", "\xe2\x80\x94", "\xe6\xbc\xa2",
        "\xf0\x9f\x98\x80", "\xc2\xa0", "0", "-1", "?", ";", "\r\n", "\x01", "\"", "\xef\xbf\xbf"};
    std::string text;
    for (auto n = random(7); n; --n) text += pieces[random(pieces.size())];
    return text;
}
std::vector<doc::Run> RandomRuns(Random& random) {
    static const std::array<std::string, 7> links = {"https://e.com/", "HTTP://E.com/x y", "mailto:a@b.c", "ftp://e.com", "#a", "https://", "http://e.com/\"\\{}\xc3\xa9"};
    std::vector<doc::Run> runs;
    for (auto n = random(5); n; --n) runs.push_back(R(RandomText(random), random(3) == 0, random(3) == 0, random(4) ? "" : links[random(links.size())]));
    return runs;
}
void Fuzz() {
    for (std::uint32_t seed = 1; seed <= 3000; ++seed) {
        Random random{seed * 7919};
        doc::Document d;
        const bool lists = seed % 3 == 0;
        for (auto n = 1 + random(lists ? 40 : 14); n; --n) {
            const auto kind = lists && random(12) ? Kind::list_item : static_cast<Kind>(random(7));
            auto block = B(kind, kind == Kind::table || kind == Kind::thematic_break ? std::vector<doc::Run>{} : RandomRuns(random), static_cast<int>(random(lists ? 4 : 11)), random(2) == 0);
            if (kind != Kind::list_item) block.ordered = false;
            if (kind == Kind::table)
                for (auto rows = random(5); rows; --rows) {
                    doc::Row row;
                    for (auto cells = random(5); cells; --cells) row.push_back(RandomRuns(random));
                    block.rows.push_back(std::move(row));
                }
            d.blocks.push_back(std::move(block));
        }
        if (rtfw::Encode(d).error == rtfw::Error::empty_document) { Check(Expected(d).blocks.empty(), "text lost as empty"); continue; }
        RoundTrip(d, "random document " + std::to_string(seed));
    }
}

void LimitsAndRejections() {
    const auto demo = Demo();
    const auto full = rtfw::Encode(demo);
    rtfw::Limits limits;
    limits.maximumOutputBytes = full.bytes.size();
    Check(rtfw::Encode(demo, {}, limits).bytes == full.bytes, "exact output limit");
    for (std::uint64_t cut = 1; cut < full.bytes.size(); cut += 1 + cut / 97) {
        limits.maximumOutputBytes = cut;
        const auto r = rtfw::Encode(demo, {}, limits);
        Check(r.error == rtfw::Error::output_limit && r.bytes.empty(), "output limit ignored");
    }
    limits.maximumOutputBytes = full.bytes.size() - 1;
    Check(rtfw::Encode(demo, {}, limits).error == rtfw::Error::output_limit, "output limit minus one");
    std::uint64_t items = demo.blocks.size();
    for (const auto& block : demo.blocks) for (const auto& row : block.rows) items += 1 + row.size();
    limits = {};
    limits.maximumItems = items;
    Check(bool(rtfw::Encode(demo, {}, limits)), "exact item limit");
    limits.maximumItems = items - 1;
    Check(rtfw::Encode(demo, {}, limits).error == rtfw::Error::item_limit, "item limit ignored");
    limits.maximumItems = 0;
    Check(rtfw::Encode(demo, {}, limits).error == rtfw::Error::invalid_options, "zero limit accepted");
    rtfw::Options options;
    options.page = static_cast<rtfw::PageSize>(9);
    Check(rtfw::Encode(demo, options).error == rtfw::Error::invalid_options, "unknown page size accepted");
    Check(rtfw::Encode({}).error == rtfw::Error::empty_document, "no blocks accepted");
    doc::Document d;
    for (const std::string bad : {"\x80", "\xc3", "\xc0\xaf", "\xe2\x82", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf5\x80\x80\x80", "\xff", "ok\xe2(\xa1"}) {
        d.blocks = {B(Kind::paragraph, {R(bad)})};
        Check(rtfw::Encode(d).error == rtfw::Error::invalid_text, "invalid UTF-8 text accepted");
        d.blocks = {B(Kind::code_block, {R(bad)})};
        Check(rtfw::Encode(d).error == rtfw::Error::invalid_text, "invalid UTF-8 code accepted");
        d.blocks = {T({{{R(bad)}}})};
        Check(rtfw::Encode(d).error == rtfw::Error::invalid_text, "invalid UTF-8 cell accepted");
        d.blocks = {B(Kind::paragraph, {R("x", false, false, "https://e.com/" + bad)})};
        Check(rtfw::Encode(d).error == rtfw::Error::invalid_text, "invalid UTF-8 link accepted");
    }
    d.blocks = {B(static_cast<Kind>(42), {R("x")})};
    Check(rtfw::Encode(d).error == rtfw::Error::invalid_document, "unknown block kind accepted");
    for (const auto code : {rtfw::Error::none, rtfw::Error::invalid_options, rtfw::Error::invalid_text, rtfw::Error::invalid_document, rtfw::Error::empty_document,
             rtfw::Error::item_limit, rtfw::Error::output_limit, rtfw::Error::allocation_failed})
        Check(rtfw::ErrorCode(code) != "unknown" && rtfw::ErrorMessage(code).back() == '.', "error text");

    // Link length, links the reader can hold, and numbered lists Word can hold.
    for (const std::size_t size : {4084u, 4085u}) {
        d.blocks = {B(Kind::paragraph, {R("x", false, false, "https://e.com/" + std::string(size - 14, 'a'))})};
        Check(RoundTrip(d, "long link").report.linksDropped == (size == 4085 ? 1u : 0u), "link length boundary");
    }
    d.blocks = {B(Kind::paragraph, {R("x", false, false, "https://e.com/\n")})};
    Check(RoundTrip(d, "control link").report.linksDropped == 1, "control character in a link");
    d.blocks.clear();
    for (std::uint32_t i = 0; i < rtfw::maximumLinkFields + 3; ++i) d.blocks.push_back(B(Kind::paragraph, {R("x", false, false, "https://e.com/")}));
    const auto many = rtfw::Encode(d);
    Check(many.report.links == rtfw::maximumLinkFields && many.report.linksDropped == 3 && bool(Reread(many.bytes)), "link field boundary");
    d.blocks.clear();
    for (std::uint32_t i = 0; i < rtfw::maximumLists + 9; ++i) {
        d.blocks.push_back(B(Kind::list_item, {R("one")}, 0, true));
        d.blocks.push_back(B(Kind::list_item, {R("in")}, 1, false));
        d.blocks.push_back(B(Kind::list_item, {R("two")}, 0, true));
        d.blocks.push_back(B(Kind::paragraph, {R("p")}));
        if (i + 2 == rtfw::maximumLists) Check(RoundTrip(d, "list boundary").report.numberedListsContinued == 0, "lists at the boundary");
    }
    const auto lists = RoundTrip(d, "many lists");
    Check(lists.report.numberedListsContinued == 10 && Text(lists.bytes).find("\\ls2001") == std::string::npos, "list cap");
}

registry::Registry Formats() {
    registry::Registry formats;
    // The built-in owner registers rtf and its reader; mirrored here to exercise the route.
    formats.addFormat({"rtf", "Rich Text Format", "document", {"rtf"}, "application/rtf", {}});
    registry::Decoder decoder;
    decoder.format = "rtf"; decoder.model = "document";
    decoder.run = [](registry::Bytes source, const registry::Options&, const registry::Limits&) {
        auto read = doc::ExtractRtf(source);
        if (!read) return registry::DecodeFailure(std::string(doc::ErrorCode(read.error)), std::string(doc::ErrorMessage(read.error)));
        registry::Decoded result;
        result.model = registry::MakeModel(registry::kind::document, std::move(read.document));
        return result;
    };
    formats.addDecoder(std::move(decoder));
    arken_fmt_rtfw_register(formats);
    return formats;
}
void RegistryRoute() {
    const auto formats = Formats();
    Check(formats.formats().size() == 1 && formats.encoders().size() == 1 && formats.samples().size() == 1, "registration");
    for (const auto& sample : formats.samples()) {
        const auto first = formats.convert("rtf", "rtf", sample.bytes);
        Check(bool(first) && first.route == "decode:document:encode" && first.mediaType == "application/rtf" && !first.lossy, "sample route");
        const auto second = formats.convert("rtf", "rtf", first.bytes);
        Check(second.bytes == first.bytes, "rewriting is not a fixed point");
        const auto source = doc::ExtractRtf(sample.bytes);
        Check(source.document.blocks.size() == 6 && Difference(source.document, doc::ExtractRtf(first.bytes).document).empty(), "sample changed");
        for (std::size_t cut = 0; cut + 2 < sample.bytes.size(); ++cut)
            Check(!formats.convert("rtf", "rtf", std::span(sample.bytes).first(cut)), "truncated sample accepted");
        // Mutated sources: a typed failure, or output that reads back as the same model.
        Random random{99};
        for (int i = 0; i < 20000; ++i) {
            auto bytes = sample.bytes;
            for (auto n = 1 + random(4); n; --n) bytes[random(static_cast<std::uint32_t>(bytes.size()))] = static_cast<std::byte>(random(256));
            const auto read = doc::ExtractRtf(bytes);
            const auto converted = formats.convert("rtf", "rtf", bytes);
            if (!converted) { Check(!converted.failure->code.empty() && converted.bytes.empty(), "untyped failure"); continue; }
            Check(bool(read), "converted an unreadable source");
            const auto back = Reread(converted.bytes);
            Check(bool(back) && Difference(Expected(read.document), back.document).empty(), "mutated source changed");
        }
    }
    const auto& sample = formats.samples().front().bytes;
    registry::Options options;
    options.set("page_size", "letter");
    const auto letter = formats.convert("rtf", "rtf", sample, options);
    Check(bool(letter) && Text(letter.bytes).find("\\paperw12240") != std::string::npos, "page_size option");
    options.set("page_size", "a3");
    Check(formats.convert("rtf", "rtf", sample, options).failure->code == "invalid_options", "bad page_size accepted");
    registry::Limits limits;
    limits.maximumOutputBytes = 100;
    Check(formats.convert("rtf", "rtf", sample, {}, limits).failure->code == "output_limit", "registry output limit ignored");
    limits = {};
    limits.maximumItems = 3;
    Check(formats.convert("rtf", "rtf", sample, {}, limits).failure->code == "item_limit", "registry item limit ignored");
}
void TruncatedOutput() {
    const auto bytes = rtfw::Encode(Demo()).bytes;
    for (std::size_t cut = 0; cut + 2 < bytes.size(); cut += 3) Check(!doc::ExtractRtf(std::span(bytes).first(cut)), "a truncated output is readable");
}

std::vector<std::byte> Load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return Bytes(std::string(std::istreambuf_iterator<char>(in), {}));
}
void Save(const std::string& path, std::string_view text) { std::ofstream(path, std::ios::binary) << text; }
int Corpus(int argc, char** argv) {
    std::map<std::string, unsigned> totals;
    const std::string out = argv[2];
    unsigned bad = 0;
    for (int i = 3; i < argc; ++i) {
        const std::string path = argv[i];
        const auto extension = path.substr(path.rfind('.') + 1);
        const auto bytes = Load(path);
        doc::Document model;
        std::string error;
        if (extension == "rtf" || extension == "docx") {
            auto read = extension == "rtf" ? doc::ExtractRtf(bytes) : doc::ExtractDocx(bytes);
            if (!read) error = doc::ErrorCode(read.error);
            model = std::move(read.document);
        } else {
            const auto format = extension == "odt" ? doc::TextDocumentFormat::odt : extension == "epub" ? doc::TextDocumentFormat::epub
                : extension == "pptx" ? doc::TextDocumentFormat::pptx : doc::TextDocumentFormat::odp;
            auto read = doc::ExtractTextDocument(format, bytes);
            if (!read) error = doc::ErrorCode(read.error);
            model = std::move(read.document);
        }
        if (!error.empty()) { ++totals[extension + " not decodable"]; continue; }
        if (Expected(model).blocks.empty()) { ++totals[extension + " without text"]; continue; }
        try {
            const auto written = RoundTrip(model, path);
            const auto name = out + "/" + std::to_string(i);
            Save(name + ".rtf", Text(written.bytes));
            auto shown = Expected(model, true);
            Save(name + ".md", doc::SerializeMarkdown(shown).text);
            for (auto& block : shown.blocks) {
                if (block.kind == Kind::list_item) block.kind = Kind::paragraph;
                for (auto& run : block.runs) run.link.clear();
                for (auto& row : block.rows) for (auto& cell : row) for (auto& run : cell) run.link.clear();
            }
            Save(name + ".txt", doc::SerializeText(shown).text);
            ++totals[extension + " equal"];
            totals["links"] += static_cast<unsigned>(written.report.links);
            totals["links dropped"] += static_cast<unsigned>(written.report.linksDropped);
            totals["numbered lists"] += static_cast<unsigned>(written.report.numberedLists);
            totals["wide tables"] += static_cast<unsigned>(written.report.wideTables);
            totals["controls dropped"] += static_cast<unsigned>(written.report.controlCharactersDropped);
            totals["blocks"] += static_cast<unsigned>(model.blocks.size());
        } catch (const std::exception& e) {
            ++bad;
            std::printf("FAIL %s\n", e.what());
        }
    }
    for (const auto& [name, count] : totals) std::printf("%s: %u\n", name.c_str(), count);
    return bad ? 1 : 0;
}
} // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "--version") { std::printf("%s\n", std::string(rtfw::revision).c_str()); return 0; }
    if (mode == "--corpus" && argc > 3) return Corpus(argc, argv);
    if (mode == "--markdown") {
        for (int i = 2; i < argc; ++i) {
            const auto read = doc::ExtractDocx(Load(argv[i]));
            Save(argv[i] + std::string(".md"), read ? doc::SerializeMarkdown(read.document).text : std::string(doc::ErrorCode(read.error)));
        }
        return 0;
    }
    if (mode == "--demo" && argc == 3) { Save(argv[2], Text(rtfw::Encode(Demo()).bytes)); return 0; }
    try {
        Exact();
        Structure();
        Fuzz();
        LimitsAndRejections();
        RegistryRoute();
        TruncatedOutput();
        std::printf("arken_fmt_rtfw_v1: %u checks passed\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAILED after %u checks: %s\n", checks, e.what());
        return 1;
    }
}
