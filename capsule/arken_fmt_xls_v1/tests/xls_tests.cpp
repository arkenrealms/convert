#include "arken_fmt_xls_v1/src/fixture.hpp"
#include "arken_fmt_xls_v1/xls.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace {
namespace xls = arken::fmt::xls;
namespace tabular = arken::document::v1::tabular;
namespace registry = arken::file_conversion::v1::registry;
using namespace arken::fmt::xls::fixture;
using tabular::CellKind;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
constexpr std::uint32_t biff5 = 0x0500, biff8 = 0x0600;

// ---- Record builders ----
Buffer Cell(std::uint32_t row, std::uint32_t column, std::uint32_t xf = 0) { return Fields({row, column, xf}); }
void Number(Buffer& out, std::uint32_t row, std::uint32_t column, double value, std::uint32_t xf = 0) {
    auto data = Cell(row, column, xf);
    PutDouble(data, value);
    AddRecord(out, 0x203, data);
}
Buffer Latin(std::string_view text, unsigned lengthBytes = 2) {
    Buffer out;
    Put(out, text.size(), lengthBytes);
    Put(out, 0, 1);
    PutText(out, text);
    return out;
}
Buffer Wide(std::u16string_view text) {
    Buffer out;
    Put(out, text.size(), 2);
    Put(out, 1, 1);
    PutWide(out, text);
    return out;
}
Buffer Bytes5(std::string_view text, unsigned lengthBytes = 2) {
    Buffer out;
    Put(out, text.size(), lengthBytes);
    PutText(out, text);
    return out;
}
Buffer operator+(Buffer a, const Buffer& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
void Xf(Buffer& out, std::uint32_t format) {
    auto data = Fields({0, format});
    data.resize(20);
    AddRecord(out, 0xe0, data);
}
void Format(Buffer& out, std::uint32_t id, std::string_view code) { AddRecord(out, 0x41e, Fields({id}) + Latin(code)); }
Buffer FormulaResult(std::uint32_t row, std::uint32_t column, std::uint32_t type, std::uint32_t value) {
    return Cell(row, column) + Fields({type, value, 0, 0xffff}) + Buffer(8);
}
void LabelSst(Buffer& out, std::uint32_t row, std::uint32_t column, std::uint32_t index) {
    auto data = Cell(row, column);
    Put(data, index, 4);
    AddRecord(out, 0xfd, data);
}
xls::DecodeResult Open(const Buffer& bytes) { return xls::Decode(bytes); }
xls::DecodeResult One(const Buffer& globals, const Buffer& records, std::uint32_t version = biff8) {
    return Open(Compound(version == biff8 ? "Workbook" : "Book", Stream(version, globals, {{"S", records}})));
}
void Expect(const xls::DecodeResult& result, std::size_t row, std::size_t column, CellKind kind, std::string_view value,
            std::string_view formatted = {}) {
    if (!result) throw std::runtime_error("decode failed: " + std::string(result.failure->code));
    Check(row < result.table.rows.size() && column < result.table.columns, "cell outside the table");
    const auto& cell = result.table.rows[row][column];
    Check(cell.kind == kind && cell.value == value && cell.formatted == formatted,
        "cell " + std::to_string(row) + "," + std::to_string(column) + " is '" + cell.value + "' / '" + cell.formatted + "', expected '"
            + std::string(value) + "' / '" + std::string(formatted) + "'");
}
void Rejects(const xls::DecodeResult& result, std::string_view code) {
    Check(bool(result.failure), "accepted; expected " + std::string(code));
    Check(result.failure->code == code, "failed as " + std::string(result.failure->code) + "; expected " + std::string(code));
    Check(result.table.rows.empty() && result.report.sheets.empty() && !result.failure->message.empty(), "failure carries a partial result");
}

// ---- Cells ----
void Numbers() {
    const std::pair<double, const char*> values[] = {{0, "0"}, {-0.0, "0"}, {1, "1"}, {-1.5, "-1.5"}, {0.1, "0.1"}, {100000, "100000"},
        {1e20, "100000000000000000000"}, {1e21, "1e+21"}, {1e-5, "0.00001"}, {1.5e-7, "1.5e-07"}, {1.7976931348623157e308, "1.7976931348623157e+308"},
        {5e-324, "5e-324"}, {1234567.891, "1234567.891"}, {0.30000000000000004, "0.30000000000000004"}};
    Buffer records;
    std::uint32_t row = 0;
    for (const auto& [value, text] : values) Number(records, row++, 0, value);
    Number(records, row, 0, std::numeric_limits<double>::quiet_NaN());
    const auto result = One({}, records);
    row = 0;
    for (const auto& [value, text] : values) Expect(result, row++, 0, CellKind::number, text);
    Expect(result, row, 0, CellKind::error, "#NUM!");
    Check(result.details.nonFiniteNumbers == 1, "NaN not counted");

    // RK: integer, integer/100, truncated double, truncated double/100; and MULRK.
    records.clear();
    const auto rk = [](std::uint32_t raw) {
        Buffer data;
        Put(data, raw, 4);
        return data;
    };
    const std::uint32_t minus = static_cast<std::uint32_t>(-12345) << 2;
    const auto high = static_cast<std::uint32_t>(std::bit_cast<std::uint64_t>(2.5) >> 32);
    AddRecord(records, 0x27e, Cell(0, 0) + rk(minus | 2));
    AddRecord(records, 0x27e, Cell(0, 1) + rk(minus | 3));
    AddRecord(records, 0x27e, Cell(0, 2) + rk(high));
    AddRecord(records, 0x27e, Cell(0, 3) + rk(high | 1));
    AddRecord(records, 0xbd, Fields({1, 254, 0}) + rk(7 << 2 | 2) + Fields({0}) + rk(8 << 2 | 2) + Fields({255}));
    const auto rks = One({}, records);
    Expect(rks, 0, 0, CellKind::number, "-12345");
    Expect(rks, 0, 1, CellKind::number, "-123.45");
    Expect(rks, 0, 2, CellKind::number, "2.5");
    Expect(rks, 0, 3, CellKind::number, "0.025");
    Expect(rks, 1, 254, CellKind::number, "7");
    Expect(rks, 1, 255, CellKind::number, "8");
    Check(rks.table.columns == 256 && rks.table.rows.size() == 2 && rks.table.rows[0].size() == 256, "table is not rectangular");
}
void Strings() {
    // One shared-string table split in every way the format allows.
    Buffer table;
    Put(table, 9, 4);
    Put(table, 8, 4);
    table = table + Latin("plain") + Wide(u"\u20ac\U0001f600") + Latin("caf\xe9");
    Buffer rich = Fields({4});
    Put(rich, 0x0c, 1);
    Put(rich, 2, 2);
    Put(rich, 6, 4);
    PutText(rich, "rich");
    rich.resize(rich.size() + 8 + 6);
    table = table + rich + Latin("");
    Buffer split = Fields({6});
    Put(split, 0, 1);
    PutText(split, "abc"); // continues as UTF-16
    Buffer globals;
    AddRecord(globals, 0xfc, table + split);
    Buffer next;
    Put(next, 1, 1);
    PutWide(next, u"d\u0416");
    AddRecord(globals, 0x3c, next);
    next.clear();
    Put(next, 0, 1); // and as bytes again
    PutText(next, "f");
    AddRecord(globals, 0x3c, next + Wide(u"\xd800x"));
    AddRecord(globals, 0x3c, Latin("last")); // a string that starts at the boundary has no extra option byte
    Buffer records;
    for (std::uint32_t i = 0; i < 8; ++i) LabelSst(records, i, 1, i);
    AddRecord(records, 0x204, Cell(8, 0) + Wide(u"label \u4e2d"));
    AddRecord(records, 0xd6, Cell(9, 0) + Latin("runs") + Fields({1, 0, 5}));
    const auto result = One(globals, records);
    const char* expected[] = {"plain", "\xe2\x82\xac\xf0\x9f\x98\x80", "caf\xc3\xa9", "rich", "", "abcd\xd0\x96\x66", "\xef\xbf\xbdx", "last"};
    for (std::size_t i = 0; i < 8; ++i) Expect(result, i, 1, *expected[i] ? CellKind::text : CellKind::empty, expected[i]);
    Expect(result, 8, 0, CellKind::text, "label \xe4\xb8\xad");
    Expect(result, 9, 0, CellKind::text, "runs");
    Check(result.details.richTextCells == 2 && result.details.phoneticCells == 1 && result.details.repairedCharacters == 1, "text report is wrong");

    records.clear();
    LabelSst(records, 0, 0, 8);
    Rejects(One(globals, records), "corrupt_strings");
    globals.clear();
    AddRecord(globals, 0xfc, Fields({1, 0, 1, 0, 40}) + Buffer(5));
    Rejects(One(globals, {}), "corrupt_strings");
}
void Formulas() {
    Buffer records;
    AddRecord(records, 0x06, FormulaResult(0, 0, 0, 0));
    AddRecord(records, 0x4bc, Buffer(10));
    AddRecord(records, 0x207, Latin("text result"));
    AddRecord(records, 0x06, FormulaResult(1, 0, 1, 1));
    AddRecord(records, 0x06, FormulaResult(2, 0, 2, 0x07));
    AddRecord(records, 0x406, FormulaResult(3, 0, 3, 0)); // older id, as some writers use
    AddRecord(records, 0x06, FormulaResult(4, 0, 0, 0)); // no STRING record
    auto number = Cell(5, 0);
    PutDouble(number, 0.25);
    AddRecord(records, 0x06, number + Buffer(8));
    AddRecord(records, 0x207, Latin("stray")); // belongs to no text formula
    std::string longText(9000, 'x');
    AddRecord(records, 0x06, FormulaResult(6, 0, 0, 0));
    auto first = Fields({9000});
    Put(first, 0, 1);
    PutText(first, std::string_view(longText).substr(0, 8000));
    AddRecord(records, 0x207, first);
    Buffer rest(1);
    PutText(rest, std::string_view(longText).substr(8000));
    AddRecord(records, 0x3c, rest);
    const auto result = One({}, records);
    Expect(result, 0, 0, CellKind::text, "text result");
    Expect(result, 1, 0, CellKind::boolean, "TRUE", "1");
    Expect(result, 2, 0, CellKind::error, "#DIV/0!");
    Expect(result, 3, 0, CellKind::empty, "");
    Expect(result, 4, 0, CellKind::empty, "");
    Expect(result, 5, 0, CellKind::number, "0.25");
    Expect(result, 6, 0, CellKind::text, longText);
    Check(result.report.formulas == 7 && result.report.formulasWithoutValue == 1, "formula counts are wrong");
}
void OtherCells() {
    Buffer records;
    const std::pair<std::uint32_t, const char*> errors[] = {{0, "#NULL!"}, {7, "#DIV/0!"}, {15, "#VALUE!"}, {23, "#REF!"}, {29, "#NAME?"},
        {36, "#NUM!"}, {42, "#N/A"}, {43, "#GETTING_DATA"}, {99, "#ERR!"}};
    std::uint32_t row = 0;
    for (const auto& [code, name] : errors) AddRecord(records, 0x205, Fields({row++, 0, 0, code | 0x100}));
    AddRecord(records, 0x205, Fields({row, 0, 0, 0}));
    AddRecord(records, 0x201, Cell(40, 40));              // blanks do not extend the table
    AddRecord(records, 0xbe, Fields({41, 0, 0, 0, 1}));
    AddRecord(records, 0xe5, Fields({2, 0, 1, 0, 0, 2, 3, 26, 255}));
    AddRecord(records, 0x1c, Buffer(12));
    AddRecord(records, 0x5d, Buffer(12));
    AddRecord(records, 0x1b8, Buffer(12));
    // An embedded chart holds cached series in cell records of its own.
    AddRecord(records, 0x809, Fields({biff8, 0x20, 0, 0}) + Buffer(8));
    Number(records, 90, 90, 9);
    AddRecord(records, 0x0a);
    Number(records, 0, 1, 1);
    Number(records, 0, 1, 2);
    const auto result = One({}, records);
    row = 0;
    for (const auto& [code, name] : errors) Expect(result, row++, 0, CellKind::error, name);
    Expect(result, row, 0, CellKind::boolean, "FALSE", "0");
    Expect(result, 0, 1, CellKind::number, "2");
    Check(result.table.rows.size() == 10 && result.table.columns == 2, "blank or chart cells extended the table");
    Check(result.report.mergedRanges == std::vector<std::string>{"A1:A2", "AA3:IV4"}, "merged ranges are wrong");
    const auto& d = result.details;
    Check(d.comments == 1 && d.objects == 1 && d.hyperlinks == 1 && d.embeddedCharts == 1 && d.unknownErrors == 1 && d.replacedCells == 1, "counts are wrong");
}

// ---- Dates ----
void Dates() {
    const auto date = [](std::string_view code, double serial, bool system1904 = false) {
        Buffer globals, records;
        AddRecord(globals, 0x22, Fields({system1904}));
        Xf(globals, 0);
        Xf(globals, 164);
        Format(globals, 164, code);
        Number(records, 0, 0, serial, 1);
        auto result = One(globals, records);
        Check(bool(result), "date decode failed");
        const auto& cell = result.table.rows[0][0];
        Check((cell.kind == CellKind::date) == (result.details.dates == 1) && (cell.kind == CellKind::date) == !cell.formatted.empty(), "date report");
        return cell.value;
    };
    const auto check = [&](std::string_view code, double serial, std::string_view expected, bool system1904 = false) {
        const auto value = date(code, serial, system1904);
        Check(value == expected, std::string(code) + ": '" + value + "', expected '" + std::string(expected) + "'");
    };
    check("yyyy\\-mm\\-dd", 1, "1900-01-01");
    check("yyyy\\-mm\\-dd", 59, "1900-02-28");
    check("yyyy\\-mm\\-dd", 60, "60");
    check("yyyy\\-mm\\-dd", 61, "1900-03-01");
    check("yyyy\\-mm\\-dd", 36526, "2000-01-01");
    check("yyyy\\-mm\\-dd", 45351, "2024-02-29");
    check("yyyy\\-mm\\-dd", 2958465, "9999-12-31");
    check("yyyy\\-mm\\-dd", 2958466, "2958466");
    check("yyyy\\-mm\\-dd", -1, "-1");
    check("yyyy\\-mm\\-dd", 0, "0");
    check("yyyy\\-mm\\-dd", 0, "1904-01-01", true);
    check("yyyy\\-mm\\-dd", 43889, "2024-02-29", true);
    check("dd/mm/yy", 45292.5, "2024-01-01T12:00:00");
    check("m/d/yy h:mm", 45292, "2024-01-01T00:00:00");
    check("h:mm AM/PM", 0.75, "18:00:00");
    check("[h]:mm:ss", 0.5, "12:00:00");
    check("mm:ss.000", 0.000011574, "00:00:01");
    check("mm:ss.0", 1.5 / 86400, "00:00:01.500");
    check("[$-409]mmmm\\ d\\,\\ yyyy;@", 45292, "2024-01-01");
    check("mmm", 45292, "2024-01-01");
    check("General", 45292, "45292");
    check("0.00", 45292, "45292");
    check("0.00E+00", 45292, "45292");
    check("#,##0\\ \"days\"", 45292, "45292");
    check("0.0 kg/day", 45292, "45292");
    check("[Red]0.00;[Blue]d", 45292, "45292");
    check("\"day\" 0", 45292, "45292");
    check("@", 45292, "45292");
    // A damaged code (declared longer than stored) still counts as far as it goes; wide codes work too.
    for (const auto& code : {Fields({165, 40, 0x7900, 0x6d79}), Fields({165}) + Wide(u"yyyy\u5e74m\u6708")}) {
        Buffer globals, records;
        Xf(globals, 165);
        AddRecord(globals, 0x41e, code);
        Number(records, 0, 0, 45292);
        Expect(One(globals, records), 0, 0, CellKind::date, "2024-01-01", "45292");
    }
    {
        // Format 0 is General whatever its stored (localized) name spells.
        Buffer globals, records;
        Xf(globals, 0);
        Format(globals, 0, "Standard");
        Number(records, 0, 0, 45292);
        Expect(One(globals, records), 0, 0, CellKind::number, "45292");
    }
    // Built-in format ids without a FORMAT record.
    const std::pair<std::uint32_t, const char*> builtins[] = {{13, "1.5"}, {14, "1900-01-01T12:00:00"}, {18, "1900-01-01T12:00:00"},
        {22, "1900-01-01T12:00:00"}, {23, "1.5"}, {31, "1900-01-01T12:00:00"}, {47, "1900-01-01T12:00:00"}, {49, "1.5"}, {58, "1900-01-01T12:00:00"}};
    Buffer globals, records;
    std::uint32_t at = 0;
    for (const auto& [format, text] : builtins) {
        Xf(globals, format);
        Number(records, at, 0, 1.5, at);
        ++at;
    }
    Number(records, at, 0, 1.5, 999); // a format index the file does not define
    const auto result = One(globals, records);
    at = 0;
    for (const auto& [format, text] : builtins) {
        Check(result && result.table.rows[at][0].value == text, "built-in format " + std::to_string(format));
        ++at;
    }
    Expect(result, at, 0, CellKind::number, "1.5");
}

// ---- Sheets, versions, containers ----
void Sheets() {
    Buffer a, b, c;
    Number(a, 0, 0, 1);
    Number(b, 0, 0, 2);
    Number(c, 0, 0, 3);
    const auto file = Compound("Workbook", Stream(biff8, {}, {{"Chart", {}, 0, 2}, {"Secret", a, 2}, {"First", b}, {"1", c}, {"Macro", {}, 0, 1}}));
    const auto value = [&](std::string_view sheet) {
        const auto result = xls::Decode(file, sheet);
        Check(bool(result), "sheet not found");
        return result.table.rows[0][0].value;
    };
    const auto first = xls::Decode(file);
    Expect(first, 0, 0, CellKind::number, "2");
    Check(first.report.selectedSheet == 2 && first.report.sheets.size() == 5 && first.report.sheets[1].state == tabular::SheetState::very_hidden
        && first.report.sheets[0].kind == tabular::SheetKind::chartsheet && first.report.sheets[4].kind == tabular::SheetKind::other, "sheet report");
    Check(value("First") == "2" && value("Secret") == "1" && value("3") == "3", "sheet selection by name or index");
    Check(value("1") == "3", "an exact name wins over an index");
    Check(xls::Decode(file, tabular::SheetSelector{tabular::SheetSelection::index, 1, {}}).table.rows[0][0].value == "1", "typed index");
    Rejects(xls::Decode(file, tabular::SheetSelector{tabular::SheetSelection::name, 0, "2"}), "sheet_not_found");
    Rejects(xls::Decode(file, "first"), "sheet_not_found");
    Rejects(xls::Decode(file, "5"), "sheet_not_found");
    Rejects(xls::Decode(file, "Chart"), "sheet_unsupported");
    Rejects(xls::Decode(file, "Macro"), "sheet_unsupported");
    Rejects(Open(Compound("Workbook", Stream(biff8, {}, {}))), "sheet_not_found");
    // All sheets hidden: the first worksheet.
    Check(Open(Compound("WORKBOOK", Stream(biff8, {}, {{"H", a, 1}}))).table.rows[0][0].value == "1", "hidden-only workbook");
}
void Biff5() {
    const auto file = [](std::uint32_t codePage, std::string_view text) {
        Buffer globals, records;
        AddRecord(globals, 0x42, Fields({codePage}));
        AddRecord(globals, 0x41e, Fields({164}) + Bytes5("dd.mm.yyyy", 1));
        Xf(globals, 164);
        AddRecord(records, 0x204, Cell(0, 0) + Bytes5(text));
        AddRecord(records, 0xd6, Cell(0, 1) + Bytes5(text) + Fields({1}));
        Number(records, 0, 2, 45292);
        AddRecord(records, 0x06, FormulaResult(0, 3, 0, 0));
        AddRecord(records, 0x207, Bytes5(text));
        return One(globals, records, biff5);
    };
    auto result = file(1251, "\xc4\xe0 x");
    for (const std::size_t column : {0u, 1u, 3u}) Expect(result, 0, column, CellKind::text, "\xd0\x94\xd0\xb0 x");
    Expect(result, 0, 2, CellKind::date, "2024-01-01", "45292");
    Check(result.details.biffVersion == 5 && result.details.richTextCells == 1, "BIFF5 report");
    Expect(file(10000, "\x8e"), 0, 0, CellKind::text, "\xc3\xa9");
    Expect(file(32768, "\x8e"), 0, 0, CellKind::text, "\xc3\xa9");
    Expect(file(437, "\x82"), 0, 0, CellKind::text, "\xc3\xa9");
    Expect(file(932, "ascii"), 0, 0, CellKind::text, "ascii");
    Rejects(file(932, "\x83\x41"), "unsupported_code_page");
    result = file(1252, "\x81");
    Expect(result, 0, 0, CellKind::text, "\xef\xbf\xbd");
    Check(result.details.repairedCharacters == 3, "undefined bytes not counted");
}
void Rejections() {
    Buffer records;
    Number(records, 0, 0, 1);
    const auto good = Stream(biff8, {}, {{"S", records}});
    Check(bool(Open(good)) && Open(good).details.rawStream, "bare record stream rejected");
    Buffer globals;
    AddRecord(globals, 0x2f, Buffer(6));
    Rejects(One(globals, records), "encrypted");
    Rejects(Open(Compound("EncryptedPackage", {})), "encrypted");
    Rejects(Open(Compound("WordDocument", {})), "not_a_workbook");
    Rejects(Open(Compound("Workbook", {})), "not_a_workbook");
    Rejects(Open({}), "wrong_magic");
    Buffer text;
    PutText(text, "<html><table>");
    Rejects(Open(text), "wrong_magic");
    text.clear();
    PutText(text, "PK\x03\x04 and so on");
    Rejects(Open(text), "wrong_magic");
    for (const std::uint32_t id : {0x0009u, 0x0209u, 0x0409u}) {
        Buffer old;
        AddRecord(old, id, Buffer(6));
        Rejects(Open(old), "unsupported_version");
        Rejects(Open(Compound("Book", old)), "unsupported_version");
    }
    auto bad = good;
    bad[4] = std::byte{1};
    Rejects(Open(Compound("Workbook", bad)), "unsupported_version");
    bad = good;
    bad[6] = std::byte{0x10};
    Rejects(Open(bad), "not_a_workbook");
    // A sheet offset that points at the globals, at a chart or between records is no empty worksheet.
    for (const auto& [target, code] : {std::pair{0x05u, "corrupt_record"}, {0x20u, "sheet_unsupported"}, {0x40u, "sheet_unsupported"}, {0x7777u, "corrupt_record"}}) {
        bad = good;
        std::size_t at = 0; // the last BOF is the worksheet's
        for (std::size_t p = 0; p + 4 <= bad.size(); p += 4 + (std::to_integer<std::size_t>(bad[p + 2]) | std::to_integer<std::size_t>(bad[p + 3]) << 8))
            if (bad[p] == std::byte{0x09} && bad[p + 1] == std::byte{0x08}) at = p;
        bad[at + 6] = std::byte(target & 0xff);
        bad[at + 7] = std::byte(target >> 8);
        Rejects(Open(bad), code);
    }
    bad = good;
    for (std::size_t p = 0; p + 8 <= bad.size(); p += 4 + (std::to_integer<std::size_t>(bad[p + 2]) | std::to_integer<std::size_t>(bad[p + 3]) << 8))
        if (bad[p] == std::byte{0x85}) std::fill_n(bad.begin() + static_cast<std::ptrdiff_t>(p + 4), 4, std::byte{});
    Rejects(Open(bad), "corrupt_record"); // offset 0: the globals themselves
    const auto rejected = [](std::uint32_t id, const Buffer& data, std::string_view code) {
        Buffer one;
        AddRecord(one, id, data);
        Rejects(One({}, one), code);
    };
    rejected(0x203, Cell(0, 0), "corrupt_record");
    rejected(0x203, Cell(0, 256) + Buffer(8), "corrupt_cell");
    rejected(0xbd, Fields({0, 255, 0, 0, 0, 0, 0, 0, 256}), "corrupt_cell");
    rejected(0xbd, Fields({0, 0, 0, 0, 0, 5}), "corrupt_cell");
    rejected(0xbd, Fields({0, 0, 0, 0, 0, 0, 0}), "corrupt_record");
    rejected(0x204, Cell(0, 0) + Fields({9}) + Buffer(4), "corrupt_strings");
    rejected(0x06, FormulaResult(0, 0, 9, 0), "corrupt_cell");
    rejected(0xe5, Fields({2, 0, 0, 0, 0}), "corrupt_record");
    rejected(0xe5, Fields({1, 1, 0, 0, 0}), "corrupt_record");
    rejected(0xe5, Fields({1, 0, 0, 0, 256}), "corrupt_record");
    rejected(0x2f, Buffer(6), "encrypted");
    // Truncation of the bare record stream: every prefix.
    Buffer sst;
    Put(sst, 1, 4);
    Put(sst, 1, 4);
    globals.clear();
    AddRecord(globals, 0xfc, sst + Latin("shared"));
    LabelSst(records, 1, 0, 0);
    const auto whole = Stream(biff8, globals, {{"S", records}});
    for (std::size_t cut = 0; cut < whole.size(); ++cut) Check(!xls::Decode(std::span(whole).first(cut)), "truncated stream accepted");
    const auto file = Compound("Workbook", whole);
    for (std::size_t cut = 0; cut + 512 <= file.size(); cut += 13) Check(!xls::Decode(std::span(file).first(cut)), "truncated file accepted");
}
void LimitsAtTheBoundary() {
    Buffer sst, globals, records;
    Put(sst, 1, 4);
    Put(sst, 2, 4);
    AddRecord(globals, 0xfc, sst + Latin("0123456789") + Latin("b"));
    for (std::uint32_t i = 0; i < 10; ++i) LabelSst(records, i, i % 3, 0);
    AddRecord(records, 0xe5, Fields({2, 0, 1, 0, 0, 2, 3, 0, 0}));
    const auto file = Compound("Workbook", Stream(biff8, globals, {{"S", records}, {"T", {}}}));
    const auto with = [&](auto change) {
        xls::Limits limits;
        change(limits);
        return xls::Decode(file, tabular::SheetSelector{}, limits);
    };
    const auto boundary = [&](auto field, std::uint64_t enough, std::string_view code) {
        Check(bool(with([&](xls::Limits& l) { l.*field = static_cast<std::remove_reference_t<decltype(l.*field)>>(enough); })), "limit rejected its own boundary: " + std::string(code));
        Rejects(with([&](xls::Limits& l) { l.*field = static_cast<std::remove_reference_t<decltype(l.*field)>>(enough - 1); }), code);
    };
    boundary(&xls::Limits::maximumSourceBytes, file.size(), "source_limit");
    boundary(&xls::Limits::maximumCells, 30, "cell_limit");
    boundary(&xls::Limits::maximumTextBytes, 100, "text_limit");
    boundary(&xls::Limits::maximumModelBytes, 30 * sizeof(tabular::TableCell) + 100, "cell_limit");
    boundary(&xls::Limits::maximumSharedStrings, 2, "string_limit");
    boundary(&xls::Limits::maximumSheets, 2, "sheet_limit");
    boundary(&xls::Limits::maximumMergedRanges, 2, "merge_limit");
    // One cell in the last corner of the grid would need 16 million.
    records.clear();
    Number(records, 65535, 255, 1);
    Rejects(One({}, records), "cell_limit");
}
void Mutations() {
    registry::Registry formats;
    arken_fmt_xls_register(formats);
    std::uint64_t seed = 0x9e3779b97f4a7c15ull;
    const auto random = [&](std::size_t bound) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return static_cast<std::size_t>(seed % bound);
    };
    Buffer sst, globals, records;
    Put(sst, 3, 4);
    Put(sst, 3, 4);
    AddRecord(globals, 0xfc, sst + Latin("one") + Wide(u"\u4e2d\u6587"));
    AddRecord(globals, 0x3c, Latin("three"));
    Xf(globals, 14);
    Format(globals, 165, "yyyy;[h]\"x\"\\");
    LabelSst(records, 0, 0, 1);
    AddRecord(records, 0x06, FormulaResult(1, 0, 0, 0));
    AddRecord(records, 0x207, Wide(u"r"));
    AddRecord(records, 0xbd, Fields({1, 1, 0, 2, 0, 0, 6, 0, 2}));
    AddRecord(records, 0xe5, Fields({1, 0, 1, 0, 0}));
    std::vector<Buffer> seeds{Stream(biff8, globals, {{"S", records}})}; // bare: nearly every byte matters
    for (const auto& sample : formats.samples()) seeds.push_back(sample.bytes);
    unsigned accepted = 0, rejected = 0;
    xls::Limits limits;
    limits.maximumCells = 20'000; // a mutated coordinate would otherwise fill huge tables, minutes under a sanitizer
    for (unsigned i = 0; i < 60000; ++i) {
        auto bytes = seeds[i % 2 ? 0 : 1 + i / 2 % 2];
        const auto range = std::min<std::size_t>(bytes.size(), i % 8 == 0 ? bytes.size() : i % 2 ? bytes.size() : 2700);
        for (std::size_t edits = 1 + random(4); edits; --edits) bytes[random(range)] = std::byte(random(3) ? random(256) : random(2) * 255);
        const auto result = xls::Decode(bytes, tabular::SheetSelector{}, limits);
        if (result) {
            for (const auto& row : result.table.rows)
                if (row.size() != result.table.columns) throw std::runtime_error("mutated table is not rectangular");
            ++accepted;
        } else {
            if (result.failure->code.empty() || result.failure->code == "internal_failure" || !result.table.rows.empty()) throw std::runtime_error("untyped failure");
            ++rejected;
        }
    }
    Check(accepted > 1000 && rejected > 1000, "the mutation sweep is one-sided");
}

