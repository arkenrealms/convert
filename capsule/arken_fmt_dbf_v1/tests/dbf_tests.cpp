#include "arken_fmt_dbf_v1/dbf.hpp"
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

// Every check runs without arguments. Two manual modes serve tests/dbf_oracle.py:
//   --read FILE [ENCODING] [deleted]   one line per cell row: K<TAB>value..., escaped
//   --write IN OUT [CODE_PAGE]         the same lines back into a .dbf
namespace {
namespace dbf = arken::fmt::dbf;
namespace registry = arken::file_conversion::v1::registry;
using arken::document::v1::tabular::CellKind;
using arken::document::v1::tabular::TableCell;
using Raw = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
void Error(const dbf::DecodeResult& result, dbf::Error error, const std::string& what) {
    Check(result.error == error && result.table.rows.empty() && !dbf::ErrorCode(error).empty() && !dbf::ErrorMessage(error).empty(),
        what + ": got " + std::string(dbf::ErrorCode(result.error)));
}
void Error(const dbf::EncodeResult& result, dbf::Error error, const std::string& what) {
    Check(result.error == error && result.bytes.empty(), what + ": got " + std::string(dbf::ErrorCode(result.error)));
}
TableCell Cell(CellKind kind, std::string value) { return {kind, std::move(value), {}}; }
TableCell Text(std::string value) { return Cell(CellKind::text, std::move(value)); }
TableCell Num(std::string value) { return Cell(CellKind::number, std::move(value)); }
TableCell Bool(std::string value) { return Cell(CellKind::boolean, std::move(value)); }
TableCell Day(std::string value) { return Cell(CellKind::date, std::move(value)); }
dbf::Table Make(std::vector<std::vector<TableCell>> rows) {
    dbf::Table table;
    table.columns = rows.empty() ? 0 : rows.front().size();
    table.rows = std::move(rows);
    return table;
}

// Builds files of every layout by hand, independently of the encoder.
struct Column { std::string name; char type; unsigned length; unsigned decimals = 0; unsigned flags = 0; };
struct File {
    unsigned version = 3, driver = 0;
    std::vector<Column> columns;
    std::vector<std::string> records; // complete, with the flag byte
    std::string driverName;
    bool terminator = true;
    unsigned backlink = 0, padding = 0;
    std::string end = "\x1a";
};
std::string Le(std::uint64_t v, int n) {
    std::string s;
    for (int i = 0; i < n; ++i) s.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
    return s;
}
std::string BeText(std::uint64_t v, int n) {
    auto s = Le(v, n);
    std::reverse(s.begin(), s.end());
    return s;
}
std::string Padded(std::string s, std::size_t n) { s.resize(n, '\0'); return s; }
Raw Bytes(const std::string& s) {
    Raw out;
    for (const char c : s) out.push_back(static_cast<std::byte>(c));
    return out;
}
Raw Build(const File& f) {
    const bool seven = f.version == 4 || f.version == 0x8c;
    unsigned record = 1 + f.padding;
    std::string fields;
    for (const auto& c : f.columns) {
        record += c.length + (c.type == 'C' ? c.decimals * 256 : 0);
        const char type[] = {c.type, '\0'};
        if (seven) fields += Padded(c.name, 32) + std::string(type, 1) + Le(c.length, 1) + Le(c.decimals, 1) + std::string(13, '\0');
        else fields += Padded(c.name, 11) + std::string(type, 1) + std::string(4, '\0') + Le(c.length, 1) + Le(c.decimals, 1) + Le(c.flags, 1) + std::string(13, '\0');
    }
    if (f.terminator) fields += '\r';
    fields += std::string(f.backlink, '\0');
    std::string header = Le(f.version, 1) + "\x7c\x02\x1d" + Le(f.records.size(), 4);
    header += Le(32 + (seven ? 36 : 0) + fields.size(), 2) + Le(record, 2) + std::string(17, '\0') + Le(f.driver, 1) + std::string(2, '\0');
    if (seven) header += Padded(f.driverName, 36);
    header += fields;
    for (const auto& r : f.records) header += r;
    return Bytes(header + f.end);
}
const TableCell& At(const dbf::DecodeResult& r, std::size_t row, std::size_t column) {
    Check(bool(r), "decode failed: " + std::string(dbf::ErrorCode(r.error)));
    return r.table.rows.at(row).at(column);
}
void Is(const TableCell& cell, CellKind kind, const std::string& value, const std::string& formatted = {}) {
    Check(cell.kind == kind && cell.value == value && cell.formatted == formatted,
        "expected '" + value + "', got '" + cell.value + "' (" + cell.formatted + ")");
}

void Classic() {
    File f;
    f.columns = {{"NAME", 'C', 6}, {"N", 'N', 7, 2}, {"F", 'F', 12, 3}, {"L", 'L', 1}, {"D", 'D', 8}, {"M", 'M', 10}};
    f.records = {
        " Ann   " "  12.50" " 1.5e+003   " "T" "20240229" "         7",
        "*Gone  " "      1" "           2" "F" "19000101" "          ",
        " " "      " "       " "            " " " "        " "0000000000",
        " a\0b c " + std::string(), // replaced below: needs an embedded NUL
        " x     " "*******" "        nan " "Z" "20230229" "          ",
        " y     " "  -.5  " "        +007" "n" "00000000" "          ",
        " z     " "   1,25" "          5." "?" "        " "          "};
    f.records[3] = std::string(" a\0b c ", 7) + std::string(7, '\0') + "           0" + "y" + std::string(8, '\0') + std::string(10, '\0');
    auto r = dbf::Decode(Build(f));
    Is(At(r, 0, 0), CellKind::text, "NAME");
    Is(At(r, 0, 5), CellKind::text, "M");
    Is(At(r, 1, 0), CellKind::text, "Ann");
    Is(At(r, 1, 1), CellKind::number, "12.50");
    Is(At(r, 1, 2), CellKind::number, "1.5e+003");
    Is(At(r, 1, 3), CellKind::boolean, "TRUE", "T");
    Is(At(r, 1, 4), CellKind::date, "2024-02-29", "20240229");
    for (std::size_t c = 0; c < 6; ++c) Is(At(r, 2, c), CellKind::empty, "");
    Is(At(r, 1, 5), CellKind::empty, "");
    Is(At(r, 3, 0), CellKind::text, "a");
    Is(At(r, 3, 1), CellKind::empty, "");
    Is(At(r, 3, 2), CellKind::number, "0");
    Is(At(r, 3, 4), CellKind::empty, "");
    Is(At(r, 4, 1), CellKind::empty, "");
    Is(At(r, 4, 2), CellKind::text, "nan");
    Is(At(r, 4, 3), CellKind::text, "Z");
    Is(At(r, 4, 4), CellKind::text, "20230229");
    Is(At(r, 5, 1), CellKind::number, "-0.5", "-.5");
    Is(At(r, 5, 2), CellKind::number, "7", "+007");
    Is(At(r, 5, 3), CellKind::boolean, "FALSE", "n");
    Is(At(r, 6, 1), CellKind::number, "1.25", "1,25");
    Is(At(r, 6, 2), CellKind::number, "5", "5.");
    const auto& p = r.report;
    Check(p.version == 3 && p.records == 6 && p.columns == 6 && p.deletedRecords == 1 && p.memoFields == 1 && p.memoValuesBlank == 1
        && p.overflowValues == 1 && p.invalidValues == 3 && p.bytesAfterNul == 2 && p.endMarker && p.trailingBytes == 0
        && p.lastUpdate == "2024-02-29" && p.encoding == "us-ascii" && p.encodingSource == "detected" && p.headerTerminator, "report counts");
    dbf::DecodeOptions options;
    options.includeDeleted = true; options.header = false;
    r = dbf::Decode(Build(f), options);
    Check(bool(r) && r.table.rows.size() == 7 && r.table.rows[1][0].value == "Gone" && r.report.records == 7 && r.report.deletedRecords == 1, "deleted records not included");

    // Header variations.
    f.records.resize(1);
    f.terminator = false;
    r = dbf::Decode(Build(f));
    Check(bool(r) && !r.report.headerTerminator, "missing terminator rejected");
    for (const char stray : {'\n', '\0'}) {
        auto old = f;
        old.terminator = true;
        auto bytes = Build(old);
        bytes[32 + 6 * 32] = static_cast<std::byte>(stray);
        r = dbf::Decode(bytes);
        Check(bool(r) && !r.report.headerTerminator && r.table.columns == 6, "stray terminator byte rejected");
        old.backlink = 20;
        bytes = Build(old);
        bytes[32 + 6 * 32] = static_cast<std::byte>(stray);
        Check(bool(dbf::Decode(bytes)) == (stray == '\0'), "gap after a stray terminator");
    }
    f.terminator = true; f.end.clear();
    r = dbf::Decode(Build(f));
    Check(bool(r) && !r.report.endMarker, "missing end marker rejected");
    f.end = "\x1a" "abc";
    Check(dbf::Decode(Build(f)).report.trailingBytes == 3, "trailing bytes not counted");
    f.end = "abc";
    Check(dbf::Decode(Build(f)).report.trailingBytes == 3, "unmarked trailing bytes not counted");
    f.end = "\x1a"; f.padding = 4; f.records[0] += "xxxx";
    Check(dbf::Decode(Build(f)).report.recordPaddingBytes == 4, "record padding not counted");
    f.padding = 0; f.records[0].resize(f.records[0].size() - 4); f.records[0][0] = '\0';
    Check(dbf::Decode(Build(f)).report.nulRecordFlags == 1, "NUL record flag not counted");
    f.records.clear();
    r = dbf::Decode(Build(f));
    Check(bool(r) && r.table.rows.size() == 1 && r.report.records == 0, "table without records");
    // Long character fields keep the high length byte in the decimal count.
    f = {};
    f.columns = {{"LONG", 'C', 44, 1}};
    f.records = {" " + std::string(300, 'q')};
    Check(At(dbf::Decode(Build(f)), 1, 0).value.size() == 300, "300-byte character field");
    // ... and noise in that byte is ignored when the record length says so.
    auto noisy = Build({3, 0, {{"A", 'C', 3}}, {" abc"}, {}, true, 0, 0, "\x1a"});
    noisy[32 + 17] = std::byte{2};
    Is(At(dbf::Decode(noisy), 1, 0), CellKind::text, "abc");
    // Two long fields, one with a damaged high byte: neither length reading fits the record.
    auto damaged = Build({3, 0, {{"A", 'C', 10}, {"B", 'C', 44, 1}, {"C", 'C', 5}}, {" " + std::string(315, 'q')}, {}, true, 0, 0, "\x1a"});
    Check(bool(dbf::Decode(damaged)), "long field baseline");
    damaged[32 + 17] = std::byte{1};
    Error(dbf::Decode(damaged), dbf::Error::invalid_header, "damaged long field length");
    // A date field wider than its eight digits.
    f = {};
    f.columns = {{"D", 'D', 10}};
    f.records = {" 20180101  ", "           ", " 2018-01-01"};
    const auto wide = dbf::Decode(Build(f));
    Is(At(wide, 1, 0), CellKind::date, "2018-01-01", "20180101");
    Is(At(wide, 2, 0), CellKind::empty, "");
    Is(At(wide, 3, 0), CellKind::text, "2018-01-01");
    Check(wide.report.invalidValues == 1, "wide date report");
}
void FoxPro() {
    File f;
    f.version = 0x32; f.driver = 0xc9; f.backlink = 263;
    f.columns = {{"I", 'I', 4}, {"Y", 'Y', 8, 4}, {"T", 'T', 8, 0, 2}, {"B", 'B', 8}, {"G", 'G', 4}, {"V", 'V', 6, 0, 2},
        {"Q", 'Q', 4, 0, 4}, {"C", 'C', 4}, {"_NullFlags", '0', 1, 0, 5}};
    // Null-flag bits in field order: T null, V length, V null, Q length.
    const std::string time = Le(2460311, 4) + Le(45296789, 4); // 2024-01-01 12:34:56.789
    f.records = {
        " " + Le(0x80000000u, 4) + Le(static_cast<std::uint64_t>(-5), 8) + time + Le(std::bit_cast<std::uint64_t>(-0.1), 8) + Le(9, 4)
            + std::string("ab \0\0\3", 6) + std::string("\1\xfe\0\2", 4) + "\xcf\xf0  " + Le(0x0a, 1),
        " " + Le(7, 4) + Le(0x7fffffffffffffffull, 8) + time + Le(std::bit_cast<std::uint64_t>(1e300), 8) + Le(0, 4)
            + "sixsix" + "four" + "    " + Le(0x01, 1),
        " " + Le(0, 4) + Le(0x8000000000000000ull, 8) + Le(0, 8) + Le(0x7ff8000000000000ull, 8) + std::string("    ")
            + "nulled" + std::string(4, '\0') + "\xff   " + Le(0x04 | 0x08, 1),
        " " + Le(0, 4) + Le(0, 8) + Le(12, 8) + Le(0, 8) + Le(0, 4) + std::string("abcde\x7f", 6) + "wxyz" + "    " + Le(0x02, 1)};
    const auto r = dbf::Decode(Build(f));
    Check(bool(r) && r.report.systemFields == 1 && r.table.columns == 8, "system field shown");
    Is(At(r, 1, 0), CellKind::number, "-2147483648");
    Is(At(r, 1, 1), CellKind::number, "-0.0005");
    Is(At(r, 1, 2), CellKind::date, "2024-01-01T12:34:56.789");
    Is(At(r, 1, 3), CellKind::number, "-0.1");
    Is(At(r, 1, 4), CellKind::empty, "");
    Is(At(r, 1, 5), CellKind::text, "ab ");
    Is(At(r, 1, 6), CellKind::text, "01fe");
    Is(At(r, 1, 7), CellKind::text, "\xd0\x9f\xd1\x80");
    Is(At(r, 2, 1), CellKind::number, "922337203685477.5807");
    Is(At(r, 2, 2), CellKind::empty, "");
    Is(At(r, 2, 3), CellKind::number, "1e+300");
    Is(At(r, 2, 5), CellKind::text, "sixsix");
    Is(At(r, 2, 6), CellKind::text, "666f7572");
    Is(At(r, 3, 1), CellKind::number, "-922337203685477.5808");
    Is(At(r, 3, 2), CellKind::empty, "");
    Is(At(r, 3, 3), CellKind::text, "nan");
    Is(At(r, 3, 5), CellKind::empty, "");
    Is(At(r, 3, 6), CellKind::empty, "");
    Is(At(r, 4, 2), CellKind::text, "0c00000000000000");
    Is(At(r, 4, 5), CellKind::text, "abcde");
    Check(r.report.nullValues == 2 && r.report.memoValuesBlank == 1 && r.report.encoding == "cp1251" && r.report.encodingSource == "declared"
        && r.report.hexValues == 4 && r.report.invalidValues == 2, "FoxPro report");
    // Calendar limits of the Julian day conversion.
    File t;
    t.version = 0x30;
    t.columns = {{"T", 'T', 8}};
    const std::pair<std::uint64_t, const char*> days[] = {{1721426, "0001-01-01T00:00:00"}, {2440588, "1970-01-01T00:00:00"},
        {2451604, "2000-02-29T00:00:00"}, {2451605, "2000-03-01T00:00:00"}, {5373484, "9999-12-31T00:00:00"}};
    for (const auto& day : days) t.records.push_back(" " + Le(day.first, 8));
    t.records.push_back(" " + Le(5373485, 8));
    t.records.push_back(" " + Le(2440587, 4) + Le(86'400'000, 4));
    t.records.push_back(" " + Le(5373484, 4) + Le(86'400'000, 4));
    t.records.push_back(" " + Le(2440587, 4) + Le(86'400'001, 4));
    const auto dates = dbf::Decode(Build(t));
    for (std::size_t i = 0; i < std::size(days); ++i) Is(At(dates, i + 1, 0), CellKind::date, days[i].second);
    Is(At(dates, 7, 0), CellKind::date, "1970-01-01T00:00:00");
    Check(dates.report.invalidValues == 3, "out-of-range date-times not counted");
    t.columns = {{"T", 'T', 14}};
    t.records = {" 20240131235959", " 20240131245959"};
    Is(At(dbf::Decode(Build(t)), 1, 0), CellKind::date, "2024-01-31T23:59:59", "20240131235959");
    Check(dbf::Decode(Build(t)).report.invalidValues == 1, "hour 24 accepted");
}
void OtherLayouts() {
    // dBASE 7: long names, big-endian numbers with inverted signs.
    File f;
    f.version = 0x8c; f.driverName = "DB850US0";
    f.columns = {{"A long field name", 'C', 4}, {"ID", '+', 4}, {"I", 'I', 4}, {"O", 'O', 8}, {"B", 'B', 10}};
    const auto real = [](double v) {
        const auto bits = std::bit_cast<std::uint64_t>(v);
        return BeText(bits >> 63 ? ~bits : bits ^ 0x8000000000000000ull, 8);
    };
    f.records = {" \x89  " + std::string(" ") + BeText(0x80000001u, 4) + BeText(0x7ffffffeu, 4) + real(2.5) + "         1",
        " abcd" + BeText(0x80000002u, 4) + BeText(0, 4) + real(-1234.5) + "          "};
    auto r = dbf::Decode(Build(f));
    Is(At(r, 0, 0), CellKind::text, "A long field name");
    Is(At(r, 1, 0), CellKind::text, "\xc3\xab");
    Is(At(r, 1, 1), CellKind::number, "1");
    Is(At(r, 1, 2), CellKind::number, "-2");
    Is(At(r, 1, 3), CellKind::number, "2.5");
    Is(At(r, 2, 2), CellKind::empty, "");
    Is(At(r, 2, 3), CellKind::number, "-1234.5");
    Check(r.report.encoding == "cp850" && r.report.memoValuesBlank == 1, "dBASE 7 report");
    // dBASE II.
    std::string two = std::string("\x02\x01\x00\x0c\x1f\x54\x0a\x00", 8) + Padded("CODE", 11) + "C\x04" + std::string(3, '\0')
        + Padded("QTY", 11) + "N\x05" + std::string(2, '\0') + "\x01" "\r";
    two.resize(521, '\0');
    two += " ab  " "  1.5" "\x1a";
    r = dbf::Decode(Bytes(two));
    Is(At(r, 1, 0), CellKind::text, "ab");
    Is(At(r, 1, 1), CellKind::number, "1.5");
    Check(r.report.lastUpdate == "1984-12-31" && r.table.columns == 2, "dBASE II header");
}
void Encodings() {
    File f;
    f.columns = {{"T", 'C', 4}};
    f.records = {" \x82\xe9  "};
    const auto decode = [&](unsigned driver, const std::string& option = "auto") {
        f.driver = driver;
        dbf::DecodeOptions options;
        options.encoding = option;
        return dbf::Decode(Build(f), options);
    };
    Is(At(decode(0x01), 1, 0), CellKind::text, "\xc3\xa9\xce\x98");                   // cp437
    Is(At(decode(0x02), 1, 0), CellKind::text, "\xc3\xa9\xc3\x9a");                   // cp850
    Is(At(decode(0xc8), 1, 0), CellKind::text, "\xe2\x80\x9a\xc3\xa9");               // cp1250
    Is(At(decode(0xc9), 1, 0), CellKind::text, "\xe2\x80\x9a\xd0\xb9");               // cp1251
    Is(At(decode(0x03), 1, 0), CellKind::text, "\xe2\x80\x9a\xc3\xa9");               // cp1252
    Is(At(decode(0x00), 1, 0), CellKind::text, "\xe2\x80\x9a\xc3\xa9");               // detected
    Is(At(decode(0x57), 1, 0), CellKind::text, "\xe2\x80\x9a\xc3\xa9");
    Is(At(decode(0x01, "cp1251"), 1, 0), CellKind::text, "\xe2\x80\x9a\xd0\xb9");     // override
    Check(decode(0x00).report.encodingSource == "detected" && decode(0x01, "cp1251").report.encodingSource == "option", "encoding source");
    auto r = decode(0xf0);
    Is(At(r, 1, 0), CellKind::text, "\xef\xbf\xbd\xef\xbf\xbd");
    Check(r.report.replacedCharacters == 2, "undecodable bytes not counted");
    Error(decode(0x7b), dbf::Error::unsupported_encoding, "cp932 text");
    Error(decode(0x69), dbf::Error::unsupported_encoding, "Mazovia text");
    Check(bool(decode(0x7b, "cp1252")), "override of an unsupported page");
    Error(decode(0, "cp9999"), dbf::Error::invalid_options, "unknown encoding");
    f.records = {" \x81   "};
    Check(decode(0x03).report.replacedCharacters == 1, "undefined byte not counted");
    f.records = {" abc "};
    Check(decode(0x7b).report.encoding == "cp932", "ASCII text of an unsupported page");
    // Detection of UTF-8, with a character cut at the field width.
    f.records = {" \xc3\xa9  ", " abc\xc3"};
    r = decode(0x57);
    Is(At(r, 1, 0), CellKind::text, "\xc3\xa9");
    Is(At(r, 2, 0), CellKind::text, "abc\xef\xbf\xbd");
    Check(r.report.encoding == "utf-8" && r.report.replacedCharacters == 1, "UTF-8 detection");
    f.records = {" abc\xc3"};
    Check(decode(0).report.encoding == "cp1252", "a lone lead byte is not UTF-8");
    // pyshp 2 cuts UTF-8 field names at 10 bytes, inside a character.
    f.columns[0].name = "\xe4\xba\xba\xe5\x8f\xa3\xe7\xbb\x9f\xe8";
    f.records = {" \xc3\xa9  "};
    r = decode(0);
    Is(At(r, 0, 0), CellKind::text, "\xe4\xba\xba\xe5\x8f\xa3\xe7\xbb\x9f\xef\xbf\xbd");
    Is(At(r, 1, 0), CellKind::text, "\xc3\xa9");
    Check(r.report.encoding == "utf-8" && r.report.replacedCharacters == 1, "UTF-8 detection with a cut name");
    f.columns[0].name.resize(7); // malformed in a short name, so not UTF-8
    Check(decode(0).report.encoding == "cp1252", "a short malformed name is not UTF-8");
}
void Rejections() {
    File f;
    f.columns = {{"A", 'C', 3}, {"B", 'N', 3}};
    f.records = {" abc  1", " def  2"};
    const auto good = Build(f);
    Check(bool(dbf::Decode(good)) && dbf::LooksLikeDbf(good), "baseline");
    const auto patched = [&](std::size_t at, unsigned value) {
        auto bad = good;
        bad[at] = static_cast<std::byte>(value);
        return dbf::Decode(bad);
    };
    Error(dbf::Decode({}), dbf::Error::truncated, "empty");
    Error(patched(0, 0x90), dbf::Error::unsupported_version, "MiraMon");
    Error(patched(0, 0x50), dbf::Error::unsupported_version, "PK");
    Error(patched(15, 1), dbf::Error::encrypted, "encrypted");
    Error(patched(8, 32), dbf::Error::invalid_header, "short header length");
    Error(patched(8, 90), dbf::Error::invalid_header, "header ends inside a descriptor");
    Error(patched(9, 0xff), dbf::Error::truncated, "header longer than the file");
    Error(patched(10, 6), dbf::Error::invalid_header, "record shorter than its fields");
    Error(patched(10, 0), dbf::Error::invalid_header, "zero record length");
    Error(patched(4, 3), dbf::Error::truncated, "more records than the file holds");
    Error(patched(7, 0xff), dbf::Error::truncated, "absurd record count");
    Error(patched(32 + 11, 'X'), dbf::Error::unsupported_field_type, "unknown field type");
    Error(patched(32 + 11, '@'), dbf::Error::unsupported_field_type, "dBASE 7 timestamp");
    Error(patched(32 + 11, 'Q'), dbf::Error::unsupported_field_type, "varbinary outside FoxPro");
    Error(patched(32 + 11, 'I'), dbf::Error::unsupported_field_type, "three-byte integer");
    Error(patched(32 + 11, 'D'), dbf::Error::unsupported_field_type, "three-byte date");
    Error(patched(97, 'x'), dbf::Error::invalid_record, "unknown record flag");
    Error(patched(32, 0x0d), dbf::Error::no_fields, "no fields");
    auto zero = good;
    zero[32 + 16] = std::byte{0};
    Error(dbf::Decode(zero), dbf::Error::unsupported_field_type, "zero-length field");
    dbf::Limits limits;
    limits.maximumSourceBytes = good.size();
    Check(bool(dbf::Decode(good, {}, limits)), "source limit boundary");
    limits.maximumSourceBytes = good.size() - 1;
    Error(dbf::Decode(good, {}, limits), dbf::Error::source_limit, "source limit");
    limits = {}; limits.maximumCells = 6;
    Check(bool(dbf::Decode(good, {}, limits)), "cell limit boundary");
    limits.maximumCells = 5;
    Error(dbf::Decode(good, {}, limits), dbf::Error::item_limit, "cell limit");
    limits = {};
    const std::uint64_t model = 3 * (sizeof(std::vector<TableCell>) + 2 * sizeof(TableCell)) + 10;
    limits.maximumModelBytes = model;
    Check(bool(dbf::Decode(good, {}, limits)), "model limit boundary");
    for (std::uint64_t less = model - 1; less > model - 12; --less) {
        limits.maximumModelBytes = less;
        Error(dbf::Decode(good, {}, limits), dbf::Error::model_limit, "model limit");
    }
}
void Writing() {
    const std::string long300(300, 'a');
    auto table = Make({
        {Text("name"), Text("Name"), Text("a rather long name"), Text(""), Text("flag"), Text("day"), Text("mixed"), Text("wide"), Text("when"), Text("empty")},
        {Text("Zo\xc3\xab"), Num("1.5"), Num("-12"), Num("1e3"), Bool("true"), Day("2024-02-29"), Num("1"), Num("123456789012345678901"), Day("2024-01-01T01:02:03"), {}},
        {Text(long300), Num("-0.125"), Num("7"), Num("25e-1"), Bool("FALSE"), Text("1999-12-31"), Text("x "), Num("1"), {}, {}},
        {{}, {}, {}, {}, {}, {}, Bool("TRUE"), {}, {}, {}}});
    const auto written = dbf::Encode(table);
    Check(bool(written), "encode failed");
    const auto& p = written.report;
    Check(p.codePage == "cp1252" && p.records == 3 && p.columns == 10 && p.characterFields == 5 && p.numericFields == 3 && p.logicalFields == 1
        && p.dateFields == 1 && p.mixedColumnsAsText == 1 && p.numericColumnsAsText == 1 && p.truncatedValues == 1 && p.trailingBlanks == 1
        && p.renamedFields == 3, "encode report");
    Check(written.bytes[0] == std::byte{3} && written.bytes[1] == std::byte{80} && written.bytes[2] == std::byte{1} && written.bytes[29] == std::byte{3}
        && written.bytes.back() == std::byte{0x1a}, "header bytes");
    Check(dbf::Encode(table).bytes == written.bytes, "encoding is not deterministic");
    const auto r = dbf::Decode(written.bytes);
    const char* names[] = {"name", "Name_2", "a_rather_l", "FIELD4", "flag", "day", "mixed", "wide", "when", "empty"};
    for (std::size_t c = 0; c < 10; ++c) Is(At(r, 0, c), CellKind::text, names[c]);
    Is(At(r, 1, 0), CellKind::text, "Zo\xc3\xab");
    Check(At(r, 2, 0).value == std::string(254, 'a'), "254-byte text");
    Is(At(r, 1, 1), CellKind::number, "1.500");
    Is(At(r, 2, 1), CellKind::number, "-0.125");
    Is(At(r, 1, 3), CellKind::number, "1000.0");
    Is(At(r, 2, 3), CellKind::number, "2.5");
    Is(At(r, 1, 4), CellKind::boolean, "TRUE", "T");
    Is(At(r, 2, 5), CellKind::date, "1999-12-31", "19991231");
    Is(At(r, 1, 7), CellKind::text, "123456789012345678901");
    Is(At(r, 1, 8), CellKind::text, "2024-01-01T01:02:03");
    for (std::size_t c = 0; c < 10; ++c)
        if (c != 6) Is(At(r, 3, c), CellKind::empty, "");
    // Reading a written file and writing it again changes nothing.
    Check(dbf::Encode(r.table).bytes == written.bytes, "second generation differs");

    // Code pages.
    const auto page = [](const std::string& text, const std::string& name) {
        dbf::EncodeOptions options;
        options.codePage = name;
        return dbf::Encode(Make({{Text("t")}, {Text(text)}}), options);
    };
    const std::string cyrillic = "\xd0\x9f\xd1\x80", japanese = "\xe6\x97\xa5";
    for (const auto name : dbf::CodePageNames(true)) {
        const auto encoded = page("plain", std::string(name));
        Check(bool(encoded) && dbf::Decode(encoded.bytes).report.encoding == name, "driver id does not name the page back");
    }
    for (const char* name : {"cp1251", "cp866", "utf-8", "maccyrillic", "auto"}) {
        const auto encoded = page(cyrillic, name);
        Check(bool(encoded) && dbf::Decode(encoded.bytes).table.rows[1][0].value == cyrillic, "Cyrillic round trip");
    }
    Error(page(cyrillic, "cp1252"), dbf::Error::unrepresentable_text, "Cyrillic in cp1252");
    Error(page("a", "cp932"), dbf::Error::invalid_options, "cp932 output");
    Error(page("a", "koi8-r"), dbf::Error::invalid_options, "page without a driver id");
    Error(page("\xff", "auto"), dbf::Error::invalid_text, "invalid UTF-8");
    Error(page("\xed\xa0\x80", "utf-8"), dbf::Error::invalid_text, "surrogate");
    std::string many;
    for (int i = 0; i < 100; ++i) many += japanese;
    const auto cut = page(many, "auto");
    Check(cut.report.codePage == "utf-8" && cut.report.truncatedValues == 1 && dbf::Decode(cut.bytes).table.rows[1][0].value == many.substr(0, 252),
        "text is not cut between characters");
    Check(page(std::string("a\0b", 3), "auto").report.replacedNulCharacters == 1, "NUL not replaced");

    // Number shapes at the field limits.
    const auto numeric = [](const std::string& value) {
        const auto encoded = dbf::Encode(Make({{Text("n")}, {Num(value)}}));
        Check(bool(encoded), "number not written");
        const auto back = dbf::Decode(encoded.bytes);
        return std::pair(encoded.report.numericFields == 1, At(back, 1, 0).value);
    };
    Check(numeric("-1234567890123456789") == std::pair(true, std::string("-1234567890123456789")), "20-character number");
    Check(numeric("-12345678901234567890").first == false, "21-character number");
    Check(numeric("0.123456789012345678") == std::pair(true, std::string("0.123456789012345678")), "18 decimals");
    Check(numeric("1.5e-3") == std::pair(true, std::string("0.0015")), "exponent");
    Check(numeric("1e400") == std::pair(false, std::string("1e400")), "huge exponent");
    Check(numeric("0e0").second == "0" && numeric("-0").second == "-0" && numeric("1e-999999999999999999999").first == false, "edge numbers");

    // Options, shape and limits.
    dbf::EncodeOptions options;
    options.header = false; options.year = 2155; options.month = 12; options.day = 31;
    const auto bare = dbf::Encode(Make({{Num("1")}, {Num("2")}}), options);
    Check(bool(bare) && bare.report.records == 2 && bare.bytes[1] == std::byte{255}
        && At(dbf::Decode(bare.bytes), 0, 0).value == "FIELD1", "headerless table");
    options.year = 2156;
    Error(dbf::Encode(Make({{Num("1")}}), options), dbf::Error::invalid_options, "year 2156");
    options.year = 2023; options.month = 2; options.day = 29;
    Error(dbf::Encode(Make({{Num("1")}}), options), dbf::Error::invalid_options, "29 February 2023");
    Error(dbf::Encode(Make({})), dbf::Error::invalid_table, "empty table");
    auto ragged = Make({{Text("a"), Text("b")}, {Text("c")}});
    Error(dbf::Encode(ragged), dbf::Error::invalid_table, "ragged table");
    const auto wide = [](std::size_t columns) {
        std::vector<TableCell> head(columns, Text("same name")), row(columns, Text(std::string(254, 'x')));
        return dbf::Encode(Make({head, row}));
    };
    const auto widest = wide(255);
    const auto back = dbf::Decode(widest.bytes);
    Check(bool(back) && back.table.columns == 255 && back.table.rows[0][254].value == "same_n_255", "255 columns");
    Error(wide(256), dbf::Error::column_limit, "256 columns");
    dbf::Limits limits;
    limits.maximumOutputBytes = written.bytes.size();
    Check(bool(dbf::Encode(table, {}, limits)), "output limit boundary");
    --limits.maximumOutputBytes;
    Error(dbf::Encode(table, {}, limits), dbf::Error::output_limit, "output limit");
}
registry::Registry Formats() {
    registry::Registry formats;
    arken_fmt_dbf_register(formats);
    return formats;
}
void Registry() {
    const auto formats = Formats();
    Check(formats.format("dbf") && formats.formatForFileName("ROADS.DBF") == formats.format("dbf") && formats.canConvert("dbf", "dbf"), "lookup failed");
    Check(formats.samples().size() == 2, "sample count");
    for (const auto& sample : formats.samples()) {
        Check(formats.format("dbf")->sniff(sample.bytes), "sniff rejected its own sample");
        const auto once = formats.convert("dbf", "dbf", sample.bytes);
        Check(bool(once) && once.mediaType == "application/x-dbf" && once.lossy && once.route == "decode:table:encode", "sample did not convert");
        const auto twice = formats.convert("dbf", "dbf", once.bytes);
        Check(bool(twice) && twice.bytes == once.bytes, "sample output is not stable");
    }
    const auto& first = formats.samples()[0].bytes;
    auto r = dbf::Decode(first);
    Is(At(r, 1, 0), CellKind::text, "Zo\xc3\xab");
    Check(r.table.rows.size() == 3 && r.report.deletedRecords == 1, "dBASE III sample");
    r = dbf::Decode(formats.samples()[1].bytes);
    Is(At(r, 1, 0), CellKind::number, "-1");
    Is(At(r, 1, 1), CellKind::number, "1.2345");
    Is(At(r, 1, 2), CellKind::date, "1970-01-01T12:00:00");
    Is(At(r, 1, 3), CellKind::number, "1.5");
    const auto failure = [&](std::string name, std::string value) {
        registry::Options options;
        options.set(std::move(name), std::move(value));
        const auto result = formats.convert("dbf", "dbf", first, options);
        return result ? std::string() : result.failure->code;
    };
    for (const auto& bad : {std::pair("quality", "5"), std::pair("encoding", "latin"), std::pair("include_deleted", "1"), std::pair("header", "no"),
             std::pair("code_page", "koi8-r"), std::pair("last_update", "2024-02-30"), std::pair("last_update", "yesterday")})
        Check(failure(bad.first, bad.second) == "invalid_options", std::string("bad option accepted: ") + bad.first);
    for (const auto& fine : {std::pair("encoding", "cp437"), std::pair("include_deleted", "true"), std::pair("header", "false"),
             std::pair("code_page", "cp1250"), std::pair("last_update", "2024-02-29")})
        Check(failure(fine.first, fine.second).empty(), std::string("option refused: ") + fine.first);
    registry::Limits limits;
    limits.maximumItems = 11;
    Check(formats.convert("dbf", "dbf", first, {}, limits).failure->code == "item_limit", "registry item limit ignored");
    for (const char* other : {"PK\3\4", "\3", "%PDF-1.7", "RIFF"}) Check(!dbf::LooksLikeDbf(Bytes(other)), "sniff accepted another format");
    Check(!dbf::LooksLikeDbf(Raw(4096, std::byte{3})), "sniff accepted noise");
}
void Sweeps() {
    std::vector<Raw> sources;
    const auto formats = Formats();
    for (const auto& sample : formats.samples()) sources.push_back(sample.bytes);
    File f;
    f.version = 0x32;
    f.columns = {{"V", 'V', 6, 0, 2}, {"Q", 'Q', 4}, {"C", 'C', 20}, {"N", 'N', 8, 2}, {"_NullFlags", '0', 1, 0, 5}};
    for (int i = 0; i < 6; ++i) f.records.push_back(" abcde\3xyz\2" + std::string("text \xc3\xa9 text         ").substr(0, 20) + "   12.25" + Le(static_cast<unsigned>(i), 1));
    sources.push_back(Build(f));
    f.version = 0x8c;
    f.columns = {{"I", 'I', 4}, {"O", 'O', 8}, {"M", 'M', 10}};
    f.records = {" " + BeText(0x80000005u, 4) + BeText(0xc004000000000000ull, 8) + "         4"};
    sources.push_back(Build(f));
    std::string two = std::string("\x02\x01\x00\x0c\x1f\x54\x05\x00", 8) + Padded("CODE", 11) + "C\x04" + std::string(3, '\0') + "\r";
    two.resize(521, '\0');
    sources.push_back(Bytes(two + " ab  \x1a"));
    std::uint32_t seed = 20240131;
    const auto random = [&] {
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        return seed;
    };
    std::uint64_t accepted = 0, rejected = 0;
    for (const auto& source : sources) {
        Check(bool(dbf::Decode(source)), "sweep source is invalid");
        for (std::size_t cut = 0; cut + 1 < source.size(); ++cut) {
            const Raw partial(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(cut)); // exact allocation for ASan
            const auto r = dbf::Decode(partial);
            Check(!r && r.table.rows.empty(), "truncated file accepted");
            (void)dbf::LooksLikeDbf(partial);
        }
        for (int round = 0; round < 20000; ++round) {
            auto bytes = source;
            for (unsigned n = 1 + random() % 4; n > 0; --n) {
                const std::size_t span = random() % 2 ? bytes.size() : std::min<std::size_t>(bytes.size(), 72);
                bytes[random() % span] = static_cast<std::byte>(random() % 3 ? random() : random() % 40);
            }
            dbf::Limits limits;
            limits.maximumCells = 100000;
            const auto r = dbf::Decode(bytes, {}, limits);
            if (!r) { ++rejected; continue; }
            ++accepted;
            for (const auto& row : r.table.rows) Check(row.size() == r.table.columns, "ragged result");
            const auto again = dbf::Encode(r.table);
            Check(again || again.error == dbf::Error::column_limit, "accepted table cannot be written: " + std::string(dbf::ErrorCode(again.error)));
            if (again) Check(bool(dbf::Decode(again.bytes)), "written table cannot be read");
        }
    }
    Check(accepted > 1000 && rejected > 1000, "mutation sweep is not balanced");
    std::printf("mutations: %llu accepted, %llu rejected\n", static_cast<unsigned long long>(accepted), static_cast<unsigned long long>(rejected));
}

// ---- Manual modes ----
Raw Load(const char* path) {
    std::ifstream in(path, std::ios::binary);
    const std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return Bytes(all);
}
int ReadMode(int argc, char** argv) {
    dbf::DecodeOptions options;
    if (argc > 3) options.encoding = argv[3];
    options.includeDeleted = argc > 4;
    const auto r = dbf::Decode(Load(argv[2]), options);
    if (!r) { std::printf("!%s\n", std::string(dbf::ErrorCode(r.error)).c_str()); return 0; }
    const auto& p = r.report;
    std::printf("#%s %s deleted=%llu memo=%llu null=%llu overflow=%llu invalid=%llu replaced=%llu afternul=%llu hex=%llu pad=%llu nulflag=%llu trailing=%llu end=%d term=%d\n",
        p.encoding.c_str(), p.encodingSource.c_str(), static_cast<unsigned long long>(p.deletedRecords), static_cast<unsigned long long>(p.memoValuesBlank),
        static_cast<unsigned long long>(p.nullValues), static_cast<unsigned long long>(p.overflowValues), static_cast<unsigned long long>(p.invalidValues),
        static_cast<unsigned long long>(p.replacedCharacters), static_cast<unsigned long long>(p.bytesAfterNul), static_cast<unsigned long long>(p.hexValues),
        static_cast<unsigned long long>(p.recordPaddingBytes), static_cast<unsigned long long>(p.nulRecordFlags), static_cast<unsigned long long>(p.trailingBytes),
        p.endMarker, p.headerTerminator);
    for (const auto& row : r.table.rows) {
        std::string line;
        for (const auto& cell : row) {
            if (!line.empty()) line += '\t';
            line += "ETNBDX"[static_cast<int>(cell.kind)];
            for (const char c : cell.value) {
                if (c == '\\') line += "\\\\";
                else if (c == '\t') line += "\\t";
                else if (c == '\n') line += "\\n";
                else if (c == '\r') line += "\\r";
                else line += c;
            }
        }
        std::printf("%s\n", line.c_str());
    }
    return 0;
}
int WriteMode(int argc, char** argv) {
    std::ifstream in(argv[2], std::ios::binary);
    dbf::Table table;
    std::string line;
    while (std::getline(in, line)) {
        auto& row = table.rows.emplace_back();
        for (std::size_t at = 0; at <= line.size();) {
            const auto end = std::min(line.find('\t', at), line.size());
            const auto kind = std::string_view("ETNBDX").find(line.at(at));
            std::string value;
            for (std::size_t i = at + 1; i < end; ++i) {
                if (line[i] != '\\') { value += line[i]; continue; }
                const char c = line.at(++i);
                value += c == 't' ? '\t' : c == 'n' ? '\n' : c == 'r' ? '\r' : c;
            }
            row.push_back(Cell(static_cast<CellKind>(kind), value));
            at = end + 1;
        }
    }
    table.columns = table.rows.empty() ? 0 : table.rows[0].size();
    dbf::EncodeOptions options;
    if (argc > 4) options.codePage = argv[4];
    const auto encoded = dbf::Encode(table, options);
    if (!encoded) { std::printf("!%s\n", std::string(dbf::ErrorCode(encoded.error)).c_str()); return 0; }
    std::ofstream(argv[3], std::ios::binary).write(reinterpret_cast<const char*>(encoded.bytes.data()), static_cast<std::streamsize>(encoded.bytes.size()));
    std::printf("#%s truncated=%llu renamed=%llu\n", encoded.report.codePage.c_str(),
        static_cast<unsigned long long>(encoded.report.truncatedValues), static_cast<unsigned long long>(encoded.report.renamedFields));
    return 0;
}
}
int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--version")) { std::printf("%s\n", std::string(dbf::revision).c_str()); return 0; }
    try {
        if (argc > 2 && !std::strcmp(argv[1], "--read")) return ReadMode(argc, argv);
        if (argc > 3 && !std::strcmp(argv[1], "--write")) return WriteMode(argc, argv);
        Classic(); FoxPro(); OtherLayouts(); Encodings(); Rejections(); Writing(); Registry(); Sweeps();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("dBASE format checks passed: %u\n", checks);
    return 0;
}
