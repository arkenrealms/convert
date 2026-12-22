#include "arken_document_extraction_v1/kit.hpp"
#include "arken_fmt_xlsxw_v1/xlsxw.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace tabular = arken::document::v1::tabular;
namespace kit = arken::document::v1::kit;
namespace xlsxw = arken::fmt::xlsxw;
using tabular::CellKind;
using tabular::Table;
using tabular::TableCell;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
TableCell Cell(CellKind kind, std::string value, std::string formatted = {}) { return {kind, std::move(value), std::move(formatted)}; }
TableCell T(std::string value) { return Cell(CellKind::text, std::move(value)); }
TableCell N(std::string value) { return Cell(CellKind::number, std::move(value)); }
TableCell D(std::string value, std::string formatted = {}) { return Cell(CellKind::date, std::move(value), std::move(formatted)); }
TableCell B(std::string value) { return Cell(CellKind::boolean, std::move(value)); }
Table Column(std::vector<TableCell> cells) {
    Table table;
    table.columns = 1;
    for (auto& cell : cells) table.rows.push_back({std::move(cell)});
    return table;
}
tabular::ReadOptions Generous() {
    tabular::ReadOptions options;
    options.maximumSourceBytes = 512ull << 20;
    options.table.maximumCells = 8'000'000;
    options.table.maximumTextBytes = 1ull << 30;
    options.zip = kit::ZipLimitsFor(512ull << 20, 1ull << 30);
    options.xml.maximumNodes = 32'000'000;
    options.xml.maximumTextBytes = 1ull << 30;
    return options;
}
tabular::ReadResult Read(std::span<const std::byte> bytes) { return tabular::ReadXlsx(bytes, Generous()); }
Table Reread(const xlsxw::Result& written) {
    Check(bool(written), "write failed: " + std::string(xlsxw::ErrorCode(written.error)) + " " + written.cell);
    auto read = Read(written.bytes);
    Check(bool(read), "built-in reader refused the workbook: " + std::string(tabular::ErrorCode(read.error)));
    return std::move(read.table);
}
std::string PartOf(std::span<const std::byte> bytes, std::string_view name) {
    kit::ZipReader zip;
    Check(zip.Open(bytes, kit::ZipLimitsFor(512ull << 20, 1ull << 30)) == arken::document::v1::Error::none, "kit cannot open the archive");
    const auto* member = zip.Find(name);
    Check(member != nullptr, "missing part " + std::string(name));
    return zip.ReadText(*member).text;
}
bool Has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }
// The first cell that differs, or "": kind and value of every cell, blank past either end.
std::string Difference(const Table& a, const Table& b) {
    static const TableCell blank;
    const auto at = [](const Table& t, std::size_t r, std::size_t c) -> const TableCell& { return r < t.rows.size() && c < t.columns ? t.rows[r][c] : blank; };
    for (std::size_t r = 0; r < std::max(a.rows.size(), b.rows.size()); ++r)
        for (std::size_t c = 0; c < std::max(a.columns, b.columns); ++c) {
            const auto &x = at(a, r, c), &y = at(b, r, c);
            if (x.kind != y.kind || x.value != y.value)
                return "row " + std::to_string(r + 1) + " column " + std::to_string(c + 1) + ": '" + x.value + "' became '" + y.value + "'";
        }
    return {};
}
void Same(const Table& table, const std::string& what) {
    const auto difference = Difference(table, Reread(xlsxw::Write(table)));
    Check(difference.empty(), what + ": " + difference);
}