// ---- Registry ----
registry::Encoded Listing(const registry::Model& model, const registry::Options&, const registry::Limits&) {
    registry::Encoded out;
    for (const auto& row : registry::ModelAs<tabular::Table>(model).rows) {
        for (const auto& cell : row) PutText(out.bytes, cell.value + "|");
        PutText(out.bytes, "\n");
    }
    return out;
}
void Registry() {
    registry::Registry formats;
    arken_fmt_xls_register(formats);
    registry::FormatInfo listing;
    listing.id = "listing";
    formats.addFormat(listing);
    formats.addEncoder({"listing", "table", {}, Listing, "", true});
    Check(formats.formatForFileName("Old.XLT") == formats.format("xls") && formats.format("xls")->mediaType == "application/vnd.ms-excel", "format lookup");
    Check(formats.samples().size() == 2, "samples");
    for (const auto& sample : formats.samples()) {
        Check(formats.format("xls")->sniff(sample.bytes), "sniff rejected its own sample");
        const auto run = [&](const registry::Options& options = {}, const registry::Limits& limits = {}) {
            return formats.convert("xls", "listing", sample.bytes, options, limits);
        };
        const auto converted = run();
        Buffer expected;
        PutText(expected, "Item|Value|\nCaf\xc3\xa9|1234.5|\nDate|2024-01-01|\nSum|3|\nFlag|TRUE|\n");
        Check(bool(converted) && converted.bytes == expected && run().bytes == expected && run().report == converted.report, "sample conversion");
        const auto has = [&](const char* name, const char* value) {
            for (const auto& [n, v] : converted.report)
                if (n == name && v == value) return true;
            return false;
        };
        Check(has("sheet_names", "More") && has("sheet_states", "hidden") && has("sheet_count", "2") && has("formulas", "1") && has("dates", "1")
            && has("rows", "5") && has("columns", "2") && has("biff_version", sample.name == "biff8" ? "8" : "5"), "report");
        registry::Options options;
        options.set("sheet", "More");
        Check(run(options).bytes.size() == 8, "sheet by name");
        options.set("sheet", "1");
        Check(run(options).bytes.size() == 8, "sheet by index");
        options.set("sheet", "2");
        Check(run(options).failure->code == "sheet_not_found", "missing sheet");
        options.set("sheet", "");
        Check(run(options).failure->code == "invalid_options", "empty sheet");
        registry::Limits limits;
        limits.maximumItems = 9;
        Check(run({}, limits).failure->code == "cell_limit", "item limit");
        limits = {};
        limits.maximumModelBytes = 100;
        Check(run({}, limits).failure->code == "cell_limit", "model limit");
    }
    Check(!formats.format("xls")->sniff(Compound("WordDocument", {})) && !formats.format("xls")->sniff({}), "sniff is too broad");
}

