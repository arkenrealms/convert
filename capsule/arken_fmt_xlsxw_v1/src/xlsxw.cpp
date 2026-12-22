#include "arken_fmt_xlsxw_v1/xlsxw.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include "arken_document_extraction_v1/kit.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <locale>
#include <map>
#include <sstream>

namespace arken::fmt::xlsxw {
namespace {
namespace document = arken::document::v1;
namespace kit = document::kit;
using document::tabular::CellKind;
using document::tabular::TableCell;

struct Failed {
    Error error;
    std::string cell;
};

bool Digit(char c) { return c >= '0' && c <= '9'; }
bool HexDigit(char c) { return Digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool EqualsNoCase(std::string_view a, std::string_view lowered) {
    if (a.size() != lowered.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const char c = a[i] >= 'A' && a[i] <= 'Z' ? static_cast<char>(a[i] - 'A' + 'a') : a[i];
        if (c != lowered[i]) return false;
    }
    return true;
}
// Strict UTF-8: false for overlong forms, surrogates, values past U+10FFFF and truncation.
bool NextCharacter(std::string_view s, std::size_t& at, char32_t& out) {
    const auto lead = static_cast<unsigned char>(s[at]);
    if (lead < 0x80) {
        out = lead;
        ++at;
        return true;
    }
    const std::size_t length = lead >= 0xc2 && lead <= 0xdf ? 2 : lead >= 0xe0 && lead <= 0xef ? 3 : lead >= 0xf0 && lead <= 0xf4 ? 4 : 0;
    if (length == 0 || s.size() - at < length) return false;
    char32_t value = lead & (0xffu >> (length + 1));
    for (std::size_t i = 1; i < length; ++i) {
        const auto next = static_cast<unsigned char>(s[at + i]);
        if ((next & 0xc0) != 0x80) return false;
        value = (value << 6) | (next & 0x3fu);
    }
    if ((length == 3 && value < 0x800) || (length == 4 && value < 0x10000) || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return false;
    out = value;
    at += length;
    return true;
}
// Characters XML 1.0 cannot carry at all, even as a character reference.
bool NeedsEscape(char32_t c) { return (c < 0x20 && c != '\t' && c != '\n' && c != '\r') || c == 0xfffe || c == 0xffff; }
bool EscapedAt(std::string_view s, std::size_t at) {
    char32_t c = 0;
    return at < s.size() && NextCharacter(s, at, c) && NeedsEscape(c);
}
// An underscore that a reader would take for the start of an _xHHHH_ escape. The closing
// underscore may also be the first character of an escape written right after it.
bool LooksEscaped(std::string_view s, std::size_t at) {
    return s.size() - at >= 7 && s[at] == '_' && s[at + 1] == 'x' && HexDigit(s[at + 2]) && HexDigit(s[at + 3]) && HexDigit(s[at + 4])
        && HexDigit(s[at + 5]) && (s[at + 6] == '_' || EscapedAt(s, at + 6));
}
void AppendEscape(std::string& out, char32_t c) {
    constexpr std::string_view digits = "0123456789ABCDEF";
    out += "_x";
    for (int shift = 12; shift >= 0; shift -= 4) out.push_back(digits[(c >> shift) & 15u]);
    out.push_back('_');
}
// ST_Xstring content of valid UTF-8, for element text or an attribute value.
std::uint64_t AppendXstring(std::string& out, std::string_view s) {
    std::uint64_t escaped = 0;
    for (std::size_t at = 0; at < s.size();) {
        const std::size_t start = at;
        if (LooksEscaped(s, at)) {
            AppendEscape(out, '_');
            ++escaped;
            ++at;
            continue;
        }
        char32_t c = 0;
        if (!NextCharacter(s, at, c)) throw Failed{Error::invalid_text, {}}; // checked by Measure
        if (NeedsEscape(c)) {
            AppendEscape(out, c);
            ++escaped;
            continue;
        }
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\r': out += "&#13;"; break; // a bare CR would be read as LF
        default: out.append(s.substr(start, at - start));
        }
    }
    return escaped;
}
bool Wide(char32_t c) {
    return (c >= 0x1100 && c <= 0x115f) || (c >= 0x2e80 && c <= 0xa4cf) || (c >= 0xac00 && c <= 0xd7a3) || (c >= 0xf900 && c <= 0xfaff)
        || (c >= 0xfe30 && c <= 0xfe6f) || (c >= 0xff00 && c <= 0xff60) || (c >= 0xffe0 && c <= 0xffe6) || (c >= 0x1f300 && c <= 0x1faff)
        || (c >= 0x20000 && c <= 0x3fffd);
}
struct Measured {
    std::uint64_t units = 0; // UTF-16
    std::uint64_t width = 0; // columns of the longest line
    bool lines = false;
};
// Stops at the first character past the cell bound, so an oversized cell costs nothing more.
Error Measure(std::string_view s, Measured& out) {
    std::uint64_t line = 0;
    for (std::size_t at = 0; at < s.size();) {
        char32_t c = 0;
        if (!NextCharacter(s, at, c)) return Error::invalid_text;
        out.units += c > 0xffff ? 2 : 1;
        if (out.units > maximumCellCharacters) return Error::cell_text_limit;
        if (c == '\n') {
            out.lines = true;
            line = 0;
        } else {
            line += Wide(c) ? 2 : 1;
        }
        out.width = std::max(out.width, line);
    }
    return Error::none;
}

std::string ColumnName(std::uint64_t column) {
    std::string out;
    for (auto c = column + 1; c > 0; c = (c - 1) / 26) out.insert(out.begin(), static_cast<char>('A' + (c - 1) % 26));
    return out;
}
std::string CellName(std::uint64_t row, std::uint64_t column) { return ColumnName(column) + std::to_string(row + 1); }

// ---- Numbers ----
struct Number {
    std::string_view text;     // xsd:double lexical form, without a leading '+'
    std::string digits;        // significant digits: no leading or trailing zeros; empty for zero
    bool simple = false;       // few digits and a small exponent: certainly in range and preserved
};
// [+-] digits [. digits] [e[+-]digits] with at least one mantissa digit.
bool ParseNumber(std::string_view s, Number& out) {
    if (!s.empty() && s[0] == '+') {
        s.remove_prefix(1);
        if (!s.empty() && s[0] == '-') return false;
    }
    std::size_t at = !s.empty() && s[0] == '-' ? 1 : 0;
    std::size_t mantissa = 0;
    std::uint64_t length = 0; // places of the mantissa, a bound on its own exponent
    bool point = false;
    for (; at < s.size() && (Digit(s[at]) || (s[at] == '.' && !point)); ++at) {
        ++length;
        if (s[at] == '.') {
            point = true;
            continue;
        }
        ++mantissa;
        if (s[at] != '0' || !out.digits.empty()) out.digits.push_back(s[at]);
    }
    if (mantissa == 0) return false;
    std::size_t exponentDigits = 0;
    if (at < s.size() && (s[at] == 'e' || s[at] == 'E')) {
        ++at;
        if (at < s.size() && (s[at] == '+' || s[at] == '-')) ++at;
        const auto start = at;
        while (at < s.size() && Digit(s[at])) ++at;
        exponentDigits = at - start;
        if (exponentDigits == 0) return false;
    }
    if (at != s.size()) return false;
    while (!out.digits.empty() && out.digits.back() == '0') out.digits.pop_back();
    out.text = s;
    out.simple = out.digits.size() <= 15 && length <= 100 && exponentDigits <= 2;
    return true;
}
// Nearest binary64; false when the value overflows or a nonzero value vanishes. Uses a stream
// with the classic locale because floating-point from_chars is missing on supported macOS.
bool ToDouble(const Number& number, double& out) {
    std::istringstream input{std::string(number.text)};
    input.imbue(std::locale::classic());
    double value = 0;
    input >> std::noskipws >> value;
    if (!input.eof() || !std::isfinite(value)) return false;
    if (input.fail() && (value == 0 || std::abs(value) >= std::numeric_limits<double>::min())) return false;
    if (value == 0 && !number.digits.empty()) return false;
    out = value;
    return true;
}
std::string Shortest(double value) {
    std::array<char, 64> buffer{};
    const auto end = arken::number_text::ToChars(buffer.data(), buffer.data() + buffer.size(), value);
    return std::string(buffer.data(), end.ptr);
}
// True when the double, printed with as many significant digits as the text has, prints those
// digits: the text says nothing that the double does not keep.
bool Preserved(const Number& number, double value) {
    const auto count = number.digits.size();
    if (count == 0) return true;
    if (count > 800) return false; // no binary64 has more significant digits than 767
    std::array<char, 900> buffer{};
    const auto end = arken::number_text::ToChars(buffer.data(), buffer.data() + buffer.size(), std::abs(value), std::chars_format::scientific, static_cast<int>(count - 1));
    if (end.ec != std::errc{}) return false;
    std::string digits;
    for (const char* p = buffer.data(); p != end.ptr && *p != 'e'; ++p)
        if (*p != '.') digits.push_back(*p);
    return digits == number.digits;
}

// ---- Dates ----
constexpr std::int64_t dayMilliseconds = 86'400'000;
// Serial 2958465 is 9999-12-31, the last day Excel knows.
constexpr std::int64_t maximumSerialMilliseconds = 2'958'466 * dayMilliseconds;
enum Style : unsigned { general, wrapped, date, dateTime, dateTimeFraction, time, timeFraction, elapsed, elapsedFraction, styleCount };
struct Serial {
    std::int64_t milliseconds = 0;
    Style style = general;
    bool rounded = false;
};
bool TakeDigits(std::string_view& s, std::size_t count, std::int64_t& out) {
    if (s.size() < count) return false;
    std::int64_t value = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (!Digit(s[i])) return false;
        value = value * 10 + (s[i] - '0');
    }
    out = value;
    s.remove_prefix(count);
    return true;
}
bool Take(std::string_view& s, char c) {
    if (s.empty() || s[0] != c) return false;
    s.remove_prefix(1);
    return true;
}
// Days since 1970-01-01 of a proleptic Gregorian date with a positive year.
std::int64_t DaysFromCivil(std::int64_t y, std::int64_t m, std::int64_t d) {
    y -= m <= 2 ? 1 : 0;
    const auto era = (y >= 0 ? y : y - 399) / 400;
    const auto yearOfEra = y - era * 400;
    const auto dayOfYear = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear - 719468;
}
// The rest of ":mm[:ss[.f+]]" after the hours; the whole text must be consumed.
bool Clock(std::string_view s, std::int64_t hours, Serial& out, bool& fraction) {
    std::int64_t minutes = 0, seconds = 0, milliseconds = 0;
    if (!Take(s, ':') || !TakeDigits(s, 2, minutes) || minutes > 59) return false;
    if (Take(s, ':')) {
        if (!TakeDigits(s, 2, seconds) || seconds > 59) return false;
        if (Take(s, '.') || Take(s, ',')) {
            if (s.empty()) return false;
            std::int64_t scale = 100;
            for (std::size_t i = 0; i < s.size(); ++i, scale /= 10) {
                if (!Digit(s[i])) return false;
                milliseconds += (s[i] - '0') * scale;
                if (i == 3 && s[i] >= '5') ++milliseconds;
                if (i >= 3 && s[i] != '0') out.rounded = true;
            }
            s = {};
        }
    }
    fraction = milliseconds % 1000 != 0;
    out.milliseconds += ((hours * 60 + minutes) * 60 + seconds) * 1000 + milliseconds;
    return s.empty();
}
// YYYY-MM-DD, YYYY-MM-DD(T| )hh:mm[:ss[.f+]] or h+:mm[:ss[.f+]] to a 1900-system serial.
bool ParseIso(std::string_view s, Serial& out) {
    bool fraction = false;
    const auto digits = std::find_if_not(s.begin(), s.end(), Digit) - s.begin();
    if (static_cast<std::size_t>(digits) < s.size() && s[static_cast<std::size_t>(digits)] == ':') {
        std::int64_t hours = 0;
        if (digits < 1 || digits > 8 || !TakeDigits(s, static_cast<std::size_t>(digits), hours) || !Clock(s, hours, out, fraction)) return false;
        const bool over = out.milliseconds >= dayMilliseconds;
        out.style = over ? (fraction ? elapsedFraction : elapsed) : (fraction ? timeFraction : time);
        return out.milliseconds < maximumSerialMilliseconds;
    }
    std::int64_t year = 0, month = 0, day = 0;
    if (!TakeDigits(s, 4, year) || !Take(s, '-') || !TakeDigits(s, 2, month) || !Take(s, '-') || !TakeDigits(s, 2, day)) return false;
    constexpr std::array<int, 12> lengths{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (year < 1900 || month < 1 || month > 12 || day < 1) return false;
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (day > lengths[static_cast<std::size_t>(month - 1)] + (month == 2 && leap ? 1 : 0)) return false;
    // Day 1 is 1900-01-01. The system counts a 1900-02-29 that never was as day 60.
    auto serial = DaysFromCivil(year, month, day) + 25568;
    if (serial >= 60) ++serial;
    out.milliseconds = serial * dayMilliseconds;
    out.style = date;
    if (s.empty()) return true;
    std::int64_t hours = 0;
    if ((!Take(s, 'T') && !Take(s, ' ')) || !TakeDigits(s, 2, hours) || hours > 23 || !Clock(s, hours, out, fraction)) return false;
    // Rounding up from 1900-02-28 must not land on the day that never was.
    if (out.milliseconds / dayMilliseconds == 60) out.milliseconds += dayMilliseconds;
    out.style = fraction ? dateTimeFraction : dateTime;
    return out.milliseconds < maximumSerialMilliseconds;
}
// The serial as text: the source's own serial when it names the same millisecond (an XLSX
// source keeps it in `formatted`), so converting a workbook does not disturb it.
std::string SerialText(const Serial& serial, std::string_view original) {
    Number number;
    double value = 0;
    if (!original.empty() && original.size() <= 32 && original[0] != '-' && ParseNumber(original, number) && number.text.size() == original.size()
        && ToDouble(number, value) && value < 3e6 && std::llround(value * static_cast<double>(dayMilliseconds)) == serial.milliseconds)
        return std::string(original);
    if (serial.milliseconds % dayMilliseconds == 0) return std::to_string(serial.milliseconds / dayMilliseconds);
    return Shortest(static_cast<double>(serial.milliseconds) / static_cast<double>(dayMilliseconds));
}
// True when the text is the serial of this moment in the 1900 or the 1904 system, which an XLSX
// source keeps behind a date. Any other number, such as a bare year, is a display text.
bool SourceSerial(const Serial& serial, std::string_view original) {
    constexpr std::int64_t offset1904 = 1462 * dayMilliseconds;
    Number number;
    double value = 0;
    if (!ParseNumber(original, number) || !ToDouble(number, value) || !(value >= 0 && value < 3e6)) return false;
    const auto milliseconds = std::llround(value * static_cast<double>(dayMilliseconds));
    return milliseconds == serial.milliseconds || milliseconds + offset1904 == serial.milliseconds;
}
bool KnownError(std::string_view s) {
    for (const std::string_view known : {"#NULL!", "#DIV/0!", "#VALUE!", "#REF!", "#NAME?", "#NUM!", "#N/A", "#GETTING_DATA"})
        if (s == known) return true;
    return false;
}

// ---- Parts ----
constexpr std::string_view declaration = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
constexpr std::string_view mainNamespace = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
constexpr std::string_view officeRelationships = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
constexpr std::string_view contentTypes =
    "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
    "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
    "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
    "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
    "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
    "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
    "<Override PartName=\"/xl/sharedStrings.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml\"/>"
    "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>"
    "<Override PartName=\"/docProps/app.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.extended-properties+xml\"/>"
    "</Types>";
constexpr std::string_view packageRelationships =
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
    "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>"
    "<Relationship Id=\"rId3\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/extended-properties\" Target=\"docProps/app.xml\"/>"
    "</Relationships>";
constexpr std::string_view workbookRelationships =
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
    "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
    "<Relationship Id=\"rId3\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/sharedStrings\" Target=\"sharedStrings.xml\"/>"
    "</Relationships>";
// No created or modified time: the same table gives the same file.
constexpr std::string_view coreProperties =
    "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\""
    " xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:creator>Arken Convert</dc:creator></cp:coreProperties>";

std::string Part(std::string_view body) { return std::string(declaration).append(body); }
std::string AppProperties(std::string_view sheetName) {
    std::string out(declaration);
    out += "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\""
           " xmlns:vt=\"http://schemas.openxmlformats.org/officeDocument/2006/docPropsVTypes\"><Application>Arken Convert</Application>"
           "<HeadingPairs><vt:vector size=\"2\" baseType=\"variant\"><vt:variant><vt:lpstr>Worksheets</vt:lpstr></vt:variant>"
           "<vt:variant><vt:i4>1</vt:i4></vt:variant></vt:vector></HeadingPairs><TitlesOfParts><vt:vector size=\"1\" baseType=\"lpstr\"><vt:lpstr>";
    kit::AppendXmlText(out, sheetName);
    return out += "</vt:lpstr></vt:vector></TitlesOfParts></Properties>";
}
std::string Workbook(std::string_view sheetName) {
    std::string out(declaration);
    out.append("<workbook xmlns=\"").append(mainNamespace).append("\" xmlns:r=\"").append(officeRelationships);
    out += "\"><workbookPr/><bookViews><workbookView xWindow=\"0\" yWindow=\"0\" windowWidth=\"24000\" windowHeight=\"12000\"/></bookViews><sheets><sheet name=\"";
    AppendXstring(out, sheetName);
    return out += "\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>";
}
// cellXfs hold every Style twice: regular, then bold for the header row.
std::string Styles() {
    std::string out(declaration);
    out.append("<styleSheet xmlns=\"").append(mainNamespace);
    out += "\"><numFmts count=\"6\"><numFmt numFmtId=\"164\" formatCode=\"yyyy\\-mm\\-dd\"/><numFmt numFmtId=\"165\" formatCode=\"yyyy\\-mm\\-dd\\ hh:mm:ss\"/>"
           "<numFmt numFmtId=\"166\" formatCode=\"yyyy\\-mm\\-dd\\ hh:mm:ss.000\"/><numFmt numFmtId=\"167\" formatCode=\"hh:mm:ss\"/>"
           "<numFmt numFmtId=\"168\" formatCode=\"hh:mm:ss.000\"/><numFmt numFmtId=\"169\" formatCode=\"[h]:mm:ss.000\"/></numFmts>"
           "<fonts count=\"2\"><font><sz val=\"11\"/><name val=\"Calibri\"/><family val=\"2\"/></font><font><b/><sz val=\"11\"/><name val=\"Calibri\"/><family val=\"2\"/></font></fonts>"
           "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill></fills>"
           "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
           "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs><cellXfs count=\"";
    out += std::to_string(2 * styleCount) + "\">";
    constexpr std::array<int, styleCount> formats{0, 0, 164, 165, 166, 167, 168, 46, 169}; // 46 is the built-in [h]:mm:ss
    for (int bold = 0; bold < 2; ++bold)
        for (std::size_t style = 0; style < formats.size(); ++style) {
            out += "<xf numFmtId=\"" + std::to_string(formats[style]) + "\" fontId=\"" + std::to_string(bold) + "\" fillId=\"0\" borderId=\"0\" xfId=\"0\"";
            if (formats[style]) out += " applyNumberFormat=\"1\"";
            if (bold) out += " applyFont=\"1\"";
            out += style == wrapped ? " applyAlignment=\"1\"><alignment wrapText=\"1\"/></xf>" : "/>";
        }
    return out += "</cellXfs><cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles></styleSheet>";
}

class Writer {
public:
    Writer(const Table& table, const Options& options, const Limits& limits) : table_(table), options_(options), limits_(limits) {}
    std::vector<std::byte> Run(Counts& counts) {
        if (!ValidSheetName(options_.sheetName)) throw Failed{Error::invalid_sheet_name, {}};
        if (table_.rows.size() > maximumRows) throw Failed{Error::row_limit, {}};
        if (table_.columns > maximumColumns) throw Failed{Error::column_limit, {}};
        if (table_.rows.size() * table_.columns > limits_.maximumCells) throw Failed{Error::cell_limit, {}};
        for (const auto& row : table_.rows)
            if (row.size() != table_.columns) throw Failed{Error::invalid_table, {}};
        for (std::uint64_t c = 0; c < table_.columns; ++c) names_.push_back(ColumnName(c));
        widths_.resize(static_cast<std::size_t>(table_.columns));
        for (row_ = 0; row_ < table_.rows.size(); ++row_) Row();
        counts_.sharedStrings = strings_.size();
        counts_.trailingEmptyRows = table_.rows.size() - usedRows_;
        counts_.trailingEmptyColumns = table_.columns - usedColumns_;

        kit::ZipWriteOptions zip;
        zip.maximumOutputBytes = limits_.maximumOutputBytes;
        kit::ZipWriter out(zip);
        // The writer keeps its first failure, so only Finish needs a check.
        out.Add("[Content_Types].xml", Part(contentTypes));
        out.Add("_rels/.rels", Part(packageRelationships));
        out.Add("docProps/app.xml", AppProperties(options_.sheetName));
        out.Add("docProps/core.xml", Part(coreProperties));
        out.Add("xl/workbook.xml", Workbook(options_.sheetName));
        out.Add("xl/_rels/workbook.xml.rels", Part(workbookRelationships));
        {
            const auto sheet = Worksheet();
            out.Add("xl/worksheets/sheet1.xml", sheet);
        }
        out.Add("xl/styles.xml", Styles());
        std::string shared(declaration);
        shared.append("<sst xmlns=\"").append(mainNamespace).append("\" count=\"").append(std::to_string(counts_.text));
        shared.append("\" uniqueCount=\"").append(std::to_string(strings_.size())).append("\">").append(items_).append("</sst>");
        out.Add("xl/sharedStrings.xml", shared);
        auto archive = out.Finish();
        if (archive.error == document::Error::output_limit || archive.error == document::Error::zip_size_limit || archive.error == document::Error::invalid_options)
            throw Failed{Error::output_limit, {}};
        if (!archive) throw Failed{Error::allocation_failed, {}};
        counts = counts_;
        return std::move(archive.bytes);
    }

private:
    [[noreturn]] void Fail(Error error) const { throw Failed{error, CellName(row_, column_)}; }
    void Row() {
        const auto number = std::to_string(row_ + 1);
        bool open = false;
        for (column_ = 0; column_ < table_.columns; ++column_) {
            const auto& cell = table_.rows[static_cast<std::size_t>(row_)][static_cast<std::size_t>(column_)];
            if (cell.kind == CellKind::empty && cell.value.empty()) {
                if (!cell.formatted.empty()) ++counts_.displayTextsDropped;
                continue;
            }
            if (!open) sheet_ += "<row r=\"" + number + "\">";
            open = true;
            sheet_ += "<c r=\"";
            sheet_ += names_[static_cast<std::size_t>(column_)];
            sheet_ += number;
            sheet_ += '"';
            Cell(cell);
            usedRows_ = row_ + 1;
            usedColumns_ = std::max(usedColumns_, column_ + 1);
            if (sheet_.size() + items_.size() > limits_.maximumExpandedBytes) throw Failed{Error::expanded_limit, {}};
        }
        if (open) sheet_ += "</row>";
    }
    // Attributes after r, then the value. `type` is empty for a number.
    void Put(Style style, std::string_view type, std::string_view value, std::uint64_t width) {
        const auto index = static_cast<unsigned>(style) + (options_.headerRow && row_ == 0 ? static_cast<unsigned>(styleCount) : 0u);
        if (index) sheet_ += " s=\"" + std::to_string(index) + '"';
        if (!type.empty()) sheet_.append(" t=\"").append(type).append("\"");
        sheet_.append("><v>").append(value).append("</v></c>");
        auto& widest = widths_[static_cast<std::size_t>(column_)];
        widest = std::max(widest, width + (options_.headerRow && row_ == 0 ? 1 : 0));
    }
    void Carried(const TableCell& cell, std::string_view written) {
        if (!cell.formatted.empty() && cell.formatted != written && cell.formatted != cell.value) ++counts_.displayTextsDropped;
    }
    void Cell(const TableCell& cell) {
        switch (cell.kind) {
        case CellKind::empty: // a value without a kind is still content
        case CellKind::text: return Text(cell);
        case CellKind::number: return NumberCell(cell);
        case CellKind::boolean: {
            const bool yes = EqualsNoCase(cell.value, "true") || cell.value == "1";
            if (!yes && !EqualsNoCase(cell.value, "false") && cell.value != "0") {
                ++counts_.booleansAsText;
                return Text(cell);
            }
            ++counts_.booleans;
            Carried(cell, yes ? "1" : "0");
            return Put(general, "b", yes ? "1" : "0", 5);
        }
        case CellKind::date: return DateCell(cell);
        case CellKind::error:
            if (!KnownError(cell.value)) {
                ++counts_.errorsAsText;
                return Text(cell);
            }
            ++counts_.errors;
            Carried(cell, cell.value);
            return Put(general, "e", cell.value, cell.value.size());
        }
        Fail(Error::invalid_table);
    }
    void NumberCell(const TableCell& cell) {
        Number number;
        double value = 0;
        if (!ParseNumber(cell.value, number) || (!number.simple && !ToDouble(number, value))) {
            ++counts_.numbersAsText;
            return Text(cell);
        }
        const bool preserved = number.simple || Preserved(number, value);
        if (!preserved && options_.longNumbersAsText) {
            ++counts_.numbersAsText;
            return Text(cell);
        }
        if (!preserved) ++counts_.numbersBeyondPrecision;
        ++counts_.numbers;
        std::string rewritten;
        if (number.text.size() > 255) {
            rewritten = Shortest(value); // never a `simple` number, so value is set
            number.text = rewritten;
            ++counts_.numbersRewritten;
        }
        Carried(cell, number.text);
        Put(general, {}, number.text, std::min<std::uint64_t>(number.text.size(), 20));
    }
    void DateCell(const TableCell& cell) {
        Serial serial;
        if (!ParseIso(cell.value, serial)) {
            ++counts_.datesAsText;
            return Text(cell);
        }
        ++counts_.dates;
        if (serial.rounded) ++counts_.fractionsRounded;
        if (serial.style == elapsed || serial.style == elapsedFraction) ++counts_.elapsedTimes;
        const auto text = SerialText(serial, cell.formatted);
        if (!SourceSerial(serial, cell.formatted)) Carried(cell, text);
        constexpr std::array<std::uint64_t, styleCount> widths{0, 0, 10, 19, 23, 8, 12, 12, 16};
        Put(serial.style, {}, text, widths[serial.style]);
    }
    void Text(const TableCell& cell) {
        Measured measured;
        if (const auto error = Measure(cell.value, measured); error != Error::none) Fail(error);
        ++counts_.text;
        Carried(cell, cell.value);
        const auto [found, added] = strings_.try_emplace(std::string_view(cell.value), static_cast<std::uint32_t>(strings_.size()));
        if (added) {
            const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
            const bool preserve = !cell.value.empty() && (space(cell.value.front()) || space(cell.value.back()));
            items_ += preserve ? "<si><t xml:space=\"preserve\">" : "<si><t>";
            counts_.escapedCharacters += AppendXstring(items_, cell.value);
            items_ += "</t></si>";
        }
        Put(measured.lines ? wrapped : general, "s", std::to_string(found->second), measured.width);
    }
    std::string Worksheet() {
        std::string out(declaration);
        out.append("<worksheet xmlns=\"").append(mainNamespace).append("\"><dimension ref=\"A1");
        if (usedRows_ > 1 || usedColumns_ > 1) out += ":" + CellName(usedRows_ - 1, usedColumns_ - 1);
        out += "\"/><sheetViews><sheetView tabSelected=\"1\" workbookViewId=\"0\"";
        out += options_.headerRow && usedRows_ > 0
            ? "><pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/><selection pane=\"bottomLeft\" activeCell=\"A2\" sqref=\"A2\"/></sheetView></sheetViews>"
            : "/></sheetViews>";
        out += "<sheetFormatPr defaultRowHeight=\"15\"/>";
        AppendWidths(out);
        if (sheet_.empty()) return out += "<sheetData/></worksheet>";
        out.append("<sheetData>").append(sheet_);
        std::string().swap(sheet_);
        return out += "</sheetData></worksheet>";
    }
    // Excel stores n characters of an 11 point Calibri column as n + 5/7. Columns that fit the
    // default width of 8 are left alone; 60 bounds the rest.
    void AppendWidths(std::string& out) const {
        const auto width = [&](std::size_t c) -> std::uint64_t { return widths_[c] <= 8 ? 0 : std::min<std::uint64_t>(widths_[c] + 1, 60); };
        bool open = false;
        for (std::size_t first = 0; first < widths_.size();) {
            std::size_t last = first;
            while (last + 1 < widths_.size() && width(last + 1) == width(first)) ++last;
            if (const auto n = width(first)) {
                if (!open) out += "<cols>";
                open = true;
                out += "<col min=\"" + std::to_string(first + 1) + "\" max=\"" + std::to_string(last + 1) + "\" width=\"" + std::to_string(n) + ".7109375\" customWidth=\"1\"/>";
            }
            first = last + 1;
        }
        if (open) out += "</cols>";
    }

    // An ordered map keyed by length first: bounded work whatever the strings are.
    struct ShorterFirst {
        bool operator()(std::string_view a, std::string_view b) const noexcept { return a.size() != b.size() ? a.size() < b.size() : a < b; }
    };
    const Table& table_;
    const Options& options_;
    const Limits& limits_;
    Counts counts_;
    std::uint64_t row_ = 0, column_ = 0, usedRows_ = 0, usedColumns_ = 0;
    std::vector<std::string> names_;
    std::vector<std::uint64_t> widths_;
    std::map<std::string_view, std::uint32_t, ShorterFirst> strings_; // keys borrow the table
    std::string sheet_, items_; // rows, shared string items
};
} // namespace

bool ValidSheetName(std::string_view name) noexcept {
    if (name.empty() || name.size() > maximumSheetNameCharacters * 4 || name.front() == '\'' || name.back() == '\'' || EqualsNoCase(name, "history")) return false;
    std::uint64_t units = 0;
    for (std::size_t at = 0; at < name.size();) {
        char32_t c = 0;
        if (!NextCharacter(name, at, c) || c < 0x20 || c == 0x7f || NeedsEscape(c)) return false;
        if (c < 0x80 && std::string_view(":\\/?*[]").find(static_cast<char>(c)) != std::string_view::npos) return false;
        units += c > 0xffff ? 2 : 1;
    }
    return units <= maximumSheetNameCharacters;
}
Result Write(const Table& table, const Options& options, const Limits& limits) noexcept {
    Result result;
    try {
        result.bytes = Writer(table, options, limits).Run(result.counts);
    } catch (Failed& failed) {
        result.error = failed.error;
        result.cell = std::move(failed.cell);
    } catch (...) { // std::bad_alloc, or std::length_error for the same reason
        result.error = Error::allocation_failed;
    }
    return result;
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::invalid_sheet_name: return "invalid_sheet_name";
    case Error::invalid_table: return "invalid_table";
    case Error::invalid_text: return "invalid_text";
    case Error::row_limit: return "row_limit";
    case Error::column_limit: return "column_limit";
    case Error::cell_text_limit: return "cell_text_limit";
    case Error::cell_limit: return "cell_limit";
    case Error::expanded_limit: return "expanded_limit";
    case Error::output_limit: return "output_limit";
    case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "";
    case Error::invalid_sheet_name:
        return "A sheet name needs 1 to 31 characters, without : \\ / ? * [ ] or control characters, without an apostrophe first or last, and may not be History.";
    case Error::invalid_table: return "The table is not rectangular or holds an unknown cell kind.";
    case Error::invalid_text: return "A cell holds text that is not valid UTF-8.";
    case Error::row_limit: return "The table has more than the 1,048,576 rows an Excel worksheet holds.";
    case Error::column_limit: return "The table has more than the 16,384 columns an Excel worksheet holds.";
    case Error::cell_text_limit: return "A cell holds more than the 32,767 characters an Excel cell holds.";
    case Error::cell_limit: return "The table has more cells than this conversion admits.";
    case Error::expanded_limit: return "The worksheet is larger than this conversion admits.";
    case Error::output_limit: return "The workbook is larger than this conversion admits.";
    case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "Unknown failure.";
}
} // namespace arken::fmt::xlsxw
