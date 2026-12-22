#include "detail.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>

namespace arken::fmt::odfw {
namespace {
using detail::Fail;
using detail::Inline;
using detail::Sink;
using arken::document::v1::tabular::CellKind;
using arken::document::v1::tabular::Table;
using arken::document::v1::tabular::TableCell;

constexpr std::string_view mediaType = "application/vnd.oasis.opendocument.spreadsheet";
constexpr std::string_view namespaces =
    " xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
    " xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\""
    " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\""
    " xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\""
    " xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\""
    " xmlns:number=\"urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0\"";
// Cell errors have no value type of their own in ODF; this is how LibreOffice marks them.
constexpr std::string_view errorNamespace = " xmlns:calcext=\"urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0\"";

bool Digit(char c) { return c >= '0' && c <= '9'; }

// ---- Typed values ----

struct Number {
    bool valid = false;
    bool beyondDouble = false;
    std::string_view text; // Without a leading plus sign, which not every reader admits.
};
Number ParseNumber(std::string_view value) {
    Number result;
    const bool plus = !value.empty() && value.front() == '+';
    if (plus) value.remove_prefix(1);
    std::size_t at = !plus && !value.empty() && value.front() == '-' ? 1 : 0;
    std::size_t digits = 0, significant = 0, zeros = 0;
    const auto run = [&] {
        for (; at < value.size() && Digit(value[at]); ++at) {
            ++digits;
            if (value[at] == '0') {
                if (significant) ++zeros;
            } else {
                significant += zeros + 1;
                zeros = 0;
            }
        }
    };
    run();
    if (at < value.size() && value[at] == '.') {
        ++at;
        run();
    }
    if (!digits) return result;
    const bool exponent = at < value.size();
    if (exponent) {
        if (value[at] != 'e' && value[at] != 'E') return result;
        ++at;
        if (at < value.size() && (value[at] == '+' || value[at] == '-')) ++at;
        const auto first = at;
        while (at < value.size() && Digit(value[at])) ++at;
        if (at == first || at != value.size()) return result;
    }
    // Up to 300 plain digits can neither overflow nor vanish in binary64. Everything else is
    // converted; a stream with the classic locale, because floating-point from_chars is
    // missing from some supported standard libraries.
    if (exponent || digits > 300) {
        std::istringstream input{std::string(value)};
        input.imbue(std::locale::classic());
        double parsed = 0;
        input >> std::noskipws >> parsed;
        if (!input.eof() || !std::isfinite(parsed)) return result;
        if (parsed == 0 && significant) return result;
        if (input.fail() && (parsed == 0 || std::abs(parsed) >= std::numeric_limits<double>::min())) return result;
    }
    result.valid = true;
    result.beyondDouble = significant > 17;
    result.text = value;
    return result;
}

std::optional<bool> ParseBoolean(std::string_view value) {
    const auto is = [&](std::string_view word) {
        if (value.size() != word.size()) return false;
        for (std::size_t i = 0; i < word.size(); ++i) {
            const char c = value[i];
            if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) != word[i]) return false;
        }
        return true;
    };
    if (is("true") || value == "1") return true;
    if (is("false") || value == "0") return false;
    return std::nullopt;
}

