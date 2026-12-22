#include "arken_document_extraction_v1/kit.hpp"
#include "arken_fmt_xlsb_v1/xlsb.hpp"
#include <bit>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>

// Without arguments: every check. Developer modes, used by tests/xlsb_oracle.py:
//   --dump FILE INDEX    one JSON line per workbook sheet with typed cells and the report
//   --mutate FILE ROUNDS seeded mutations of a real file
namespace {
namespace xlsb = arken::fmt::xlsb;
namespace tabular = xlsb::tabular;
namespace kit = arken::document::v1::kit;
namespace registry = arken::file_conversion::v1::registry;
using xlsb::Error;
using tabular::CellKind;
using Buffer = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }

// ---- BIFF12 writing ----
std::string Le(std::uint64_t value, int width) {
    std::string out;
    for (int i = 0; i < width; ++i) out.push_back(static_cast<char>(static_cast<unsigned char>(i < 8 ? value >> (8 * i) : 0)));
    return out;
}
std::string F64(double value) { return Le(std::bit_cast<std::uint64_t>(value), 8); }
std::string Wide(std::u16string_view text) {
    auto out = Le(text.size(), 4);
    for (const char16_t c : text) out += Le(c, 2);
    return out;
}
std::string Rec(std::uint32_t type, const std::string& data = {}) {
    std::string out = type < 128 ? Le(type, 1) : Le((type & 0x7f) | 0x80, 1) + Le(type >> 7, 1);
    auto size = data.size();
    for (; size > 127; size >>= 7) out += Le((size & 0x7f) | 0x80, 1);
    return out + Le(size, 1) + data;
}
std::string Row(std::uint32_t index, bool hidden = false) { return Rec(0, Le(index, 4) + Le(0, 4) + Le(300, 2) + Le(0, 1) + Le(hidden ? 0x10 : 0, 1) + Le(0, 1) + Le(0, 4)); }
std::string At(std::uint32_t column, std::uint32_t style = 0) { return Le(column, 4) + Le(style, 4); }
const std::string formula = Le(0, 2) + Le(3, 4) + "\x1e\x01" + Le(0, 1) + Le(0, 4); // =1
std::string Range(std::uint32_t r1, std::uint32_t r2, std::uint32_t c1, std::uint32_t c2) { return Le(r1, 4) + Le(r2, 4) + Le(c1, 4) + Le(c2, 4); }
std::string Grid(const std::string& cells, const std::string& after = {}, const std::string& before = {}) {
    return Rec(129) + before + Rec(145) + cells + Rec(146) + after + Rec(130);
}
std::string Bundle(std::u16string_view name, std::u16string_view id, std::uint32_t state = 0) { return Rec(156, Le(state, 4) + Le(1, 4) + Wide(id) + Wide(name)); }

const std::string office = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";
struct Rel { std::string id, type, target; bool external = false; };
std::string Rels(const std::vector<Rel>& items) {
    std::string out = "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
    for (const auto& r : items)
        out += "<Relationship Id=\"" + r.id + "\" Type=\"" + (r.type.find(':') == std::string::npos ? office + r.type : r.type) + "\" Target=\"" + r.target + "\""
            + (r.external ? " TargetMode=\"External\"" : "") + "/>";
    return out + "</Relationships>";
}
struct Book {
    std::string workbook, strings, styles, sheet;
    std::vector<Rel> package{{"rId1", "officeDocument", "xl/workbook.bin"}}, related{{"rId1", "worksheet", "worksheets/sheet1.bin"},
        {"rId2", "sharedStrings", "sharedStrings.bin"}, {"rId3", "styles", "/xl/styles.bin"}};
    std::vector<std::pair<std::string, std::string>> more;
    Book() {
        workbook = Rec(131) + Rec(153, Le(0, 8) + Wide(u"")) + Rec(143) + Bundle(u"Data", u"rId1") + Rec(144) + Rec(132);
        strings = Rec(159, Le(0, 8)) + Rec(160);
        styles = Styles({});
        sheet = Grid("");
    }
    static std::string Styles(const std::vector<std::u16string>& codes, const std::vector<std::uint32_t>& ids = {}) {
        std::string out = Rec(278) + Rec(615, Le(codes.size(), 4));
        for (std::size_t i = 0; i < codes.size(); ++i) out += Rec(44, Le(164 + i, 2) + Wide(codes[i]));
        out += Rec(616) + Rec(626) + Rec(47, Le(0xffff, 2) + Le(14, 2) + Le(0, 12)) + Rec(627) + Rec(617) + Rec(47, Le(0, 16));
        for (std::size_t i = 0; i < codes.size(); ++i) out += Rec(47, Le(0, 2) + Le(164 + i, 2) + Le(0, 12));
        for (const auto id : ids) out += Rec(47, Le(0, 2) + Le(id, 2) + Le(0, 12));
        return out + Rec(618) + Rec(279);
    }
    [[nodiscard]] Buffer Zip() const {
        kit::ZipWriter zip;
        zip.Add("[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>");
        zip.Add("_rels/.rels", Rels(package));
        zip.Add("xl/workbook.bin", workbook);
        zip.Add("xl/_rels/workbook.bin.rels", Rels(related));
        zip.Add("xl/worksheets/sheet1.bin", sheet);
        zip.Add("xl/sharedStrings.bin", strings);
        zip.Add("xl/styles.bin", styles);
        for (const auto& [name, data] : more) zip.Add(name, data);
        auto finished = zip.Finish();
        Check(bool(finished), "test archive not written");
        return std::move(finished.bytes);
    }
    [[nodiscard]] xlsb::DecodeResult Read(const xlsb::SheetSelector& selector = {}, const xlsb::Limits& limits = {}) const { return xlsb::Decode(Zip(), selector, limits); }
};
void Refused(const Book& book, Error error, const std::string& what, const xlsb::SheetSelector& selector = {}, const xlsb::Limits& limits = {}) {
    const auto result = book.Read(selector, limits);
    Check(result.error == error, what + ": got " + std::string(xlsb::ErrorCode(result)));
    Check(result.table.rows.empty() && result.report.sheets.empty(), what + ": a failure carried content");
    Check(!xlsb::ErrorMessage(result).empty(), what + ": no message");
}
void Accepted(const xlsb::DecodeResult& result, const std::string& what) { Check(bool(result), what + ": " + std::string(xlsb::ErrorCode(result))); }
void Cell(const xlsb::DecodeResult& r, std::size_t row, std::size_t column, CellKind kind, const std::string& value, const std::string& formatted = {}) {
    Check(row < r.table.rows.size() && column < r.table.columns, "cell outside the table");
    const auto& cell = r.table.rows[row][column];
    Check(cell.kind == kind && cell.value == value && cell.formatted == formatted,
        "cell " + std::to_string(row) + "," + std::to_string(column) + ": got '" + cell.value + "' ('" + cell.formatted + "'), expected '" + value + "'");
}