void Numbers() {
    // Everything the binary64 keeps is written as it stands.
    const std::vector<std::string> kept{"0", "-0", "1", "-12.50", "0.1", "1e5", "1E+5", "1.5e-7", "007", ".5", "5.", "123456789012345", "9007199254740992",
        "0.30000000000000004", "3.1415926535897931", "1.7976931348623157e308", "2.2250738585072014E-308", "5e-324", "-1e-300", "100000000000000000000", "1" + std::string(200, '0')};
    std::vector<TableCell> cells;
    for (const auto& text : kept) cells.push_back(N(text));
    const auto table = Column(std::move(cells));
    const auto written = xlsxw::Write(table);
    const auto difference = Difference(table, Reread(written));
    Check(difference.empty(), "numbers: " + difference);
    Check(written.counts.numbers == kept.size() && !written.counts.lossy(), "exact numbers reported as lossy");
    // More digits than a binary64 holds: verbatim and counted, or text by option.
    const auto lengthy = Column({N("9007199254740993"), N("12345678901234567890"), N("0.1234567890123456789"), N("1.5")});
    Check(xlsxw::Write(lengthy).counts.numbersBeyondPrecision == 3, "lost digits not counted");
    Same(lengthy, "long numbers");
    xlsxw::Options options;
    options.longNumbersAsText = true;
    const auto text = xlsxw::Write(lengthy, options);
    const auto reread = Reread(text);
    Check(text.counts.numbersAsText == 3 && text.counts.numbers == 1 && reread.rows[1][0] == T("12345678901234567890") && reread.rows[3][0] == N("1.5"), "long_numbers=text");
    // Not representable: text, counted.
    const auto odd = Column({N("1e999"), N("-1e400"), N("1e-999"), N("NaN"), N("Infinity"), N("0x10"), N("1,5"), N("+-1"), N("1e"), N("."), N("-"), N(" 1"), N("1 ")});
    const auto oddWritten = xlsxw::Write(odd);
    const auto oddRead = Reread(oddWritten);
    Check(oddWritten.counts.numbersAsText == odd.rows.size() && oddWritten.counts.lossy(), "odd numbers not counted");
    for (std::size_t i = 0; i < odd.rows.size(); ++i) Check(oddRead.rows[i][0] == T(odd.rows[i][0].value), "odd number lost: " + odd.rows[i][0].value);
    Check(Reread(xlsxw::Write(Column({N("+5")}))).rows[0][0] == N("5"), "leading plus");
    // Very long lexical forms are replaced by the nearest binary64.
    const auto giant = xlsxw::Write(Column({N("0." + std::string(300, '3')), N("1" + std::string(300, '0')), N(std::string(5000, '0') + "7")}));
    const auto giantRead = Reread(giant);
    Check(giant.counts.numbersRewritten == 3 && giant.counts.numbersBeyondPrecision == 1 && giantRead.rows[0][0] == N("0.3333333333333333")
        && giantRead.rows[1][0] == N("1e+300") && giantRead.rows[2][0] == N("7"), "giant numbers");
}
void Dates() {
    const std::vector<std::pair<std::string, std::string>> serials{ // ISO text, serial Excel shows
        {"1900-01-01", "1"}, {"1900-02-28", "59"}, {"1900-03-01", "61"}, {"1904-01-01", "1462"}, {"1970-01-01", "25569"}, {"2000-02-29", "36585"},
        {"2024-02-29", "45351"}, {"9999-12-31", "2958465"}, {"2024-02-29T12:00:00", "45351.5"}, {"2024-02-29T00:00:00", "45351"}, {"1999-12-31T23:59:58", "36525.999976851854"},
        {"2011-03-04T05:06:07.089", "40606.21258204861"}, {"9999-12-31T23:59:59.999", "2958465.9999999884"}, {"12:00:00", "0.5"}, {"00:00:00", "0"}, {"23:59:59.999", "0.999999988425926"}};
    std::vector<TableCell> cells;
    for (const auto& [iso, serial] : serials) cells.push_back(D(iso));
    const auto table = Column(std::move(cells));
    const auto written = xlsxw::Write(table);
    const auto reread = Reread(written);
    Check(Difference(table, reread).empty(), "dates: " + Difference(table, reread));
    for (std::size_t i = 0; i < serials.size(); ++i)
        Check(reread.rows[i][0].formatted == serials[i].second, serials[i].first + " got serial " + reread.rows[i][0].formatted);
    Check(written.counts.dates == serials.size() && !written.counts.lossy(), "exact dates reported as lossy");
    // Every day of the calendar around the 1900 defect, and leap rules, against the reader.
    std::vector<TableCell> days;
    constexpr int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    for (const int year : {1900, 1901, 1904, 1999, 2000, 2024, 2100, 9999})
        for (int month = 1; month <= 12; ++month)
            for (int day = 1; day <= lengths[month - 1] + (month == 2 && (year % 4 == 0 && (year % 100 || year % 400 == 0)) ? 1 : 0); ++day) {
                char text[80];
                std::snprintf(text, sizeof text, "%04d-%02d-%02dT%02d:%02d:%02d.%03d", year, month, day, day % 24, month * 4, day, day * month + 1);
                days.push_back(D(text));
                text[10] = 0;
                days.push_back(D(text));
            }
    Same(Column(std::move(days)), "calendar");
    // Not a date Excel can hold: text, counted.
    const auto odd = Column({D("1899-12-31"), D("1900-02-29"), D("2023-02-29"), D("2023-13-01"), D("2023-00-01"), D("2023-01-00"), D("2023-01-01Z"), D("2023-01-01T00:00:00Z"),
        D("2023-01-01T00:00:00+02:00"), D("2023-01-01T24:00:00"), D("2023-01-01T10"), D("2023-01-01T10:60:00"), D("2023-01-01T10:00:60"), D("2023-01-01T10:00:00."),
        D("10000-01-01"), D("-01:00:00"), D("12:60:00"), D("71003184:00:00"), D("999999999:00:00"), D("PT5H"), D("today"), D("2023-1-1"), D("9999-12-31T23:59:59.9996")});
    const auto oddWritten = xlsxw::Write(odd);
    const auto oddRead = Reread(oddWritten);
    Check(oddWritten.counts.datesAsText == odd.rows.size() && oddWritten.counts.dates == 0, "odd dates not counted");
    for (std::size_t i = 0; i < odd.rows.size(); ++i) Check(oddRead.rows[i][0] == T(odd.rows[i][0].value), "odd date lost: " + odd.rows[i][0].value);
    // Short clocks, rounding, elapsed time and the last admitted hour.
    const auto more = xlsxw::Write(Column({D("2023-01-01 10:20"), D("7:05"), D("2023-01-01T00:00:00.12345"), D("2023-01-01T00:00:00.9996"), D("1900-02-28T23:59:59.9999"), D("30:00:00"),
        D("71003183:59:59"), D("25:00:00.5"), D("10:00:00.1230000")}));
    const auto moreRead = Reread(more);
    Check(moreRead.rows[0][0].value == "2023-01-01T10:20:00" && moreRead.rows[1][0].value == "07:05:00" && moreRead.rows[2][0].value == "2023-01-01T00:00:00.123"
        && moreRead.rows[3][0].value == "2023-01-01T00:00:01" && moreRead.rows[4][0].value == "1900-03-01T00:00:00" && moreRead.rows[5][0].formatted == "1.25"
        && moreRead.rows[8][0].value == "10:00:00.123", "clock variants");
    Check(more.counts.fractionsRounded == 3 && more.counts.elapsedTimes == 3 && more.counts.dates == 9, "clock counts");
    // A 1900-system source serial survives; one of another day (1904 system) or garbage does not.
    const auto serial = xlsxw::Write(Column({D("2023-01-01T00:00:00", "44927.000000001"), D("2023-01-01", "43465"), D("2023-01-01", "1/1/23"), D("2023-01-01", "44927.0")}));
    const auto kept = Reread(serial);
    Check(serial.counts.displayTextsDropped == 1, "only a display text is dropped");
    // A bare number that is no serial of the date is a display text too (an ODS date shown as its year).
    const auto shown = xlsxw::Write(Column({D("2024-05-06", "2024"), D("2024-05-06", "45418"), D("2024-05-06", "43956"), D("1904-01-01", "0"), D("12:00:00", "0.5"), D("12:00:00", "12")}));
    Check(shown.counts.displayTextsDropped == 2 && shown.counts.lossy(), "numeric display text of a date not counted");
    Check(kept.rows[0][0].formatted == "44927.000000001" && kept.rows[1][0].formatted == "44927" && kept.rows[2][0].formatted == "44927" && kept.rows[3][0].formatted == "44927.0", "source serial");
}
void Texts() {
    const std::string nul("a\0b", 3);
    const auto plain = Column({T("plain"), T(" lead"), T("trail "), T("\ttab\t"), T("two\nlines\n"), T("cr\r\nlf\r"), T(" "), T("&<>\"' ]]> &amp;"), T("=1+1"), T("007"), T("TRUE"),
        T("\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80 \xe6\xbc\xa2"), T("_x0041_"), T("_x005F_"), T("_x0041_x0042_"), T("_x005F_x0041_"), T("__x0041__"), T("_x41_"), T("_X0041_"), T("_x004"), T("_"), T("plain")});
    const auto written = xlsxw::Write(plain);
    Check(Difference(plain, Reread(written)).empty(), "texts: " + Difference(plain, Reread(written)));
    Check(!written.counts.lossy() && written.counts.sharedStrings == plain.rows.size() - 1 && written.counts.text == plain.rows.size(), "text counts");
    // The built-in reader leaves escapes of control characters as they are, so look at the XML.
    const auto controls = xlsxw::Write(Column({T("a\x01" "b"), T(nul), T("\xef\xbf\xbe\xef\xbf\xbf"), T("_x0041\x1f"), T("\x7f\xc2\x80")}));
    const auto xml = PartOf(controls.bytes, "xl/sharedStrings.xml");
    Check(Has(xml, "<t>a_x0001_b</t>") && Has(xml, "<t>a_x0000_b</t>") && Has(xml, "<t>_xFFFE__xFFFF_</t>") && Has(xml, "<t>_x005F_x0041_x001F_</t>"), "control escapes: " + xml);
    Check(controls.counts.escapedCharacters == 6, "escape count");
    const auto spaced = PartOf(written.bytes, "xl/sharedStrings.xml");
    Check(Has(spaced, "<t xml:space=\"preserve\"> lead</t>") && Has(spaced, "<t>plain</t>") && Has(spaced, "lf&#13;</t>") && Has(spaced, "count=\"22\" uniqueCount=\"21\""), "shared strings XML");
    // Not UTF-8: a failure that names the cell.
    for (const std::string bad : {"\xff", "\xc3", "\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe0\x80\x80", "a\x80", "\xf0\x9f\x98"}) {
        Table table;
        table.columns = 28;
        table.rows.resize(3, std::vector<TableCell>(28));
        table.rows[2][27] = T(bad);
        const auto failed = xlsxw::Write(table);
        Check(failed.error == xlsxw::Error::invalid_text && failed.cell == "AB3" && failed.bytes.empty(), "invalid UTF-8 accepted");
    }
}
void OtherKinds() {
    const auto table = Column({B("true"), B("False"), B("1"), B("0"), B("yes"), Cell(CellKind::error, "#DIV/0!"), Cell(CellKind::error, "Err:502"), Cell(CellKind::empty, "stray"), T(""),
        Cell(CellKind::number, "5", "5.00 EUR"), Cell(CellKind::boolean, "TRUE", "1"), Cell(CellKind::text, "x", "X")});
    const auto written = xlsxw::Write(table);
    const auto reread = Reread(written);
    const auto& c = written.counts;
    Check(reread.rows[0][0].value == "TRUE" && reread.rows[0][0].kind == CellKind::boolean && reread.rows[1][0].value == "FALSE" && reread.rows[2][0].value == "TRUE" && reread.rows[3][0].value == "FALSE", "booleans");
    Check(reread.rows[4][0] == T("yes") && reread.rows[5][0] == Cell(CellKind::error, "#DIV/0!") && reread.rows[6][0] == T("Err:502") && reread.rows[7][0] == T("stray") && reread.rows[8][0].kind == CellKind::empty, "fallbacks");
    Check(c.booleans == 5 && c.booleansAsText == 1 && c.errors == 1 && c.errorsAsText == 1 && c.text == 5 && c.numbers == 1 && c.displayTextsDropped == 2, "kind counts");
    auto broken = Column({Cell(static_cast<CellKind>(99), "x")});
    Check(xlsxw::Write(broken).error == xlsxw::Error::invalid_table, "unknown kind accepted");
    Table ragged;
    ragged.columns = 2;
    ragged.rows = {{T("a"), T("b")}, {T("c")}};
    Check(xlsxw::Write(ragged).error == xlsxw::Error::invalid_table, "ragged table accepted");
    // Blank space: gaps survive, trailing blanks are counted, an empty table is an empty sheet.
    Table gaps;
    gaps.columns = 5;
    gaps.rows.assign(6, std::vector<TableCell>(5));
    gaps.rows[3][2] = N("1");
    const auto gap = xlsxw::Write(gaps);
    const auto gapRead = Reread(gap);
    Check(gapRead.rows.size() == 4 && gapRead.columns == 3 && gapRead.rows[3][2] == N("1") && gap.counts.trailingEmptyRows == 2 && gap.counts.trailingEmptyColumns == 2, "gaps");
    Check(Has(PartOf(gap.bytes, "xl/worksheets/sheet1.xml"), "<dimension ref=\"A1:C4\"/>"), "dimension");
    xlsxw::Options header;
    header.headerRow = true;
    Check(Reread(xlsxw::Write({})).rows.empty() && Reread(xlsxw::Write({}, header)).rows.empty(), "empty table");
}
void Presentation() {
    Table table;
    table.columns = 4;
    table.rows = {{T("name"), D("2024-01-01"), T("a\nb"), N("1")}, {T(std::string(500, 'w')), D("2024-01-02"), T("x"), N("2")}, {T("y"), D("10:00:00"), T("a much longer second line\nz"), N("3")}};
    xlsxw::Options options;
    options.sheetName = "Q1 <\"R&D\"> \xf0\x9f\x98\x80 _x0041_";
    options.headerRow = true;
    const auto written = xlsxw::Write(table, options);
    Check(Difference(table, Reread(written)).empty(), "header changed the values");
    const auto sheet = PartOf(written.bytes, "xl/worksheets/sheet1.xml");
    Check(Has(sheet, "<pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/>") && Has(sheet, "<c r=\"A1\" s=\"9\" t=\"s\">") && Has(sheet, "<c r=\"B1\" s=\"11\">")
        && Has(sheet, "<c r=\"C1\" s=\"10\" t=\"s\">") && Has(sheet, "<c r=\"D1\" s=\"9\">") && Has(sheet, "<c r=\"B2\" s=\"2\">") && Has(sheet, "<c r=\"D2\"><v>2</v>"), "header styles: " + sheet);
    Check(Has(sheet, "<cols><col min=\"1\" max=\"1\" width=\"60.7109375\" customWidth=\"1\"/><col min=\"2\" max=\"2\" width=\"12.7109375\" customWidth=\"1\"/>"
        "<col min=\"3\" max=\"3\" width=\"26.7109375\" customWidth=\"1\"/></cols>"), "widths: " + sheet);
    const auto plain = PartOf(xlsxw::Write(Column({N("1")})).bytes, "xl/worksheets/sheet1.xml");
    Check(!Has(plain, "pane") && !Has(plain, "<cols>"), "decoration without a reason");
    for (const std::string_view part : {"[Content_Types].xml", "_rels/.rels", "docProps/app.xml", "docProps/core.xml", "xl/workbook.xml", "xl/_rels/workbook.xml.rels", "xl/styles.xml", "xl/sharedStrings.xml", "xl/worksheets/sheet1.xml"}) {
        kit::XmlTree tree;
        const auto text = PartOf(written.bytes, part);
        Check(tree.Parse(text) == arken::document::v1::Error::none, "not XML: " + std::string(part));
        Check(!Has(text, "dcterms") && !Has(text, "W3CDTF"), "clock value in " + std::string(part));
    }
    Check(Has(PartOf(written.bytes, "xl/workbook.xml"), "name=\"Q1 &lt;&quot;R&amp;D&quot;&gt; \xf0\x9f\x98\x80 _x005F_x0041_\""), "sheet name XML");
}
void SheetNames() {
    const std::string emoji = "\xf0\x9f\x98\x80";
    std::string fifteen;
    for (int i = 0; i < 15; ++i) fifteen += emoji;
    for (const std::string& good : {std::string("Sheet1"), std::string(31, 'a'), fifteen + "a", std::string("it's"), std::string("(50%) & <b>"), std::string("Histories"), std::string("\xe6\x97\xa5\xe6\x9c\xac")}) {
        Check(xlsxw::ValidSheetName(good), "good sheet name refused: " + good);
        const auto read = Read(xlsxw::Write(Column({N("1")}), {good, false, false}).bytes);
        Check(bool(read) && read.report.sheets.size() == 1 && read.report.sheets[0].name == good, "sheet name changed: " + good);
    }
    for (const std::string& bad : {std::string(), std::string(32, 'a'), fifteen + "ab", std::string("a:b"), std::string("a\\b"), std::string("a/b"), std::string("a?"), std::string("*"), std::string("[a"), std::string("a]"),
             std::string("'a"), std::string("a'"), std::string("History"), std::string("hISTORY"), std::string("a\nb"), std::string("\x01"), std::string("\x7f"), std::string("\xff"), std::string("\xef\xbf\xbf"), std::string(5000, 'a')}) {
        Check(!xlsxw::ValidSheetName(bad), "bad sheet name accepted: " + bad);
        Check(xlsxw::Write({}, {bad, false, false}).error == xlsxw::Error::invalid_sheet_name, "bad sheet name written");
    }
}
void Bounds() {
    // 32,767 UTF-16 units, however many bytes or escapes they take.
    std::string astral;
    for (int i = 0; i < 16383; ++i) astral += "\xf0\x9f\x98\x80";
    Same(Column({T(std::string(32767, 'x')), T(astral + "y"), T(std::string(32767, '&'))}), "longest cells");
    Check(xlsxw::Write(Column({N("1"), T(std::string(32768, 'x'))})).error == xlsxw::Error::cell_text_limit, "32,768 characters accepted");
    Check(xlsxw::Write(Column({N("1"), T(astral + "yz")})).cell == "A2", "cell reference missing");
    Check(xlsxw::Write(Column({N(std::string(40000, 'x'))})).error == xlsxw::Error::cell_text_limit, "text fallback ignores the cell bound");
    // Grid: the last cell is XFD1048576.
    Table wide;
    wide.columns = 16384;
    wide.rows.assign(2, std::vector<TableCell>(16384));
    wide.rows[1][16383] = T("end");
    Same(wide, "widest table");
    wide.columns = 16385;
    for (auto& row : wide.rows) row.resize(16385);
    Check(xlsxw::Write(wide).error == xlsxw::Error::column_limit, "16,385 columns accepted");
    auto tall = Column(std::vector<TableCell>(1048576));
    for (std::size_t i = 0; i < tall.rows.size(); i += 7) tall.rows[i][0] = N(std::to_string(i));
    tall.rows.back()[0] = T("end");
    const auto written = xlsxw::Write(tall);
    Check(Difference(tall, Reread(written)).empty(), "tallest table");
    Check(Has(PartOf(written.bytes, "xl/worksheets/sheet1.xml"), "<c r=\"A1048576\" t=\"s\">"), "last row");
    tall.rows.push_back({T("over")});
    Check(xlsxw::Write(tall).error == xlsxw::Error::row_limit, "1,048,577 rows accepted");
    // Budgets, each exactly at and one below what the table needs.
    const auto table = Column({T("a"), T("b"), N("3")});
    xlsxw::Limits limits;
    limits.maximumCells = 3;
    Check(bool(xlsxw::Write(table, {}, limits)), "cell budget at its bound");
    limits.maximumCells = 2;
    Check(xlsxw::Write(table, {}, limits).error == xlsxw::Error::cell_limit, "cell budget ignored");
    limits = {};
    const auto size = xlsxw::Write(table).bytes.size();
    limits.maximumOutputBytes = size;
    Check(bool(xlsxw::Write(table, {}, limits)), "output budget at its bound");
    limits.maximumOutputBytes = size - 1;
    Check(xlsxw::Write(table, {}, limits).error == xlsxw::Error::output_limit, "output budget ignored");
    limits.maximumOutputBytes = 0;
    Check(xlsxw::Write(table, {}, limits).error == xlsxw::Error::output_limit, "zero output budget");
    limits = {};
    limits.maximumExpandedBytes = 60;
    Check(xlsxw::Write(table, {}, limits).error == xlsxw::Error::expanded_limit, "expansion budget ignored");
    for (std::uint32_t e = 0; e <= static_cast<std::uint32_t>(xlsxw::Error::allocation_failed); ++e)
        Check(xlsxw::ErrorCode(static_cast<xlsxw::Error>(e)) != "unknown" && (e == 0) == xlsxw::ErrorMessage(static_cast<xlsxw::Error>(e)).empty(), "undescribed error");
}
struct Random {
    std::uint64_t state;
    std::uint64_t operator()(std::uint64_t bound) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state % bound;
    }
};
// Any table is written or refused with a type; what is written reads back, twice the same.
void Mutations() {
    const std::vector<std::string> seeds{"2024-02-29T12:34:56.789", "12345678901234567890.5e-3", "23:59:59.9999", "_x005F_x0041_", "TRUE", "#N/A", "\xe6\xbc\xa2\xf0\x9f\x98\x80", " a & b\r\n", "1e308", "0.1", ""};
    const std::string alphabet = "0123456789-:.TZe+_x\x01\xff \n&";
    unsigned written = 0, refused = 0;
    for (std::uint64_t seed = 1; seed <= 4000; ++seed) {
        Random random{seed * 0x9e3779b97f4a7c15ull};
        Table table;
        table.columns = 1 + random(5);
        table.rows.resize(random(6));
        for (auto& row : table.rows)
            for (std::uint64_t c = 0; c < table.columns; ++c) {
                auto cell = Cell(static_cast<CellKind>(random(6)), seeds[random(seeds.size())]);
                for (auto n = random(4); n > 0; --n) {
                    const auto at = random(cell.value.size() + 1);
                    if (random(2) && at < cell.value.size()) cell.value[at] = alphabet[random(alphabet.size())];
                    else if (random(2)) cell.value.insert(at, 1, alphabet[random(alphabet.size())]);
                    else cell.value.resize(at);
                }
                if (random(3) == 0) cell.formatted = seeds[random(seeds.size())];
                row.push_back(std::move(cell));
            }
        if (random(40) == 0 && !table.rows.empty()) table.rows[0].pop_back();
        const xlsxw::Options options{random(8) ? "Data" : seeds[random(seeds.size())], random(2) == 0, random(2) == 0};
        const auto result = xlsxw::Write(table, options);
        Check(xlsxw::Write(table, options).bytes == result.bytes, "not deterministic");
        if (!result) {
            Check(result.bytes.empty() && (result.error == xlsxw::Error::invalid_text || result.error == xlsxw::Error::invalid_table || result.error == xlsxw::Error::invalid_sheet_name), "unexpected failure");
            ++refused;
            continue;
        }
        ++written;
        const auto read = Reread(result);
        const auto& c = result.counts;
        std::uint64_t filled = 0, kept = 0;
        for (const auto& row : table.rows)
            for (const auto& cell : row) filled += cell.kind != CellKind::empty || !cell.value.empty();
        for (const auto& row : read.rows)
            for (const auto& cell : row) kept += cell.kind != CellKind::empty;
        Check(c.text + c.numbers + c.booleans + c.dates + c.errors == filled && kept <= filled, "cells lost");
        // A second trip changes nothing: the written workbook is a fixed point.
        const auto again = Reread(xlsxw::Write(read, options));
        bool same = again.columns == read.columns && again.rows.size() == read.rows.size();
        for (std::size_t r = 0; same && r < read.rows.size(); ++r) same = read.rows[r] == again.rows[r];
        Check(same, "second trip differs, seed " + std::to_string(seed) + ": " + Difference(read, again));
    }
    Check(written > 1000 && refused > 100, "sweep lost its balance: " + std::to_string(written) + "/" + std::to_string(refused));
}
// Every cut of a workbook is refused by the reader: the writer leaves no slack at the end.
void Truncation() {
    const auto bytes = xlsxw::Write(Column({T("a"), N("1"), D("2024-01-01")})).bytes;
    for (std::size_t cut = 0; cut < bytes.size(); ++cut) Check(!Read(std::span(bytes).first(cut)), "truncated workbook accepted");
}