enum class Moment { invalid, date, dateTime, dateTimeFraction, time, timeFraction };
// ss[.f...] with a decimal fraction of 1 to 9 digits.
bool Seconds(std::string_view text, bool& fraction) {
    if (text.size() < 2 || !Digit(text[0]) || !Digit(text[1]) || text[0] > '5') return false;
    fraction = text.size() > 2;
    if (!fraction) return true;
    if (text[2] != '.' || text.size() < 4 || text.size() > 12) return false;
    return std::all_of(text.begin() + 3, text.end(), Digit);
}
// hh:mm:ss[.f]; `hours` receives the length of the hour digits.
bool Clock(std::string_view text, std::size_t& hours, bool& fraction) {
    hours = std::min(text.find(':'), text.size());
    if (hours < 2 || hours > 9 || !std::all_of(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(hours), Digit)) return false;
    const auto rest = text.substr(hours);
    return rest.size() >= 6 && Digit(rest[1]) && rest[1] <= '5' && Digit(rest[2]) && rest[3] == ':' && Seconds(rest.substr(4), fraction);
}
Moment ParseMoment(std::string_view value) {
    std::size_t hours = 0;
    bool fraction = false;
    if (Clock(value, hours, fraction)) return fraction ? Moment::timeFraction : Moment::time;
    auto text = value;
    if (!text.empty() && text.front() == '-') text.remove_prefix(1); // Years before the common era.
    const auto yearDigits = std::min(text.find('-'), text.size());
    if (yearDigits < 4 || yearDigits > 5 || (yearDigits == 5 && text[0] == '0') || text.size() < yearDigits + 6) return Moment::invalid;
    unsigned year = 0;
    for (std::size_t i = 0; i < yearDigits; ++i) {
        if (!Digit(text[i])) return Moment::invalid;
        year = year * 10 + static_cast<unsigned>(text[i] - '0');
    }
    const auto rest = text.substr(yearDigits);
    if (!year || !Digit(rest[1]) || !Digit(rest[2]) || rest[3] != '-' || !Digit(rest[4]) || !Digit(rest[5])) return Moment::invalid;
    const auto month = static_cast<unsigned>((rest[1] - '0') * 10 + (rest[2] - '0'));
    const auto day = static_cast<unsigned>((rest[4] - '0') * 10 + (rest[5] - '0'));
    static constexpr unsigned days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12 || day < 1) return Moment::invalid;
    // Before the common era -y is the year y BCE or, counted with a year zero, y + 1 BCE; the leap years of both are admitted.
    const auto leapYear = [](unsigned y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); };
    const bool leap = leapYear(year) || (value.front() == '-' && leapYear(year - 1));
    if (day > days[month - 1] + (month == 2 && leap ? 1u : 0u)) return Moment::invalid;
    if (rest.size() == 6) return Moment::date;
    if (rest[6] != 'T') return Moment::invalid;
    const auto clock = rest.substr(7);
    if (!Clock(clock, hours, fraction) || hours != 2 || clock[0] > '2' || (clock[0] == '2' && clock[1] > '3')) return Moment::invalid;
    return fraction ? Moment::dateTimeFraction : Moment::dateTime;
}

// ---- Styles ----

std::string DataStyles() {
    constexpr std::string_view date =
        "<number:year number:style=\"long\"/><number:text>-</number:text><number:month number:style=\"long\"/>"
        "<number:text>-</number:text><number:day number:style=\"long\"/>";
    constexpr std::string_view clock = "<number:hours number:style=\"long\"/><number:text>:</number:text><number:minutes number:style=\"long\"/><number:text>:</number:text>";
    constexpr std::string_view whole = "<number:seconds number:style=\"long\"/>";
    constexpr std::string_view fraction = "<number:seconds number:style=\"long\" number:decimal-places=\"3\"/>";
    std::string out;
    const auto add = [&](std::string_view name, std::string_view element, std::string_view attributes, std::initializer_list<std::string_view> parts) {
        out += "<number:" + std::string(element) + " style:name=\"" + std::string(name) + "\"" + std::string(attributes) + ">";
        for (const auto part : parts) out += part;
        out += "</number:" + std::string(element) + ">";
    };
    constexpr std::string_view space = "<number:text> </number:text>";
    constexpr std::string_view elapsed = " number:truncate-on-overflow=\"false\"";
    add("ND1", "date-style", "", {date});
    add("ND2", "date-style", "", {date, space, clock, whole});
    add("ND3", "date-style", "", {date, space, clock, fraction});
    add("ND4", "time-style", elapsed, {clock, whole});
    add("ND5", "time-style", elapsed, {clock, fraction});
    add("ND6", "boolean-style", "", {"<number:boolean/>"});
    for (int i = 1; i <= 6; ++i) {
        const auto n = std::to_string(i);
        out += "<style:style style:name=\"ce" + n + "\" style:family=\"table-cell\" style:parent-style-name=\"Default\" style:data-style-name=\"ND" + n + "\"/>";
    }
    return out;
}
std::string Styles() {
    std::string out(detail::xmlDeclaration);
    out += "<office:document-styles";
    out += namespaces;
    out += " office:version=\"1.3\"><office:styles><style:default-style style:family=\"table-cell\">"
           "<style:text-properties fo:font-family=\"'Liberation Sans', Arial, sans-serif\" fo:font-size=\"10pt\"/></style:default-style>"
           "<style:style style:name=\"Default\" style:family=\"table-cell\"/></office:styles>"
           "<office:automatic-styles><style:page-layout style:name=\"Page\"><style:page-layout-properties fo:margin-top=\"2cm\" fo:margin-bottom=\"2cm\""
           " fo:margin-left=\"2cm\" fo:margin-right=\"2cm\"/></style:page-layout></office:automatic-styles>"
           "<office:master-styles><style:master-page style:name=\"Default\" style:page-layout-name=\"Page\"/></office:master-styles></office:document-styles>\n";
    return out;
}