// ---- Values ----
void CellRecords() {
    Book book;
    book.strings = Rec(159, Le(2, 8)) + Rec(19, Le(0, 1) + Wide(u"shared"))
        + Rec(19, Le(3, 1) + Wide(u"\u6771\u4eac \U0001F600") + Le(1, 4) + Le(0, 4) + Wide(u"\u30c8\u30a6") + Le(1, 4) + Le(0, 10)) + Rec(160);
    const auto rk = [](std::uint32_t value) { return Le(value, 4); };
    const auto high = [](double value) { return static_cast<std::uint32_t>(std::bit_cast<std::uint64_t>(value) >> 32); };
    book.sheet = Grid(
        Row(0) + Rec(1, At(0)) + Rec(2, At(1) + rk((7u << 2) | 2)) + Rec(2, At(2) + rk((12345u << 2) | 3)) + Rec(2, At(3) + rk(static_cast<std::uint32_t>(-5) << 2 | 2))
        + Rec(2, At(4) + rk(high(0.5))) + Rec(2, At(5) + rk(high(50.0) | 1)) + Rec(2, At(6) + rk(0x80000002u)) + Rec(2, At(7) + rk(0x7ffffffeu))
        + Row(1) + Rec(3, At(0) + Le(7, 1)) + Rec(4, At(1) + Le(1, 1)) + Rec(5, At(2) + F64(0.1)) + Rec(6, At(3) + Wide(u"inline"))
        + Rec(7, At(4) + Le(0, 4)) + Rec(7, At(5) + Le(1, 4)) + Rec(62, At(6) + Le(1, 1) + Wide(u"rich") + Le(1, 4) + Le(0, 4)) + Rec(4, At(7) + Le(0, 1))
        + Row(2, true) + Rec(8, At(0) + Wide(u"f\u00fc") + formula) + Rec(9, At(1) + F64(-2.5) + formula) + Rec(10, At(2) + Le(1, 1) + formula)
        + Rec(11, At(3) + Le(0x2a, 1) + formula) + Rec(8, At(4) + Wide(u"") + formula) + Rec(6, At(5) + Wide(u""))
        // Short cells follow the previous cell; the first of a row is in column A.
        + Row(4) + Rec(18, Le(0, 4) + Le(0, 4)) + Rec(13, Le(0, 4) + rk((9u << 2) | 2)) + Rec(12, Le(0, 4)) + Rec(15, Le(0, 4) + Le(1, 1))
        + Rec(16, Le(0, 4) + F64(1e300)) + Rec(17, Le(0, 4) + Wide(u"s")) + Rec(14, Le(0, 4) + Le(0x24, 1)) + Rec(2, At(7) + rk(6)),
        Rec(177, Le(2, 4)) + Rec(176, Range(0, 1, 0, 27)) + Rec(176, Range(5, 1048575, 2, 16383)) + Rec(178) + Rec(494, Range(0, 0, 0, 0)),
        Rec(148, Range(0, 0, 0, 0)) + Rec(390) + Rec(60, Le(2, 4) + Le(4, 4) + Le(0, 8) + Le(1, 2)) + Rec(60, Le(5, 4) + Le(9, 4) + Le(0, 8) + Le(2, 2)) + Rec(391));
    const auto r = book.Read();
    Accepted(r, "cell records");
    Check(r.table.rows.size() == 5 && r.table.columns == 8 && r.report.rows == 5 && r.report.columns == 8, "table size");
    for (const auto& row : r.table.rows) Check(row.size() == 8, "ragged row");
    Cell(r, 0, 0, CellKind::empty, ""); Cell(r, 0, 1, CellKind::number, "7"); Cell(r, 0, 2, CellKind::number, "123.45"); Cell(r, 0, 3, CellKind::number, "-5");
    Cell(r, 0, 4, CellKind::number, "0.5"); Cell(r, 0, 5, CellKind::number, "0.5"); Cell(r, 0, 6, CellKind::number, "-536870912"); Cell(r, 0, 7, CellKind::number, "536870911");
    Cell(r, 1, 0, CellKind::error, "#DIV/0!"); Cell(r, 1, 1, CellKind::boolean, "TRUE", "1"); Cell(r, 1, 2, CellKind::number, "0.1"); Cell(r, 1, 3, CellKind::text, "inline");
    Cell(r, 1, 4, CellKind::text, "shared"); Cell(r, 1, 5, CellKind::text, "\xe6\x9d\xb1\xe4\xba\xac \xf0\x9f\x98\x80"); Cell(r, 1, 6, CellKind::text, "rich"); Cell(r, 1, 7, CellKind::boolean, "FALSE", "0");
    Cell(r, 2, 0, CellKind::text, "f\xc3\xbc"); Cell(r, 2, 1, CellKind::number, "-2.5"); Cell(r, 2, 2, CellKind::boolean, "TRUE", "1"); Cell(r, 2, 3, CellKind::error, "#N/A");
    Cell(r, 2, 4, CellKind::empty, ""); Cell(r, 2, 5, CellKind::empty, ""); Cell(r, 3, 0, CellKind::empty, "");
    Cell(r, 4, 0, CellKind::text, "shared"); Cell(r, 4, 1, CellKind::number, "9"); Cell(r, 4, 2, CellKind::empty, ""); Cell(r, 4, 3, CellKind::boolean, "TRUE", "1");
    Cell(r, 4, 4, CellKind::number, "1e+300"); Cell(r, 4, 5, CellKind::text, "s"); Cell(r, 4, 6, CellKind::error, "#NUM!"); Cell(r, 4, 7, CellKind::number, "1");
    Check(r.report.formulas == 5 && r.report.richTextCells == 2 && r.report.phoneticCells == 1 && r.report.hiddenRows == 1 && r.report.hiddenColumns == 3 && r.report.hyperlinks == 1, "report counts");
    Check(r.report.mergedRanges.size() == 2 && xlsb::RangeName(r.report.mergedRanges[0]) == "A1:AB2" && xlsb::RangeName(r.report.mergedRanges[1]) == "C6:XFD1048576", "merged ranges");

    const std::pair<int, const char*> codes[] = {{0, "#NULL!"}, {7, "#DIV/0!"}, {0xf, "#VALUE!"}, {0x17, "#REF!"}, {0x1d, "#NAME?"}, {0x24, "#NUM!"}, {0x2a, "#N/A"},
        {0x2b, "#GETTING_DATA"}, {0x2c, "#SPILL!"}, {0x31, "#CALC!"}};
    for (const auto& [code, text] : codes) {
        book.sheet = Grid(Row(0) + Rec(3, At(0) + Le(static_cast<std::uint64_t>(code), 1)));
        Cell(book.Read(), 0, 0, CellKind::error, text);
    }
}
void Numbers() {
    const std::pair<double, const char*> cases[] = {{0, "0"}, {-0.0, "0"}, {100000, "100000"}, {1e16, "10000000000000000"}, {1e17, "1e+17"}, {1e-5, "0.00001"}, {1e-6, "1e-06"},
        {0.1 + 0.2, "0.30000000000000004"}, {123456789012345678.0, "1.2345678901234568e+17"}, {-1.5, "-1.5"}, {5e-324, "5e-324"}, {1.7976931348623157e308, "1.7976931348623157e+308"}};
    Book book;
    std::string cells = Row(0);
    std::uint32_t column = 0;
    for (const auto& [value, text] : cases) cells += Rec(5, At(column++) + F64(value));
    book.sheet = Grid(cells);
    const auto r = book.Read();
    Accepted(r, "numbers");
    column = 0;
    for (const auto& [value, text] : cases) {
        Cell(r, 0, column, CellKind::number, text);
        Check(std::strtod(r.table.rows[0][column++].value.c_str(), nullptr) == value, "number does not read back");
    }
}
void Dates() {
    struct Case { const char16_t* code; double serial; const char* iso; const char* iso1904; };
    const Case cases[] = {
        {u"yyyy-mm-dd", 45292, "2024-01-01", "2028-01-02"}, {u"yyyy-mm-dd", 1, "1900-01-01", "1904-01-02"}, {u"yyyy-mm-dd", 59, "1900-02-28", "1904-02-29"},
        {u"yyyy-mm-dd", 60, nullptr, "1904-03-01"}, {u"yyyy-mm-dd", 61, "1900-03-01", "1904-03-02"}, {u"yyyy-mm-dd", 0, nullptr, "1904-01-01"}, {u"yyyy-mm-dd", -1, nullptr, nullptr},
        {u"yyyy-mm-dd", 2958465, "9999-12-31", nullptr}, {u"yyyy-mm-dd", 2958466, nullptr, nullptr}, {u"yyyy-mm-dd", 1e300, nullptr, nullptr},
        {u"d/m/yy h:mm", 45292.5, "2024-01-01T12:00:00", "2028-01-02T12:00:00"}, {u"d/m/yy h:mm", 45292, "2024-01-01T00:00:00", "2028-01-02T00:00:00"},
        {u"yyyy", 45292.25, "2024-01-01T06:00:00", "2028-01-02T06:00:00"}, {u"h:mm:ss", 0.75, "18:00:00", "18:00:00"}, {u"mm:ss.000", 0.0000116782407407407, "00:00:01.009", "00:00:01.009"},
        {u"[h]:mm", 1.5, "36:00:00", "36:00:00"}, {u"[mm]:ss.0", 0.5, "12:00:00", "12:00:00"}, {u"[ss]", 100, "2400:00:00", "2400:00:00"}, {u"[h]:mm", -1, nullptr, nullptr},
        {u"h:mm", 1.5, "1900-01-01T12:00:00", "1904-01-02T12:00:00"}, {u"[$-409]mmm", 45292, "2024-01-01", "2028-01-02"}, {u"[$-F400]h:mm:ss AM/PM", 0.5, "12:00:00", "12:00:00"},
        {u"[Magenta]0.00", 45292, nullptr, nullptr}, {u"\"day\" 0", 45292, nullptr, nullptr}, {u"0.00E+00", 45292, nullptr, nullptr}, {u"General", 45292, nullptr, nullptr},
        {u"0_d;yyyy", 45292, nullptr, nullptr}, {u"\\d0", 45292, nullptr, nullptr}, {u"ggge", 45292, "2024-01-01", "2028-01-02"}, {u"@", 45292, nullptr, nullptr},
        {u"yyyy\"\u5e74\"m\"\u6708\"", 45292, "2024-01-01", "2028-01-02"}, {u"#,##0.00 [$\u20ac-407]", 45292, nullptr, nullptr}, {u"", 45292, nullptr, nullptr}};
    std::vector<std::u16string> codes;
    std::string cells;
    for (const auto& c : cases) {
        cells += Row(static_cast<std::uint32_t>(codes.size()));
        codes.push_back(c.code);
        cells += Rec(5, At(0, static_cast<std::uint32_t>(codes.size()) | 0x01000000u) + F64(c.serial)); // The flag byte is not part of the style.
    }
    Book book;
    book.styles = Book::Styles(codes);
    book.sheet = Grid(cells);
    for (const bool date1904 : {false, true}) {
        book.workbook = Rec(131) + Rec(153, Le(date1904, 4) + Le(0, 4) + Wide(u"")) + Bundle(u"Data", u"rId1") + Rec(132);
        const auto r = book.Read();
        Accepted(r, "dates");
        std::uint64_t dates = 0;
        for (std::size_t i = 0; i < std::size(cases); ++i) {
            const auto* iso = date1904 ? cases[i].iso1904 : cases[i].iso;
            const auto& cell = r.table.rows[i][0];
            if (iso) { ++dates; Check(cell.kind == CellKind::date && cell.value == iso && std::strtod(cell.formatted.c_str(), nullptr) == cases[i].serial, "date case " + std::to_string(i) + ": " + cell.value); }
            else Check(cell.kind == CellKind::number && cell.formatted.empty() && std::strtod(cell.value.c_str(), nullptr) == cases[i].serial, "number case " + std::to_string(i) + ": " + cell.value);
        }
        Check(r.report.date1904 == date1904 && r.report.dates == dates && r.report.datesNotRepresentable == (date1904 ? 5u : 6u), "date counts " + std::to_string(r.report.datesNotRepresentable));
    }
    // Built-in ids, of which the file never states a code.
    std::vector<std::uint32_t> ids;
    for (std::uint32_t id = 0; id < 90; ++id) ids.push_back(id);
    book = Book();
    book.styles = Book::Styles({}, ids);
    cells.clear();
    for (std::uint32_t id = 0; id < 90; ++id) cells += Row(id) + Rec(2, At(0, id + 1) + Le((45292u << 2) | 2, 4)) + Rec(5, At(1, id + 1) + F64(0.5));
    cells += Row(90) + Rec(2, At(0, 5000) + Le(6, 4)); // A style that does not exist: a plain number.
    book.sheet = Grid(cells);
    const auto r = book.Read();
    Accepted(r, "built-in formats");
    const auto in = [](std::uint32_t id, std::initializer_list<std::pair<std::uint32_t, std::uint32_t>> ranges) {
        for (const auto& [low, high] : ranges) if (id >= low && id <= high) return true;
        return false;
    };
    for (std::uint32_t id = 0; id < 90; ++id) {
        const bool any = in(id, {{14, 22}, {27, 36}, {45, 47}, {50, 58}, {71, 81}}), clock = in(id, {{18, 21}, {32, 35}, {45, 47}, {55, 56}, {75, 76}, {78, 80}});
        Check((r.table.rows[id][0].kind == CellKind::date) == any, "built-in id " + std::to_string(id));
        Check((r.table.rows[id][1].value == "12:00:00") == clock, "built-in time id " + std::to_string(id));
    }
    Cell(r, 90, 0, CellKind::number, "1");
}
void Text() {
    Book book;
    const std::u16string lone{char16_t(0xd800), u'a', char16_t(0xdc00), char16_t(0xd83d)};
    book.sheet = Grid(Row(0) + Rec(6, At(0) + Wide(lone)) + Rec(6, At(1) + Wide(u"\ufeffa\r\n\tb\u07ff\u0800")) + Rec(6, At(2) + Wide(std::u16string(40000, u'x'))));
    const auto r = book.Read();
    Accepted(r, "text");
    Cell(r, 0, 0, CellKind::text, "\xef\xbf\xbd" "a" "\xef\xbf\xbd\xef\xbf\xbd");
    Cell(r, 0, 1, CellKind::text, "\xef\xbb\xbf" "a\r\n\tb\xdf\xbf\xe0\xa0\x80");
    Cell(r, 0, 2, CellKind::text, std::string(40000, 'x')); // A three-byte record size.
    Check(r.report.replacedCharacters == 3, "replacement count");
}
void Sheets() {
    Book book;
    const std::string macro = "http://schemas.microsoft.com/office/2006/relationships/xlMacrosheet";
    book.workbook = Rec(131) + Rec(153, Le(0, 8) + Wide(u"")) + Rec(143) + Bundle(u"Chart", u"c") + Bundle(u"Secret", u"h", 1) + Bundle(u"Very", u"v", 2) + Bundle(u"Shown", u"rId1")
        + Bundle(u"1", u"n") + Bundle(u"Macro", u"m") + Bundle(u"Dialog", u"d") + Rec(156, Le(0, 4) + Le(9, 4) + Le(0xffffffff, 4) + Wide(u"Module")) + Rec(144) + Rec(39, "x") + Rec(39, "y") + Rec(132);
    for (const Rel& rel : std::vector<Rel>{{"c", "chartsheet", "chartsheets/sheet1.bin"}, {"h", "worksheet", "worksheets/h.bin"}, {"v", "worksheet", "worksheets/v.bin"}, {"n", "worksheet", "./worksheets/../worksheets/N.bin"},
             {"m", macro, "macrosheets/sheet1.bin"}, {"d", "dialogsheet", "dialogsheets/sheet1.bin"}, {"x", "http://example.com/other", "http://example.com/", true}, {"p", "vbaProject", "vbaProject.bin"}})
        book.related.push_back(rel);
    const auto one = [](std::u16string_view text) { return Grid(Row(0) + Rec(6, At(0) + Wide(text))); };
    book.sheet = one(u"shown");
    book.more = {{"xl/worksheets/h.bin", one(u"hidden")}, {"xl/worksheets/v.bin", one(u"very")}, {"xl/worksheets/n.bin", one(u"digit")},
        {"xl/worksheets/_rels/sheet1.bin.rels", Rels({{"a", "comments", "../comments1.bin"}, {"b", "drawing", "../drawings/drawing1.xml"}, {"e", "hyperlink", "http://example.com", true}})},
        {"xl/comments1.bin", Rec(628) + Rec(635, Le(0, 36)) + Rec(636) + Rec(635, Le(0, 36)) + Rec(636) + Rec(629)}};
    auto r = book.Read();
    Accepted(r, "sheet list");
    Cell(r, 0, 0, CellKind::text, "shown");
    const auto& report = r.report;
    Check(report.sheets.size() == 8 && report.selectedSheet == 3 && report.sheets[1].state == tabular::SheetState::hidden && report.sheets[2].state == tabular::SheetState::very_hidden, "sheet states");
    Check(report.sheets[0].kind == xlsb::SheetKind::chart && report.sheets[5].kind == xlsb::SheetKind::macro && report.sheets[6].kind == xlsb::SheetKind::dialog && report.sheets[7].kind == xlsb::SheetKind::other, "sheet kinds");
    Check(report.comments == 2 && report.drawings == 1 && report.definedNames == 2 && report.macros, "dropped content counts");
    using By = xlsb::SheetSelector::By;
    const auto value = [&](const xlsb::SheetSelector& selector) { const auto read = book.Read(selector); Accepted(read, "selection"); return read.table.rows[0][0].value; };
    Check(value({By::index, 1, {}}) == "hidden" && value({By::name, 0, "Very"}) == "very" && value({By::any, 0, "Secret"}) == "hidden", "sheet selection");
    Check(value({By::any, 0, "1"}) == "digit" && value({By::any, 0, "3"}) == "shown" && value({By::name, 0, "1"}) == "digit", "sheet name before index");
    for (const std::uint32_t index : {0u, 5u, 6u, 7u}) Refused(book, Error::sheet_unsupported, "sheet without cells", {By::index, index, {}});
    Refused(book, Error::sheet_not_found, "index", {By::index, 8, {}});
    for (const char* name : {"shown", "8", "-1", "3 ", "4294967296", ""}) Refused(book, Error::sheet_not_found, "name", {By::any, 0, name});
    Refused(book, Error::sheet_not_found, "digits as a name", {By::name, 0, "3"});
    book = Book();
    book.workbook = Rec(131) + Bundle(u"H", u"rId1", 1) + Rec(132);
    Accepted(book.Read(), "only a hidden sheet");
    Check(book.Read().table.rows.empty() && book.Read().table.columns == 0, "empty sheet");
    book.workbook = Rec(131) + Rec(132);
    Refused(book, Error::sheet_not_found, "no sheets");
    book = Book(); // The pre-release sheet record.
    book.workbook = Rec(131) + Rec(156, Le(0, 8) + Le(1, 4) + Wide(u"rId1") + Wide(u"Old")) + Rec(132);
    Accepted(book.Read(), "pre-release workbook");
    Check(book.Read().report.sheets[0].name == "Old", "pre-release sheet name");
    // Strict relationship types, no shared strings, no styles.
    book = Book();
    book.package[0].type = "http://purl.oclc.org/ooxml/officeDocument/relationships/officeDocument";
    book.related = {{"rId1", "http://purl.oclc.org/ooxml/officeDocument/relationships/worksheet", "/xl/worksheets/sheet1.bin"}};
    Accepted(book.Read(), "strict relationships");
}
void Rejections() {
    const auto cells = [](const std::string& data) { Book book; book.sheet = Grid(data); return book; };
    for (const double bad : {std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()})
        Refused(cells(Row(0) + Rec(5, At(0) + F64(bad))), Error::invalid_number, "not finite");
    Refused(cells(Row(0) + Rec(2, At(0) + Le(0x7ff00000u, 4))), Error::invalid_number, "RK infinity");
    Refused(cells(Row(0) + Rec(3, At(0) + Le(1, 1))), Error::invalid_error_code, "error code");
    Refused(cells(Row(0) + Rec(7, At(0) + Le(0, 4))), Error::string_index, "string index");
    Refused(cells(Row(0) + Rec(4, At(0) + Le(2, 1))), Error::malformed_worksheet, "boolean");
    Refused(cells(Rec(4, At(0) + Le(1, 1))), Error::malformed_worksheet, "cell before a row");
    Refused(cells(Row(1048576)), Error::malformed_worksheet, "row outside the grid");
    Refused(cells(Row(0) + Rec(1, At(16384))), Error::malformed_worksheet, "column outside the grid");
    Refused(cells(Row(0) + Rec(4, At(16383) + Le(1, 1)) + Rec(12, Le(0, 4))), Error::malformed_worksheet, "short cell outside the grid");
    Refused(cells(Row(0) + Rec(4, At(1) + Le(1, 1)) + Rec(4, At(1) + Le(1, 1))), Error::duplicate_cell, "duplicate cell");
    Refused(cells(Row(0) + Rec(4, At(1) + Le(1, 1)) + Row(0) + Rec(4, At(1) + Le(1, 1))), Error::duplicate_cell, "duplicate row and cell");
    Accepted(cells(Row(0) + Rec(4, At(1) + Le(1, 1)) + Rec(1, At(1)) + Rec(4, At(0) + Le(1, 1))).Read(), "blank repeat and unordered columns");
    // Every record that is read, cut by one byte.
    for (const auto& [type, data] : std::vector<std::pair<std::uint32_t, std::string>>{{1, At(0)}, {2, At(0) + Le(2, 4)}, {3, At(0) + Le(7, 1)}, {4, At(0) + Le(1, 1)}, {5, At(0) + F64(1)},
             {6, At(0) + Wide(u"a")}, {62, At(0) + Le(3, 1) + Wide(u"a") + Le(1, 4) + Le(0, 4) + Wide(u"b") + Le(1, 4) + Le(0, 10)}, {8, At(0) + Wide(u"a") + formula}, {9, At(0) + F64(1) + formula},
             {10, At(0) + Le(1, 1) + formula}, {11, At(0) + Le(7, 1) + formula}, {12, Le(0, 4)}, {13, Le(0, 8)}, {16, Le(0, 4) + F64(1)}, {17, Le(0, 4) + Wide(u"a")}}) {
        Accepted(cells(Row(0) + Rec(type, data)).Read(), "whole record " + std::to_string(type));
        for (std::size_t cut = 0; cut < data.size(); ++cut)
            Refused(cells(Row(0) + Rec(type, data.substr(0, cut))), Error::malformed_worksheet, "short record " + std::to_string(type));
    }
    Book book;
    for (const auto& range : {Range(1, 0, 0, 0), Range(0, 0, 1, 0), Range(0, 1048576, 0, 0), Range(0, 0, 0, 16384), Range(0, 0, 0, 0).substr(1)}) {
        book.sheet = Grid("", Rec(176, range));
        Refused(book, Error::malformed_worksheet, "merged range");
    }
    // A part must be complete and must be what it claims.
    for (const auto& [sheet, error] : std::vector<std::pair<std::string, Error>>{{"", Error::malformed_worksheet}, {Rec(129), Error::malformed_worksheet}, {Rec(129) + Rec(145) + Rec(130), Error::malformed_worksheet},
             {Rec(131) + Rec(132), Error::malformed_worksheet}, {Grid("") + Rec(1), Error::malformed_worksheet}, {Grid("", Rec(145)), Error::malformed_worksheet}, {Grid("", Rec(146)), Error::malformed_worksheet},
             {Grid("", Rec(36)), Error::malformed_worksheet}, {Grid("", Rec(35)), Error::malformed_worksheet}, {Rec(129) + "\x91", Error::malformed_record}, {Rec(129) + "\x91\x81", Error::malformed_record},
             {Rec(129) + "\x01", Error::malformed_record}, {Rec(129) + "\x01\x05zz", Error::malformed_record}, {Rec(129) + "\x01\xff\xff\xff\xff\x01", Error::malformed_record}}) {
        book.sheet = sheet;
        Refused(book, error, "worksheet framing");
    }
    book.sheet = Grid(Row(0), Rec(35, Le(0, 4)) + Rec(35, Le(0, 4)) + Rec(176, "") + Rec(130) + Rec(36) + Rec(36)); // Future records are skipped whole.
    Accepted(book.Read(), "future records");
    book.sheet = Rec(129) + Rec(130);
    Refused(book, Error::malformed_worksheet, "no cell table");
    book = Book(); book.strings = Rec(159);
    Refused(book, Error::malformed_strings, "unterminated strings");
    book.strings = Rec(159) + Rec(19, Le(0, 1) + Le(0xffffffff, 4)) + Rec(160);
    Refused(book, Error::malformed_strings, "string length");
    book.strings = Rec(159) + Rec(19, Le(1, 1) + Wide(u"a") + Le(0xffffffff, 4)) + Rec(160);
    Refused(book, Error::malformed_strings, "run count");
    book = Book(); book.styles = Rec(278) + Rec(44, Le(164, 2) + Le(9, 4)) + Rec(279);
    Refused(book, Error::malformed_styles, "format code length");
    book.styles = Rec(278) + Rec(617) + Rec(47, Le(0, 3)) + Rec(618) + Rec(279);
    Refused(book, Error::malformed_styles, "short cell format");
    book = Book(); book.workbook = Rec(131) + Rec(153) + Rec(132);
    Refused(book, Error::malformed_workbook, "short workbook properties");
    book.workbook = Rec(131) + Bundle(u"A", u"rId1", 3) + Rec(132);
    Refused(book, Error::malformed_workbook, "sheet state");
    book.workbook = Rec(131) + Bundle(u"A", u"rId9") + Rec(132);
    Refused(book, Error::package_invalid, "unknown sheet relationship");
    // Package.
    book = Book(); book.workbook = "<?xml version=\"1.0\"?><workbook/>";
    Refused(book, Error::xml_workbook, "XML workbook");
    book.workbook = "<?xml version=\"1.0\"?><w:document/>";
    Refused(book, Error::not_workbook, "another XML package");
    book.workbook = "";
    Refused(book, Error::malformed_workbook, "empty workbook part");
    book = Book(); book.package.clear();
    Refused(book, Error::not_workbook, "no main part");
    book = Book(); book.package.push_back({"rId2", "officeDocument", "xl/workbook.bin"});
    Refused(book, Error::package_invalid, "two main parts");
    book = Book(); book.package[0].target = "xl/absent.bin";
    Refused(book, Error::missing_part, "missing workbook");
    for (const char* target : {"../../x.bin", "a\\b.bin", "http://example.com/x.bin", "", "#f"}) {
        book = Book(); book.related[0].target = target;
        Refused(book, Error::package_invalid, std::string("target ") + target);
    }
    book = Book(); book.related[0].target = "/.."; // Above the root.
    Refused(book, Error::package_invalid, "target above the root");
    book = Book(); book.related[0].target = "worksheets/none.bin";
    Refused(book, Error::missing_part, "missing worksheet");
    book = Book(); book.related[1].target = "none.bin";
    Refused(book, Error::missing_part, "missing strings");
    book = Book(); book.related[0].external = true;
    Refused(book, Error::package_invalid, "external worksheet");
    book = Book(); book.related.push_back(book.related[0]);
    Refused(book, Error::package_invalid, "duplicate relationship id");

    for (const std::size_t part : {1u, 2u}) { // Which of two string or style tables applies is unknowable.
        book = Book(); book.related.push_back({"rId9", book.related[part].type, book.related[part].target});
        Refused(book, Error::package_invalid, "two " + book.related[part].type + " parts");
    }

    const auto raw = [](std::string_view bytes) { return xlsb::Decode(kit::AsBytes(bytes)); };
    std::string ole("\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8);
    ole.resize(1536);
    Check(raw(ole).error == Error::ole_compound_file, "legacy workbook");
    for (const char c : std::string_view("EncryptedPackage")) { ole.push_back(c); ole.push_back('\0'); }
    Check(raw(ole).error == Error::package_encrypted, "encrypted workbook");
    Check(xlsb::ErrorCode(raw("not a workbook at all, just text")) == "zip_not_archive", "text file");
    Check(!raw(""), "empty input");
}
void LimitBoundaries() {
    Book book;
    book.strings = Rec(159) + Rec(19, Le(0, 1) + Wide(u"\u00e9\u00e9")) + Rec(19, Le(0, 1) + Wide(u"b")) + Rec(160);
    book.styles = Book::Styles({u"0", u"yyyy"}); // Three cell formats, two number formats.
    // A2 (4 bytes of UTF-8) and C3 (1 byte): 3 x 3 cells and 5 bytes of text.
    book.sheet = Grid(Row(1) + Rec(7, At(0) + Le(0, 4)) + Row(2) + Rec(7, At(2) + Le(1, 4)) + Row(900) + Rec(1, At(900)), Rec(176, Range(0, 1, 0, 1)) + Rec(176, Range(3, 4, 0, 1)));
    const auto source = book.Zip().size();
    std::uint64_t expanded = 0;
    {
        kit::ZipReader zip;
        const auto bytes = book.Zip();
        Check(zip.Open(bytes) == arken::document::v1::Error::none, "test archive");
        for (const auto& member : zip.Members()) if (member.name != "[Content_Types].xml") expanded += member.expandedBytes;
    }
    const std::uint64_t model = 3 * (3 * sizeof(tabular::TableCell) + sizeof(std::vector<tabular::TableCell>)) + 5;
    const auto boundary = [&](auto member, std::uint64_t exact, Error error, const std::string& what) {
        xlsb::Limits limits;
        using Value = std::remove_reference_t<decltype(limits.*member)>;
        limits.*member = static_cast<Value>(exact);
        Accepted(book.Read({}, limits), what + " at the limit");
        limits.*member = static_cast<Value>(exact - 1);
        const auto r = book.Read({}, limits);
        Check(r.error == error && r.table.rows.empty(), what + " over the limit: " + std::string(xlsb::ErrorCode(r)));
    };
    boundary(&xlsb::Limits::maximumSourceBytes, source, Error::source_limit, "source");
    boundary(&xlsb::Limits::maximumExpandedBytes, expanded, Error::container, "expanded");
    boundary(&xlsb::Limits::maximumPackageEntries, 7, Error::container, "entries");
    boundary(&xlsb::Limits::maximumSheets, 1, Error::sheet_limit, "sheets");
    boundary(&xlsb::Limits::maximumRows, 3, Error::row_limit, "rows");
    boundary(&xlsb::Limits::maximumColumns, 3, Error::column_limit, "columns");
    boundary(&xlsb::Limits::maximumCells, 9, Error::cell_limit, "cells");
    boundary(&xlsb::Limits::maximumCellBytes, 4, Error::cell_size_limit, "cell bytes");
    boundary(&xlsb::Limits::maximumTextBytes, 5, Error::text_limit, "text");
    boundary(&xlsb::Limits::maximumModelBytes, model, Error::model_limit, "model");
    boundary(&xlsb::Limits::maximumSharedStrings, 2, Error::string_limit, "strings");
    boundary(&xlsb::Limits::maximumStyles, 3, Error::style_limit, "styles");
    boundary(&xlsb::Limits::maximumMergedRanges, 2, Error::merge_limit, "merged ranges");
    // One far cell must not allocate the grid.
    book.sheet = Grid(Row(1048575) + Rec(4, At(16383) + Le(1, 1)));
    Refused(book, Error::cell_limit, "far cell");
    // A long string shared by many cells is charged once per use.
    book.strings = Rec(159) + Rec(19, Le(0, 1) + Wide(std::u16string(1000000, u'x'))) + Rec(160);
    std::string cells = Row(0);
    for (std::uint32_t c = 0; c < 100; ++c) cells += Rec(7, At(c) + Le(0, 4));
    book.sheet = Grid(cells);
    Refused(book, Error::text_limit, "repeated long string");
}
Buffer Rich() {
    Book book;
    book.strings = Rec(159, Le(1, 8)) + Rec(19, Le(1, 1) + Wide(u"shared \u6771") + Le(1, 4) + Le(0, 4)) + Rec(160);
    book.styles = Book::Styles({u"yyyy-mm-dd"});
    book.sheet = Grid(Row(0) + Rec(7, At(0) + Le(0, 4)) + Rec(2, At(1, 1) + Le((45292u << 2) | 2, 4)) + Rec(5, At(2) + F64(1.25)) + Row(1) + Rec(8, At(0) + Wide(u"abc") + formula)
        + Rec(9, At(1) + F64(3) + formula) + Rec(11, At(2) + Le(7, 1) + formula) + Rec(16, Le(0, 4) + F64(2)), Rec(176, Range(0, 1, 0, 1)));
    return book.Zip();
}
bool Same(const xlsb::DecodeResult& a, const xlsb::DecodeResult& b) { return a.error == b.error && a.package == b.package && a.table.columns == b.table.columns && a.table.rows == b.table.rows; }
void Sweeps() {
    const auto source = Rich();
    const auto whole = xlsb::Decode(source);
    Accepted(whole, "sweep source");
    Check(Same(whole, xlsb::Decode(source)), "decoding is not deterministic");
    for (std::size_t cut = 0; cut < source.size(); ++cut) {
        const Buffer part(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(cut)); // Its own allocation, for AddressSanitizer.
        const auto r = xlsb::Decode(part);
        Check(!r && r.table.rows.empty(), "truncated package accepted");
        Check(!xlsb::LooksLikeXlsb(part), "truncated package sniffed");
    }
    // Truncation inside each part, where no checksum helps.
    Book book;
    book.sheet = Grid(Row(0) + Rec(6, At(0) + Wide(u"a")), Rec(176, Range(0, 0, 0, 0)));
    book.styles = Book::Styles({u"yyyy"});
    book.strings = Rec(159, Le(1, 8)) + Rec(19, Le(0, 1) + Wide(u"a")) + Rec(160);
    for (auto part : {&Book::workbook, &Book::strings, &Book::styles, &Book::sheet}) {
        const auto text = book.*part;
        for (std::size_t cut = 0; cut < text.size(); ++cut) {
            auto shortened = book;
            shortened.*part = text.substr(0, cut);
            Check(!shortened.Read(), "truncated part accepted");
        }
    }
    // Mutations of the parts (valid checksums) and of the package bytes.
    std::uint32_t seed = 20261222;
    const auto random = [&](std::size_t bound) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed % bound; };
    unsigned accepted = 0;
    Book base;
    base.sheet = Grid(Row(0) + Rec(7, At(0) + Le(0, 4)) + Rec(2, At(1, 1) + Le((45292u << 2) | 2, 4)) + Rec(5, At(2, 1) + F64(1.25)) + Rec(62, At(3) + Le(3, 1) + Wide(u"a") + Le(1, 4) + Le(0, 4) + Wide(u"b") + Le(1, 4) + Le(0, 10))
        + Row(1) + Rec(8, At(0) + Wide(u"abc") + formula) + Rec(9, At(1) + F64(3) + formula) + Rec(16, Le(0, 4) + F64(2)), Rec(176, Range(0, 1, 0, 1)));
    base.styles = book.styles; base.strings = book.strings;
    for (unsigned round = 0; round < 20000; ++round) {
        auto mutated = base;
        std::string* const parts[] = {&mutated.sheet, &mutated.sheet, &mutated.strings, &mutated.styles, &mutated.workbook};
        auto& part = *parts[random(5)];
        for (std::size_t edits = 1 + random(3); edits; --edits) {
            const auto at = random(part.size());
            switch (random(4)) {
                case 0: part[at] = static_cast<char>(random(256)); break;
                case 1: part[at] = static_cast<char>(part[at] ^ (1 << random(8))); break;
                case 2: part.erase(at, 1 + random(4)); break;
                default: part.insert(at, 1 + random(4), static_cast<char>(random(2) ? 0xff : random(256))); break;
            }
            if (part.empty()) part = "x";
        }
        const auto r = mutated.Read();
        accepted += bool(r);
        Check(bool(r) || (r.table.rows.empty() && !xlsb::ErrorCode(r).empty()), "mutation gave a partial result");
        for (const auto& row : r.table.rows) if (row.size() != r.table.columns) Check(false, "mutation gave a ragged table");
    }
    Check(accepted > 500 && accepted < 19500, "mutations are not useful: " + std::to_string(accepted));
    for (unsigned round = 0; round < 20000; ++round) {
        auto mutated = source;
        for (std::size_t edits = 1 + random(4); edits; --edits) mutated[random(mutated.size())] = static_cast<std::byte>(random(256));
        const auto r = xlsb::Decode(mutated);
        Check(bool(r) || r.table.rows.empty(), "mutation gave a partial result");
        (void)xlsb::LooksLikeXlsb(mutated);
    }
}
void Registry() {
    registry::Registry formats;
    arken_fmt_xlsb_register(formats);
    // The table encoders live in the converter; a stand-in proves the route.
    formats.addFormat({"probe", "Probe", "table", {"probe"}, "text/plain", {}});
    formats.addEncoder({"probe", "table", {}, [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        const auto written = tabular::WriteTable(tabular::TableFormat::json, registry::ModelAs<tabular::Table>(model));
        registry::Encoded result;
        for (const char c : written.text) result.bytes.push_back(static_cast<std::byte>(c));
        return result;
    }, {}});
    const auto* info = formats.format("xlsb");
    Check(info && formats.formatForFileName("Book.XLSB") == info && info->family == "table" && info->mediaType == "application/vnd.ms-excel.sheet.binary.macroEnabled.12", "format information");
    Check(formats.canConvert("xlsb", "probe") && !formats.canConvert("probe", "xlsb"), "decode only");
    Check(!formats.samples().empty(), "sample missing");
    const auto& sample = formats.samples().front().bytes;
    const auto convert = [&](std::initializer_list<std::pair<const char*, const char*>> values, const registry::Limits& limits = {}) {
        registry::Options options;
        for (const auto& [name, value] : values) options.set(name, value);
        return formats.convert("xlsb", "probe", sample, options, limits);
    };
    for (const auto& each : formats.samples()) {
        Check(info->sniff(each.bytes), "sniff rejected its own sample");
        Check(bool(formats.convert("xlsb", "probe", each.bytes)), "sample not converted");
    }
    const auto converted = convert({});
    Check(kit::AsText(converted.bytes) == "[\n[\"item\",\"qty\",\"date\"],\n[\"bolt\",2.5,\"2024-01-01\"]\n]\n", "sample content: " + std::string(kit::AsText(converted.bytes)));
    Check(converted.route == "decode:table:encode" && convert({}).bytes == converted.bytes, "route");
    const auto reported = [&](std::string_view name) { for (const auto& [key, value] : converted.report) if (key == name) return value; return std::string("absent"); };
    Check(reported("rows") == "2" && reported("columns") == "3" && reported("sheet_names") == "Data" && reported("formulas") == "0" && reported("merged_ranges") == "0" && reported("dates") == "1", "report");
    for (const char* option : {"sheet", "sheet_name"}) Check(bool(convert({{option, "Data"}})) && !convert({{option, "Nope"}}) && convert({{option, ""}}).failure->code == "invalid_options", option);
    Check(bool(convert({{"sheet", "0"}})) && bool(convert({{"sheet_index", "0"}})), "sheet by index");
    Check(convert({{"sheet", "1"}}).failure->code == "sheet_not_found" && convert({{"sheet_index", "1"}}).failure->code == "sheet_not_found", "index past the end");
    Check(convert({{"sheet_index", "x"}}).failure->code == "invalid_options" && convert({{"sheet", "0"}, {"sheet_index", "0"}}).failure->code == "invalid_options"
        && convert({{"delimiter", "comma"}}).failure->code == "invalid_options", "invalid options");
    registry::Limits limits;
    limits.maximumItems = 5;
    Check(convert({}, limits).failure->code == "cell_limit", "registry item limit");
    limits = {}; limits.maximumSourceBytes = sample.size() - 1;
    Check(convert({}, limits).failure->code == "source_limit", "registry source limit");
    limits = {}; limits.maximumModelBytes = 100;
    Check(!convert({}, limits), "registry model limit");
    Book other;
    other.workbook = "x";
    Check(!info->sniff(kit::AsBytes("PK\x03\x04 but far too short to be an archive")) && info->sniff(other.Zip()), "sniff reads names only");
}