// The built-in xlsx and csv formats, as the converter registers them.
void AddBuiltIns(registry::Registry& target) {
    for (const auto format : {tabular::TableFormat::xlsx, tabular::TableFormat::csv}) {
        const std::string id = format == tabular::TableFormat::xlsx ? "xlsx" : "csv";
        target.addFormat({id, id, "table", {id}, "application/" + id, {}});
        target.addDecoder({id, "table", {}, [format](registry::Bytes source, const registry::Options&, const registry::Limits&) {
            auto read = tabular::ReadTable(format, source);
            if (!read) return registry::DecodeFailure(std::string(tabular::ErrorCode(read.error)), std::string(tabular::ErrorMessage(read.error)));
            registry::Decoded result;
            result.model = registry::MakeModel("table", std::move(read.table));
            return result;
        }, {}});
    }
}
std::string Reported(const registry::Registry::Conversion& conversion, std::string_view name) {
    for (const auto& [key, value] : conversion.report)
        if (key == name) return value;
    return {};
}
void Registry() {
    registry::Registry formats;
    AddBuiltIns(formats);
    arken_fmt_xlsxw_register(formats);
    Check(formats.formats().size() == 2 && formats.encoders().size() == 1 && formats.samples().size() == 1, "unexpected registrations");
    for (const auto& sample : formats.samples()) {
        registry::Options options;
        options.set("sheet_name", "Typed cells");
        options.set("header_row", "true");
        const auto converted = formats.convert(sample.format, "xlsx", sample.bytes, options);
        Check(bool(converted) && converted.bytes == sample.bytes && converted.route == "decode:table:encode" && Reported(converted, "lossy_output").empty(), "sample is not a fixed point");
        Check(bool(formats.convert(sample.format, "xlsx", sample.bytes)), "sample without options");
    }
    const std::string csv = "id,n\n12345678901234567890,1.50\n\"a\nb\",true\n";
    const auto source = kit::AsBytes(csv);
    const auto converted = formats.convert("csv", "xlsx", source);
    Check(bool(converted) && Reported(converted, "numbers_beyond_precision") == "1" && Reported(converted, "lossy_output") == "true" && Reported(converted, "text_cells") == "3", "csv route");
    const auto fails = [&](const char* name, const char* value, const char* code) {
        registry::Options options;
        options.set(name, value);
        const auto result = formats.convert("csv", "xlsx", source, options);
        Check(!result && result.failure->code == code, std::string("option accepted: ") + name);
    };
    fails("sheet_name", "a/b", "invalid_options");
    fails("sheet_name", "", "invalid_options");
    fails("header_row", "yes", "invalid_options");
    fails("long_numbers", "exact", "invalid_options");
    fails("quality", "5", "invalid_options");
    registry::Options text;
    text.set("long_numbers", "text");
    Check(Reported(formats.convert("csv", "xlsx", source, text), "numbers_as_text") == "1", "long_numbers");
    registry::Limits limits;
    limits.maximumItems = 5;
    Check(formats.convert("csv", "xlsx", source, {}, limits).failure->code == "cell_limit", "maximumItems ignored");
    limits = {};
    limits.maximumOutputBytes = 1000;
    Check(formats.convert("csv", "xlsx", source, {}, limits).failure->code == "output_limit", "maximumOutputBytes ignored");
    const auto bulky = "a,b\nc," + std::string(40000, 'x');
    const auto refused = formats.convert("csv", "xlsx", kit::AsBytes(bulky));
    Check(!refused && refused.failure->code == "cell_text_limit" && Has(refused.failure->message, "B2"), "cell named in the failure");
}