// Characters of the longest line, a rough display width, at most `most`.
std::size_t DisplayWidth(std::string_view text, std::size_t most) {
    std::size_t widest = 0, line = 0;
    for (const char c : text) {
        if (c == '\n') line = 0;
        else if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) widest = std::max(widest, ++line);
        if (widest >= most) return most;
    }
    return widest;
}

class Writer {
public:
    Writer(const OdsOptions& options, const Limits& limits, OdsReport& report)
        : options_(options), limits_(limits), report_(report),
          sink_(std::min<std::uint64_t>(limits.maximumContentBytes, Limits{}.maximumContentBytes)), inline_(sink_, Inline::Breaks::paragraph) {}

    const std::string& write(const Table& table) {
        std::uint64_t width = table.columns;
        for (const auto& row : table.rows) width = std::max<std::uint64_t>(width, row.size());
        if (width > limits_.maximumColumns) Fail(Error::column_limit);
        if (table.rows.size() > limits_.maximumRows) Fail(Error::row_limit);
        if (width && table.rows.size() > limits_.maximumCells / width) Fail(Error::cell_limit);
        report_.rows = table.rows.size();
        report_.columns = width;
        const auto columns = std::max<std::uint64_t>(width, 1);

        std::vector<std::uint8_t> widths(static_cast<std::size_t>(columns), std::uint8_t{narrow});
        bool errors = false;
        for (const auto& row : table.rows)
            for (std::size_t c = 0; c < row.size(); ++c) {
                if (row[c].kind > CellKind::error) Fail(Error::invalid_model);
                errors = errors || row[c].kind == CellKind::error;
                if (widths[c] < wide)
                    widths[c] = std::max(widths[c], static_cast<std::uint8_t>(DisplayWidth(row[c].kind == CellKind::date ? row[c].value : row[c].Display(), wide)));
            }

        sink_.raw(detail::xmlDeclaration);
        sink_.raw("<office:document-content");
        sink_.raw(namespaces);
        if (errors) sink_.raw(errorNamespace);
        sink_.raw(" office:version=\"1.3\"><office:automatic-styles>");
        bool used[wide + 1] = {};
        for (const auto w : widths) used[w] = true;
        for (std::size_t w = narrow; w <= wide; ++w) {
            if (!used[w]) continue;
            const auto hundredths = 40 + w * 20; // 0.2 cm per character of 10 pt text, plus a margin.
            sink_.raw("<style:style style:name=\"co");
            sink_.number(w);
            sink_.raw("\" style:family=\"table-column\"><style:table-column-properties style:column-width=\"");
            sink_.number(hundredths / 100);
            sink_.raw(".");
            sink_.raw(std::to_string(100 + hundredths % 100).substr(1));
            sink_.raw("cm\"/></style:style>");
        }
        sink_.raw("<style:style style:name=\"ta1\" style:family=\"table\" style:master-page-name=\"Default\"><style:table-properties table:display=\"true\"/></style:style>");
        sink_.raw(DataStyles());
        sink_.raw("</office:automatic-styles><office:body><office:spreadsheet><table:table table:name=\"");
        sink_.escapedAttribute(sheetName());
        sink_.raw("\" table:style-name=\"ta1\">");
        for (std::size_t c = 0; c < widths.size();) {
            std::size_t end = c + 1;
            while (end < widths.size() && widths[end] == widths[c]) ++end;
            sink_.raw("<table:table-column table:style-name=\"co");
            sink_.number(widths[c]);
            if (end - c > 1) {
                sink_.raw("\" table:number-columns-repeated=\"");
                sink_.number(end - c);
            }
            sink_.raw("\"/>");
            c = end;
        }
        for (const auto& row : table.rows) {
            if (row.size() != width) ++report_.raggedRows;
            sink_.raw("<table:table-row>");
            for (const auto& cell : row) this->cell(cell);
            for (std::uint64_t c = row.size(); c < columns; ++c) sink_.raw("<table:table-cell/>");
            sink_.raw("</table:table-row>");
        }
        if (table.rows.empty()) sink_.raw("<table:table-row><table:table-cell/></table:table-row>"); // A sheet has at least one row.
        sink_.raw("</table:table></office:spreadsheet></office:body></office:document-content>\n");
        report_.charactersReplaced = sink_.replaced();
        return sink_.text();
    }

private:
    static constexpr std::uint8_t narrow = 9, wide = 60; // Column widths in characters.