// ---- Oracle support: every sheet and cell of a file as text, strings in hexadecimal ----
std::string Hex(std::string_view text) {
    std::string out = "x";
    for (const char c : text) {
        char pair[3];
        std::snprintf(pair, sizeof pair, "%02x", static_cast<unsigned char>(c));
        out += pair;
    }
    return out;
}
int Dump(const char* path) {
    std::ifstream file(path, std::ios::binary);
    const std::string content((std::istreambuf_iterator<char>(file)), {});
    const auto bytes = std::as_bytes(std::span(content));
    const auto first = xls::Decode(bytes);
    if (!first) std::printf("F %s\n", std::string(first.failure->code).c_str());
    xls::DecodeResult sheet;
    std::size_t count = first.report.sheets.size();
    for (std::uint32_t index = 0; index < std::max<std::size_t>(count, 1); ++index) {
        sheet = xls::Decode(bytes, tabular::SheetSelector{tabular::SheetSelection::index, index, {}});
        if (!sheet) {
            std::printf("E %u %s\n", index, std::string(sheet.failure->code).c_str());
            continue;
        }
        count = sheet.report.sheets.size();
        const auto& info = sheet.report.sheets[index];
        const auto& d = sheet.details;
        std::printf("S %u %s %u %u %d %llu %llu %llu\n", index, Hex(info.name).c_str(), unsigned(info.state), d.biffVersion, d.date1904,
            static_cast<unsigned long long>(sheet.report.formulasWithoutValue), static_cast<unsigned long long>(d.unknownErrors),
            static_cast<unsigned long long>(d.replacedCells));
        for (const auto& range : sheet.report.mergedRanges) std::printf("M %s\n", range.c_str());
        for (std::size_t r = 0; r < sheet.table.rows.size(); ++r)
            for (std::size_t c = 0; c < sheet.table.columns; ++c) {
                const auto& cell = sheet.table.rows[r][c];
                if (cell.kind != CellKind::empty)
                    std::printf("C %zu %zu %u %s %s\n", r, c, unsigned(cell.kind), Hex(cell.value).c_str(), Hex(cell.formatted).c_str());
            }
    }
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(xls::revision).c_str());
            return 0;
        }
    if (argc == 3 && !std::strcmp(argv[1], "--dump")) return Dump(argv[2]);
    try {
        Numbers();
        Strings();
        Formulas();
        OtherCells();
        Dates();
        Sheets();
        Biff5();
        Rejections();
        LimitsAtTheBoundary();
        Mutations();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("XLS format checks passed: %u\n", checks);
    return 0;
}