// ---- Developer modes ----
std::string Json(std::string_view text) {
    std::string out = "\"";
    char buffer[8];
    for (const char c : text)
        if (c == '"' || c == '\\' || static_cast<unsigned char>(c) < 0x20) { std::snprintf(buffer, sizeof buffer, "\\u%04x", static_cast<unsigned>(c)); out += buffer; }
        else out.push_back(c);
    return out + "\"";
}
Buffer Load(const char* path) {
    std::ifstream in(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    const auto bytes = kit::AsBytes(text);
    return {bytes.begin(), bytes.end()};
}
int Dump(const char* path, const char* index) {
    const auto r = xlsb::Decode(Load(path), {xlsb::SheetSelector::By::index, static_cast<std::uint32_t>(std::atoi(index)), {}});
    if (!r) { std::printf("{\"error\":%s}\n", Json(xlsb::ErrorCode(r)).c_str()); return 0; }
    std::string out = "{\"columns\":" + std::to_string(r.table.columns) + ",\"formulas\":" + std::to_string(r.report.formulas) + ",\"hidden_rows\":" + std::to_string(r.report.hiddenRows)
        + ",\"kept\":" + std::to_string(r.report.datesNotRepresentable) + ",\"date1904\":" + (r.report.date1904 ? "true" : "false") + ",\"sheets\":[";
    for (std::size_t i = 0; i < r.report.sheets.size(); ++i) out += (i ? "," : "") + Json(r.report.sheets[i].name);
    out += "],\"merged\":[";
    for (std::size_t i = 0; i < r.report.mergedRanges.size(); ++i) out += (i ? "," : "") + Json(xlsb::RangeName(r.report.mergedRanges[i]));
    out += "],\"rows\":[";
    for (std::size_t y = 0; y < r.table.rows.size(); ++y) {
        out += y ? ",[" : "[";
        for (std::size_t x = 0; x < r.table.columns; ++x) {
            const auto& cell = r.table.rows[y][x];
            out += (x ? ",[" : "[") + std::to_string(int(cell.kind)) + "," + Json(cell.value) + "," + Json(cell.formatted) + "]";
        }
        out += "]";
    }
    std::printf("%s]}\n", out.c_str());
    return 0;
}
int Mutate(const char* path, unsigned rounds) {
    // Rewrites the archive with one damaged part, so that checksums stay valid.
    const auto source = Load(path);
    kit::ZipReader zip;
    if (zip.Open(source) != arken::document::v1::Error::none) return 0;
    std::vector<std::pair<std::string, Buffer>> parts;
    std::vector<std::size_t> binary;
    for (const auto& member : zip.Members()) {
        auto read = zip.Read(member);
        if (!read) return 0;
        if (member.name.ends_with(".bin") && !read.bytes.empty()) binary.push_back(parts.size());
        if (!member.directory) parts.emplace_back(member.name, std::move(read.bytes));
    }
    if (binary.empty()) return 0;
    std::uint32_t seed = 7;
    const auto random = [&](std::size_t bound) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed % bound; };
    unsigned accepted = 0;
    for (unsigned round = 0; round < rounds; ++round) {
        const auto target = binary[random(binary.size())];
        kit::ZipWriter out;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            auto bytes = parts[i].second;
            if (i == target) for (std::size_t edits = 1 + random(4); edits; --edits) bytes[random(bytes.size())] = static_cast<std::byte>(random(256));
            (void)out.Add(parts[i].first, bytes, kit::ZipStorage::stored);
        }
        accepted += bool(xlsb::Decode(out.Finish().bytes));
    }
    std::printf("%u of %u accepted\n", accepted, rounds);
    return 0;
}
}
int main(int argc, char** argv) {
    if (argc == 4 && !std::strcmp(argv[1], "--dump")) return Dump(argv[2], argv[3]);
    if (argc == 4 && !std::strcmp(argv[1], "--mutate")) return Mutate(argv[2], static_cast<unsigned>(std::atoi(argv[3])));
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(xlsb::revision).c_str()); return 0; }
    try {
        CellRecords(); Numbers(); Dates(); Text(); Sheets(); Rejections(); LimitBoundaries(); Sweeps(); Registry();
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("XLSB format checks passed: %u\n", checks);
    return 0;
}