    std::string sheetName() {
        std::string name = options_.sheetName;
        for (std::size_t i = 0; i < name.size(); ++i) {
            const bool outer = i == 0 || i + 1 == name.size();
            if (std::string_view("[]*?:/\\").find(name[i]) != std::string_view::npos || (outer && name[i] == '\'')) {
                name[i] = '_';
                report_.sheetNameAdjusted = true;
            }
        }
        return name;
    }
    void display(std::string_view text) {
        sink_.raw("<text:p>");
        inline_.begin();
        inline_.text(text, '\0');
        sink_.raw("</text:p></table:table-cell>");
    }
    void textCell(const TableCell& cell) {
        if (!cell.formatted.empty() && cell.formatted != cell.value) ++report_.displayTextDropped;
        sink_.raw("<table:table-cell office:value-type=\"string\">");
        display(cell.value);
    }
    // The display text of a boolean or date, unless it is the raw serial number or 0/1 that a
    // workbook stores behind the value, which nobody ever saw in the cell.
    std::string_view shown(const TableCell& cell, std::string_view otherwise) {
        if (cell.formatted.empty()) return otherwise;
        if (!ParseNumber(cell.formatted).valid) return cell.formatted;
        ++report_.displayTextDropped;
        return otherwise;
    }
    void cell(const TableCell& cell) {
        switch (cell.kind) {
        case CellKind::empty:
            if (!cell.value.empty() || !cell.formatted.empty()) ++report_.displayTextDropped;
            sink_.raw("<table:table-cell/>");
            return;
        case CellKind::text: textCell(cell); return;
        case CellKind::number: {
            const auto number = ParseNumber(cell.value);
            if (!number.valid) {
                ++report_.numbersAsText;
                textCell(cell);
                return;
            }
            if (number.beyondDouble) ++report_.numbersBeyondDouble;
            sink_.raw("<table:table-cell office:value-type=\"float\" office:value=\"");
            sink_.raw(number.text);
            sink_.raw("\">");
            display(cell.formatted.empty() ? number.text : std::string_view(cell.formatted));
            return;
        }
        case CellKind::boolean: {
            const auto value = ParseBoolean(cell.value);
            if (!value) {
                ++report_.booleansAsText;
                textCell(cell);
                return;
            }
            sink_.raw("<table:table-cell table:style-name=\"ce6\" office:value-type=\"boolean\" office:boolean-value=\"");
            sink_.raw(*value ? "true\">" : "false\">");
            display(shown(cell, *value ? "TRUE" : "FALSE"));
            return;
        }
        case CellKind::date: moment(cell); return;
        case CellKind::error:
            ++report_.errorCells;
            if (!cell.formatted.empty() && cell.formatted != cell.value) ++report_.displayTextDropped;
            sink_.raw("<table:table-cell office:value-type=\"string\" calcext:value-type=\"error\">");
            display(cell.value);
            return;
        }
    }
    void moment(const TableCell& cell) {
        const std::string_view value = cell.value;
        const auto kind = ParseMoment(value);
        if (kind == Moment::invalid) {
            ++report_.datesAsText;
            textCell(cell);
            return;
        }
        sink_.raw("<table:table-cell table:style-name=\"ce");
        sink_.number(static_cast<std::uint64_t>(kind));
        if (kind == Moment::time || kind == Moment::timeFraction) {
            const auto hours = value.find(':');
            sink_.raw("\" office:value-type=\"time\" office:time-value=\"PT");
            sink_.raw(value.substr(0, hours));
            sink_.raw("H");
            sink_.raw(value.substr(hours + 1, 2));
            sink_.raw("M");
            sink_.raw(value.substr(hours + 4));
            sink_.raw("S\">");
        } else {
            sink_.raw("\" office:value-type=\"date\" office:date-value=\"");
            sink_.raw(value);
            sink_.raw("\">");
        }
        display(shown(cell, value));
    }

    const OdsOptions& options_;
    const Limits& limits_;
    OdsReport& report_;
    Sink sink_;
    Inline inline_;
};
static_assert(static_cast<int>(Moment::date) == 1 && static_cast<int>(Moment::timeFraction) == 5, "cell styles ce1..ce5 follow Moment");
} // namespace

OdsResult WriteOds(const Table& table, const OdsOptions& options, const Limits& limits) noexcept {
    OdsResult result;
    result.error = detail::Guard([&] {
        if (!detail::ValidTitle(options.title) || options.sheetName.empty() || !detail::ValidTitle(options.sheetName)) Fail(Error::invalid_options);
        Writer writer(options, limits, result.report);
        const auto& content = writer.write(table);
        result.bytes = detail::Package(mediaType, content, Styles(), options.title, limits);
    });
    if (!result) result.report = {};
    return result;
}
} // namespace arken::fmt::odfw