std::vector<std::byte> Load(const char* path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot read the input");
    const std::string text{std::istreambuf_iterator<char>(file), {}};
    const auto bytes = kit::AsBytes(text);
    return {bytes.begin(), bytes.end()};
}
void Save(const std::string& path, const std::vector<std::byte>& bytes) {
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file) throw std::runtime_error("cannot write the output");
}
// Oracle modes. --write: tables whose expected values xlsxw_oracle.py knows. --rewrite: one
// existing workbook through the built-in reader and this writer, compared after a re-read.
void WriteOracle(const std::string& path) {
    Table table;
    table.columns = 3;
    const auto add = [&](std::string label, TableCell cell) { table.rows.push_back({T(std::move(label)), std::move(cell), TableCell{}}); };
    add("label", T("value"));
    for (const char* n : {"0", "-12.5", "1e5", "0.1", "123456789012345678", "3.1415926535897931", "5e-324", "1.7976931348623157e308"}) add(std::string("n:") + n, N(n));
    for (const char* d : {"1900-01-01", "1900-02-28", "1900-03-01", "2024-02-29", "9999-12-31", "2024-02-29T00:00:00", "1999-12-31T23:59:58", "2011-03-04T05:06:07.089", "08:30:00", "23:59:59.250", "30:15:00"}) add(std::string("d:") + d, D(d));
    add("b:1", B("true"));
    add("b:0", B("false"));
    add("e:#N/A", Cell(CellKind::error, "#N/A"));
    for (const char* t : {"plain", " padded ", "two\nlines", "cr\r\nlf", "<&>\"'", "=1+1", "007", "_x0041_", "\xe6\xbc\xa2\xf0\x9f\x98\x80", "\ttab"}) add(std::string("t:") + t, T(t));
    const auto result = xlsxw::Write(table, {"R&D <1>", true, false});
    if (!result) throw std::runtime_error("oracle table refused");
    Save(path, result.bytes);
}
int Rewrite(const char* input, const char* output) {
    const auto read = Read(Load(input));
    if (!read) {
        std::printf("unreadable %s\n", std::string(tabular::ErrorCode(read.error)).c_str());
        return 3;
    }
    const auto result = xlsxw::Write(read.table);
    if (!result) {
        std::printf("refused %s %s\n", std::string(xlsxw::ErrorCode(result.error)).c_str(), result.cell.c_str());
        return 4;
    }
    Save(output, result.bytes);
    const auto difference = Difference(read.table, Reread(result));
    const auto& c = result.counts;
    std::printf("%s\ttext=%llu numbers=%llu booleans=%llu dates=%llu errors=%llu lossy=%d numbers_as_text=%llu dates_as_text=%llu errors_as_text=%llu\t%s\n", difference.empty() ? "equal" : "different",
        static_cast<unsigned long long>(c.text), static_cast<unsigned long long>(c.numbers), static_cast<unsigned long long>(c.booleans), static_cast<unsigned long long>(c.dates),
        static_cast<unsigned long long>(c.errors), c.lossy(), static_cast<unsigned long long>(c.numbersAsText), static_cast<unsigned long long>(c.datesAsText), static_cast<unsigned long long>(c.errorsAsText), difference.c_str());
    return difference.empty() ? 0 : 5;
}
} // namespace
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(xlsxw::revision).c_str());
            return 0;
        }
    try {
        if (argc == 3 && !std::strcmp(argv[1], "--write")) {
            WriteOracle(argv[2]);
            return 0;
        }
        if (argc == 4 && !std::strcmp(argv[1], "--rewrite")) return Rewrite(argv[2], argv[3]);
        Numbers();
        Dates();
        Texts();
        OtherKinds();
        Presentation();
        SheetNames();
        Bounds();
        Mutations();
        Truncation();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("XLSX writer checks passed: %u\n", checks);
    return 0;
}
