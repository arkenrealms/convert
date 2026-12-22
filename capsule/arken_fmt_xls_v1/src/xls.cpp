#include "arken_fmt_xls_v1/xls.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include "arken_fmt_cfb_v1/cfb.hpp"
#include "code_pages.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <new>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace arken::fmt::xls {
namespace {
namespace cfb = arken::fmt::cfb;
using tabular::CellKind;
using tabular::TableCell;

struct Stop {
    Failure failure;
};
[[noreturn]] void Fail(std::string_view code, std::string_view message) { throw Stop{{code, message}}; }
[[noreturn]] void Truncated() { Fail("truncated", "The workbook ends in the middle of its records."); }
[[noreturn]] void CorruptRecord() { Fail("corrupt_record", "The workbook holds a malformed record."); }
[[noreturn]] void CorruptCell() { Fail("corrupt_cell", "The worksheet holds a cell outside the grid or with an inconsistent value."); }
[[noreturn]] void CorruptStrings() { Fail("corrupt_strings", "A text in the workbook is malformed, or a cell refers to a missing shared string."); }

std::uint32_t U8(Bytes b, std::size_t p) { return std::to_integer<std::uint32_t>(b[p]); }
std::uint32_t U16(Bytes b, std::size_t p) { return U8(b, p) | U8(b, p + 1) << 8; }
std::uint32_t U32(Bytes b, std::size_t p) { return U16(b, p) | U16(b, p + 2) << 16; }
double F64(Bytes b, std::size_t p) {
    return std::bit_cast<double>(std::uint64_t(U32(b, p)) | std::uint64_t(U32(b, p + 4)) << 32);
}

namespace id {
constexpr std::uint32_t formula = 0x06, eof = 0x0a, note = 0x1c, dateMode = 0x22, filePass = 0x2f, continued = 0x3c,
    codePage = 0x42, object = 0x5d, boundSheet = 0x85, mulRk = 0xbd, rString = 0xd6, xf = 0xe0, mergedCells = 0xe5,
    sst = 0xfc, labelSst = 0xfd, hyperlink = 0x1b8, number = 0x203, label = 0x204, boolErr = 0x205, string = 0x207,
    array = 0x221, table = 0x236, rk = 0x27e, format = 0x41e, sharedFormula = 0x4bc, bof = 0x809;
// Ids of the older BIFF3 and BIFF4 formula records, which some writers put into BIFF8 files.
constexpr std::uint32_t formula3 = 0x206, formula4 = 0x406;
}

struct Record {
    std::uint32_t id = 0;
    Bytes data;
    // Fields at fixed offsets: every handler states the size it needs first.
    void need(std::size_t bytes) const {
        if (data.size() < bytes) CorruptRecord();
    }
};
class Records {
public:
    Records(Bytes stream, std::size_t at) : stream_(stream), at_(at) {}
    [[nodiscard]] Record next() {
        if (stream_.size() - at_ < 4) Truncated();
        const std::uint32_t id = U16(stream_, at_), size = U16(stream_, at_ + 2);
        if (stream_.size() - at_ - 4 < size) Truncated();
        const Record record{id, stream_.subspan(at_ + 4, size)};
        at_ += 4 + std::size_t(size);
        return record;
    }
    [[nodiscard]] bool continues() const { return stream_.size() - at_ >= 4 && U16(stream_, at_) == id::continued; }

private:
    Bytes stream_;
    std::size_t at_;
};

void AppendUtf8(std::string& out, std::uint32_t c) {
    if (c < 0x80) {
        out.push_back(char(c));
    } else if (c < 0x800) {
        out.push_back(char(0xc0 | c >> 6));
        out.push_back(char(0x80 | (c & 0x3f)));
    } else if (c < 0x10000) {
        out.push_back(char(0xe0 | c >> 12));
        out.push_back(char(0x80 | (c >> 6 & 0x3f)));
        out.push_back(char(0x80 | (c & 0x3f)));
    } else {
        out.push_back(char(0xf0 | c >> 18));
        out.push_back(char(0x80 | (c >> 12 & 0x3f)));
        out.push_back(char(0x80 | (c >> 6 & 0x3f)));
        out.push_back(char(0x80 | (c & 0x3f)));
    }
}

struct Text {
    std::string value;
    std::uint32_t repaired = 0;
    bool rich = false, phonetic = false;
};
// A record and its CONTINUE records read as one byte sequence. Character data that crosses
// into the next record starts there with a new option byte (one or two bytes per character).
class Chain {
public:
    Chain(const Record& first, Records& records) {
        parts_.push_back(first.data);
        while (records.continues()) parts_.push_back(records.next().data);
    }
    explicit Chain(Bytes only) { parts_.push_back(only); }
    [[nodiscard]] bool atEnd() {
        while (part_ < parts_.size() && at_ == parts_[part_].size()) {
            ++part_;
            at_ = 0;
        }
        return part_ == parts_.size();
    }
    std::uint32_t byte() {
        if (atEnd()) CorruptStrings();
        return U8(parts_[part_], at_++);
    }
    std::uint32_t half() {
        const auto low = byte();
        return low | byte() << 8;
    }
    std::uint32_t word() {
        const auto low = half();
        return low | half() << 16;
    }
    void skip(std::uint64_t bytes) {
        while (bytes) {
            if (atEnd()) CorruptStrings();
            const auto step = std::min<std::uint64_t>(bytes, parts_[part_].size() - at_);
            at_ += static_cast<std::size_t>(step);
            bytes -= step;
        }
    }
    // BIFF8 string: length, options, [run count], [phonetic size], characters, runs, phonetic data.
    // Only a string that others follow needs its tail skipped; elsewhere a damaged tail does no harm.
    Text unicode(unsigned lengthBytes, bool followed = false) {
        Text text;
        const auto length = lengthBytes == 1 ? byte() : half();
        const auto options = byte();
        const std::uint64_t runs = options & 8 ? half() : 0;
        const std::uint64_t phonetic = options & 4 ? word() : 0;
        characters(length, options & 1, text);
        if (followed) {
            skip(runs * 4);
            skip(phonetic);
        }
        text.rich = runs != 0;
        text.phonetic = phonetic != 0;
        return text;
    }
    // BIFF5 string: length and code-page bytes.
    Text bytes(unsigned lengthBytes, unsigned codePage) {
        Text text;
        auto length = lengthBytes == 1 ? byte() : half();
        const auto* high = detail::HighHalf(codePage);
        for (; length; --length) {
            const auto c = byte();
            if (c >= 0x80 && !high)
                Fail("unsupported_code_page", "The workbook's text uses a code page this conversion does not support (double-byte East Asian or unknown).");
            const auto unit = c < 0x80 ? c : high[c - 0x80];
            if (unit == 0xfffd) ++text.repaired;
            AppendUtf8(text.value, unit);
        }
        return text;
    }

private:
    void characters(std::uint32_t length, bool wide, Text& text) {
        std::uint32_t lead = 0; // pending high surrogate
        const auto put = [&](std::uint32_t unit) {
            if (lead) {
                if (unit >= 0xdc00 && unit < 0xe000) {
                    AppendUtf8(text.value, 0x10000 + ((lead - 0xd800) << 10) + (unit - 0xdc00));
                    lead = 0;
                    return;
                }
                AppendUtf8(text.value, 0xfffd);
                ++text.repaired;
                lead = 0;
            }
            if (unit >= 0xd800 && unit < 0xdc00) {
                lead = unit;
                return;
            }
            if (unit >= 0xdc00 && unit < 0xe000) {
                unit = 0xfffd;
                ++text.repaired;
            }
            AppendUtf8(text.value, unit);
        };
        while (length) {
            if (part_ < parts_.size() && at_ == parts_[part_].size()) {
                if (atEnd()) CorruptStrings();
                wide = U8(parts_[part_], at_++) & 1;
            }
            if (part_ == parts_.size()) CorruptStrings();
            const auto data = parts_[part_];
            const auto step = std::min<std::size_t>(length, (data.size() - at_) / (wide ? 2 : 1));
            if (!step && at_ != data.size()) CorruptStrings(); // half a character before the boundary
            for (std::size_t i = 0; i < step; ++i) put(wide ? U16(data, at_ + i * 2) : U8(data, at_ + i));
            at_ += step * (wide ? 2 : 1);
            length -= static_cast<std::uint32_t>(step);
        }
        if (lead) {
            AppendUtf8(text.value, 0xfffd);
            ++text.repaired;
        }
    }
    std::vector<Bytes> parts_;
    std::size_t part_ = 0, at_ = 0;
};

// ---- Numbers and dates ----
std::string NumberText(double value) {
    if (value == 0) return "0"; // also negative zero
    std::array<char, 512> buffer{};
    const auto magnitude = std::fabs(value);
    const auto form = magnitude >= 1e-5 && magnitude < 1e21 ? std::chars_format::fixed : std::chars_format::scientific;
    const auto result = arken::number_text::ToChars(buffer.data(), buffer.data() + buffer.size(), value, form);
    return std::string(buffer.data(), result.ptr);
}
double RkValue(std::uint32_t raw) {
    const double value = raw & 2 ? double(static_cast<std::int32_t>(raw) >> 2) : std::bit_cast<double>(std::uint64_t(raw & ~3u) << 32);
    return raw & 1 ? value / 100.0 : value;
}

// eastAsian: built-in formats that are a date in some locales and a time in others.
enum class DateClass : std::uint8_t { none, date, time, datetime, eastAsian };
DateClass BuiltinClass(std::uint32_t format) {
    if (format >= 14 && format <= 17) return DateClass::date;
    if (format == 22) return DateClass::datetime;
    if ((format >= 18 && format <= 21) || (format >= 45 && format <= 47)) return DateClass::time;
    if ((format >= 27 && format <= 36) || (format >= 50 && format <= 58)) return DateClass::eastAsian;
    return DateClass::none;
}
char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
DateClass ClassifyFormat(std::string_view code) {
    std::string lowered(code);
    for (auto& c : lowered) c = Lower(c);
    const std::string_view text = lowered;
    bool date = false, time = false, month = false, era = false, digits = false;
    char last = 0; // last date or time letter, for the fraction in ss.000
    for (std::size_t i = 0; i < text.size();) {
        const char c = text[i];
        if (c == ';') break; // only the first (positive) section decides
        if (c == '"') {
            const auto end = text.find('"', i + 1);
            i = end == std::string_view::npos ? text.size() : end + 1;
            continue;
        }
        if (c == '\\' || c == '_' || c == '*') {
            i += 2;
            continue;
        }
        if (c == '[') {
            const auto end = std::min(text.find(']', i + 1), text.size());
            const auto inner = text.substr(i + 1, end - i - 1);
            if (!inner.empty() && inner.find_first_not_of(inner[0]) == std::string_view::npos
                && (inner[0] == 'h' || inner[0] == 'm' || inner[0] == 's')) {
                time = true; // elapsed [h], [mm], [ss]
                last = inner[0];
            }
            i = std::min(end + 1, text.size());
            continue;
        }
        if (text.substr(i, 7) == "general") return DateClass::none;
        if (text.substr(i, 5) == "am/pm" || text.substr(i, 3) == "a/p") {
            time = true;
            i += text[i + 1] == 'm' ? 5 : 3;
            continue;
        }
        if (c == 'y' || c == 'd') date = true;
        else if (c == 'h' || c == 's') time = true;
        else if (c == 'm') month = true;
        else if (c == 'e') era = true;
        else if (c == '#' || c == '?' || (c == '0' && last != 's')) digits = true;
        if (c == 'y' || c == 'd' || c == 'h' || c == 's' || c == 'm') last = c;
        ++i;
    }
    if (digits) return DateClass::none; // a number with stray letters, such as 0.00 kg or 0.00E+00
    if ((month && !time) || era) date = true; // a lone m is a month; next to h or s it is minutes
    if (date && time) return DateClass::datetime;
    return date ? DateClass::date : time ? DateClass::time : DateClass::none;
}
void Pad(std::string& out, std::uint64_t value, std::size_t width) {
    const auto digits = std::to_string(value);
    if (digits.size() < width) out.append(width - digits.size(), '0');
    out += digits;
}
void AppendClock(std::string& out, std::uint64_t ms) {
    Pad(out, ms / 3'600'000, 2);
    out.push_back(':');
    Pad(out, ms / 60'000 % 60, 2);
    out.push_back(':');
    Pad(out, ms / 1000 % 60, 2);
    if (ms % 1000) {
        out.push_back('.');
        Pad(out, ms % 1000, 3);
    }
}
// Same rules as the XLSX reader: a time without a day is a clock time, a date with a clock part
// keeps it. Empty when the serial is no calendar date: negative, day 0 of the 1900 system, the
// fictitious 1900-02-29 (serial 60), past 9999.
std::string IsoDate(double serial, DateClass cls, bool date1904) {
    if (!(serial >= 0) || serial > 2958466.0) return {};
    const auto ms = static_cast<std::uint64_t>(std::llround(serial * 86400000.0));
    const auto day = static_cast<std::int64_t>(ms / 86400000);
    const auto inDay = ms % 86400000;
    std::string out;
    if (day == 0 && (cls == DateClass::time || (cls == DateClass::eastAsian && inDay))) {
        AppendClock(out, inDay);
        return out;
    }
    if (!date1904 && (day == 0 || day == 60)) return {};
    // Days since 1970-01-01, then the civil date (proleptic Gregorian, 400-year eras).
    const auto z = day + (date1904 ? -24107 : day < 60 ? -25568 : -25569) + 719468;
    const auto era = z / 146097;
    const auto dayOfEra = z - era * 146097;
    const auto yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
    const auto dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    const auto shifted = (5 * dayOfYear + 2) / 153;
    const auto month = shifted < 10 ? shifted + 3 : shifted - 9;
    const auto year = yearOfEra + era * 400 + (month <= 2 ? 1 : 0);
    if (year > 9999) return {};
    Pad(out, static_cast<std::uint64_t>(year), 4);
    out.push_back('-');
    Pad(out, static_cast<std::uint64_t>(month), 2);
    out.push_back('-');
    Pad(out, static_cast<std::uint64_t>(dayOfYear - (153 * shifted + 2) / 5 + 1), 2);
    if (inDay || cls == DateClass::datetime || cls == DateClass::time) {
        out.push_back('T');
        AppendClock(out, inDay);
    }
    return out;
}
std::string_view ErrorName(std::uint32_t code) {
    switch (code) {
        case 0x00: return "#NULL!";
        case 0x07: return "#DIV/0!";
        case 0x0f: return "#VALUE!";
        case 0x17: return "#REF!";
        case 0x1d: return "#NAME?";
        case 0x24: return "#NUM!";
        case 0x2a: return "#N/A";
        case 0x2b: return "#GETTING_DATA";
        default: return {};
    }
}
std::string RangeName(std::uint32_t firstRow, std::uint32_t lastRow, std::uint32_t firstColumn, std::uint32_t lastColumn) {
    std::string out;
    const auto cell = [&](std::uint32_t row, std::uint32_t column) {
        if (column >= 26) out.push_back(static_cast<char>('A' + column / 26 - 1));
        out.push_back(static_cast<char>('A' + column % 26));
        out += std::to_string(row + 1);
    };
    cell(firstRow, firstColumn);
    out.push_back(':');
    cell(lastRow, lastColumn);
    return out;
}

// ---- Dense table that grows with the cells ----
class Grid {
public:
    Grid(const Limits& limits, Details& details) : limits_(limits), details_(details) {
        cells_ = std::min(limits.maximumCells, limits.maximumModelBytes / sizeof(TableCell));
    }
    void put(std::uint32_t row, std::uint32_t column, TableCell&& cell) {
        checkText(cell.value.size() + cell.formatted.size());
        text_ += cell.value.size() + cell.formatted.size();
        const std::uint64_t height = std::max<std::uint64_t>(table_.rows.size(), std::uint64_t(row) + 1);
        const std::uint64_t width = std::max<std::uint64_t>(table_.columns, std::uint64_t(column) + 1);
        if (height * width > cells_ || height * width * sizeof(TableCell) + text_ > limits_.maximumModelBytes)
            Fail("cell_limit", "The worksheet holds more cells than this conversion admits.");
        table_.columns = width;
        if (table_.rows.size() < height) table_.rows.resize(static_cast<std::size_t>(height));
        auto& cells = table_.rows[row];
        if (cells.size() <= column) cells.resize(std::size_t(column) + 1);
        if (cells[column].kind != CellKind::empty) ++details_.replacedCells;
        cells[column] = std::move(cell);
    }
    void checkText(std::uint64_t more) const {
        if (more > std::min(limits_.maximumTextBytes, limits_.maximumModelBytes) - text_)
            Fail("text_limit", "The worksheet holds more text than this conversion admits.");
    }
    tabular::Table finish() {
        for (auto& row : table_.rows) row.resize(static_cast<std::size_t>(table_.columns));
        return std::move(table_);
    }

private:
    const Limits& limits_;
    Details& details_;
    tabular::Table table_;
    std::uint64_t cells_ = 0, text_ = 0;
};

constexpr std::string_view unsupportedOld2 = "Excel 2 worksheets (BIFF2) are not supported; save the file as Excel 97-2003 or XLSX.";
constexpr std::string_view unsupportedOld3 = "Excel 3 worksheets (BIFF3) are not supported; save the file as Excel 97-2003 or XLSX.";
constexpr std::string_view unsupportedOld4 = "Excel 4 workbooks (BIFF4) are not supported; save the file as Excel 97-2003 or XLSX.";
void RejectOldVersion(std::uint32_t first) {
    if (first == 0x0009) Fail("unsupported_version", unsupportedOld2);
    if (first == 0x0209) Fail("unsupported_version", unsupportedOld3);
    if (first == 0x0409) Fail("unsupported_version", unsupportedOld4);
}

using Selection = std::variant<const tabular::SheetSelector*, std::string_view>;

class Workbook {
public:
    Workbook(Bytes stream, const Limits& limits, DecodeResult& out) : stream_(stream), limits_(limits), out_(out) {}

    void read(const Selection& selection) {
        globals();
        const auto selected = select(selection);
        out_.report.selectedSheet = static_cast<std::uint32_t>(selected);
        if (out_.report.sheets[selected].kind != tabular::SheetKind::worksheet)
            Fail("sheet_unsupported", "The selected sheet is a chart, macro or module sheet, not a worksheet.");
        worksheet(positions_[selected]);
    }

private:
    [[nodiscard]] bool biff8() const { return out_.details.biffVersion == 8; }
    Text text(Chain& chain, unsigned lengthBytes) {
        return biff8() ? chain.unicode(lengthBytes) : chain.bytes(lengthBytes, codePage_);
    }

    // The code only decides whether a number is a date, so a damaged one is read as far as it goes and
    // characters outside ASCII, which never matter, become a placeholder.
    [[nodiscard]] std::string formatCode(const Record& record) const {
        const std::size_t start = biff8() ? 5 : 3;
        record.need(start);
        const std::size_t width = biff8() && (U8(record.data, 4) & 1) ? 2 : 1;
        const auto declared = biff8() ? U16(record.data, 2) : U8(record.data, 2);
        const auto length = std::min<std::size_t>(declared, (record.data.size() - start) / width);
        std::string code;
        for (std::size_t i = 0; i < length; ++i) {
            const auto unit = width == 2 ? U16(record.data, start + i * 2) : U8(record.data, start + i);
            code.push_back(unit < 0x80 ? static_cast<char>(unit) : '\x7f');
        }
        return code;
    }

    void globals() {
        if (stream_.size() < 4) Truncated();
        RejectOldVersion(U16(stream_, 0));
        Records records(stream_, 0);
        const auto first = records.next();
        if (first.id != id::bof) Fail("not_a_workbook", "The file does not start with a workbook record.");
        first.need(4);
        const auto version = U16(first.data, 0);
        if (version == 0x0600) out_.details.biffVersion = 8;
        else if (version == 0x0500) out_.details.biffVersion = 5;
        else Fail("unsupported_version", "The workbook declares a BIFF version other than 5 and 8.");
        if (U16(first.data, 2) != 0x0005) Fail("not_a_workbook", "The file holds a single sheet stream without workbook globals.");
        // Sheet names need the code page, which may follow them; formats need nothing but are kept apart.
        std::vector<Record> sheets, formats;
        std::vector<std::uint32_t> formatOfXf;
        for (;;) {
            const auto record = records.next();
            if (record.id == id::eof) break;
            switch (record.id) {
                case id::filePass:
                    Fail("encrypted", "The workbook is encrypted with a password.");
                case id::codePage:
                    record.need(2);
                    codePage_ = U16(record.data, 0);
                    break;
                case id::dateMode:
                    record.need(2);
                    out_.details.date1904 = U16(record.data, 0) == 1;
                    break;
                case id::boundSheet:
                    record.need(7);
                    if (sheets.size() >= limits_.maximumSheets) Fail("sheet_limit", "The workbook holds more sheets than this conversion admits.");
                    sheets.push_back(record);
                    break;
                case id::format:
                    record.need(3);
                    formats.push_back(record);
                    break;
                case id::xf:
                    record.need(4);
                    formatOfXf.push_back(U16(record.data, 2));
                    break;
                case id::sst:
                    if (biff8()) sharedStrings(record, records);
                    break;
                default:
                    break;
            }
        }
        for (const auto& record : sheets) {
            Chain chain(record.data.subspan(6));
            const auto state = U8(record.data, 4) & 3, type = U8(record.data, 5);
            tabular::SheetInfo info;
            info.name = text(chain, 1).value;
            info.state = state == 0 ? tabular::SheetState::visible : state == 1 ? tabular::SheetState::hidden : tabular::SheetState::very_hidden;
            info.kind = type == 0 ? tabular::SheetKind::worksheet : type == 2 ? tabular::SheetKind::chartsheet : tabular::SheetKind::other;
            out_.report.sheets.push_back(std::move(info));
            positions_.push_back(U32(record.data, 0));
        }
        std::unordered_map<std::uint32_t, DateClass> custom;
        for (const auto& record : formats) {
            // Format 0 is always General, also when a writer stores its localized name ("Standard" would read as a date).
            if (const auto format = U16(record.data, 0)) custom[format] = ClassifyFormat(formatCode(record));
        }
        for (const auto format : formatOfXf) {
            const auto found = custom.find(format);
            dates_.push_back(found != custom.end() ? found->second : BuiltinClass(format));
        }
    }
    void sharedStrings(const Record& record, Records& records) {
        record.need(8);
        const auto declared = U32(record.data, 4);
        Chain chain(record, records);
        chain.skip(8);
        // The declared count is only a hint: some writers get it wrong. The data decides.
        for (std::uint32_t i = 0; i < declared && !chain.atEnd(); ++i) {
            if (strings_.size() >= limits_.maximumSharedStrings)
                Fail("string_limit", "The workbook holds more shared strings than this conversion admits.");
            strings_.push_back(chain.unicode(2, true));
        }
    }
    [[nodiscard]] std::size_t select(const Selection& selection) const {
        const auto& sheets = out_.report.sheets;
        if (sheets.empty()) Fail("sheet_not_found", "The workbook holds no sheets.");
        const auto named = [&](std::string_view name) {
            return static_cast<std::size_t>(std::find_if(sheets.begin(), sheets.end(), [&](const auto& s) { return s.name == name; }) - sheets.begin());
        };
        std::size_t at = sheets.size();
        if (const auto* typed = std::get_if<const tabular::SheetSelector*>(&selection)) {
            const auto& selector = **typed;
            if (selector.by == tabular::SheetSelection::index) {
                at = selector.index;
            } else if (selector.by == tabular::SheetSelection::name) {
                at = named(selector.name);
            } else {
                const auto worksheet = [](const tabular::SheetInfo& s) { return s.kind == tabular::SheetKind::worksheet; };
                auto found = std::find_if(sheets.begin(), sheets.end(), [&](const auto& s) { return worksheet(s) && s.state == tabular::SheetState::visible; });
                if (found == sheets.end()) found = std::find_if(sheets.begin(), sheets.end(), worksheet);
                return found == sheets.end() ? 0 : static_cast<std::size_t>(found - sheets.begin());
            }
        } else {
            const auto name = std::get<std::string_view>(selection);
            at = named(name);
            std::uint32_t index = 0;
            const auto parsed = std::from_chars(name.data(), name.data() + name.size(), index);
            if (at == sheets.size() && parsed.ec == std::errc{} && parsed.ptr == name.data() + name.size()) at = index;
        }
        if (at >= sheets.size()) Fail("sheet_not_found", "The workbook has no sheet with that name or index.");
        return at;
    }

    void worksheet(std::uint32_t position) {
        if (position >= stream_.size()) Truncated();
        Records records(stream_, position);
        const auto first = records.next();
        if (first.id != id::bof) CorruptRecord();
        first.need(4);
        // The offset is untrusted: it may point at the workbook globals or a chart, which hold no cells
        // of this sheet and would read as an empty table.
        const auto type = U16(first.data, 2);
        if (type == 0x0020 || type == 0x0040 || type == 0x0006 || type == 0x0100)
            Fail("sheet_unsupported", "The selected sheet is a chart, macro or module sheet, not a worksheet.");
        if (type != 0x0010) CorruptRecord();
        Grid grid(limits_, out_.details);
        auto& details = out_.details;
        auto& report = out_.report;
        struct Position {
            std::uint32_t row, column;
        };
        // A formula whose text result is expected in the STRING record that follows.
        std::optional<Position> awaiting;
        const auto cellAt = [](const Record& record) { // row, column, format
            record.need(6);
            const Position at{U16(record.data, 0), U16(record.data, 2)};
            if (at.column > 255) CorruptCell();
            return at;
        };
        const auto putText = [&](Position at, Text&& text) {
            details.repairedCharacters += text.repaired;
            details.richTextCells += text.rich;
            details.phoneticCells += text.phonetic;
            if (text.value.empty()) return;
            TableCell cell;
            cell.kind = CellKind::text;
            cell.value = std::move(text.value);
            grid.put(at.row, at.column, std::move(cell));
        };
        const auto putNumber = [&](Position at, std::uint32_t xf, double value) {
            TableCell cell;
            if (!std::isfinite(value)) {
                ++details.nonFiniteNumbers;
                cell.kind = CellKind::error;
                cell.value = "#NUM!";
            } else {
                cell.kind = CellKind::number;
                cell.value = NumberText(value);
                const auto cls = xf < dates_.size() ? dates_[xf] : DateClass::none;
                if (cls != DateClass::none) {
                    auto iso = IsoDate(value, cls, details.date1904);
                    if (iso.empty()) {
                        ++details.datesKeptAsNumbers;
                    } else {
                        ++details.dates;
                        cell.kind = CellKind::date;
                        cell.formatted = std::exchange(cell.value, std::move(iso));
                    }
                }
            }
            grid.put(at.row, at.column, std::move(cell));
        };
        const auto putCode = [&](Position at, std::uint32_t code, bool error) {
            TableCell cell;
            if (error) {
                cell.kind = CellKind::error;
                cell.value = std::string(ErrorName(code));
                if (cell.value.empty()) {
                    ++details.unknownErrors;
                    cell.value = "#ERR!";
                }
            } else {
                cell.kind = CellKind::boolean;
                cell.value = code ? "TRUE" : "FALSE";
                cell.formatted = code ? "1" : "0";
            }
            grid.put(at.row, at.column, std::move(cell));
        };
        std::uint64_t depth = 0; // embedded chart substreams hold their own cell records
        for (;;) {
            const auto record = records.next();
            if (record.id == id::bof) {
                if (!depth++) ++details.embeddedCharts;
                continue;
            }
            if (record.id == id::eof) {
                if (!depth) break;
                --depth;
                continue;
            }
            if (depth) continue;
            const auto& data = record.data;
            if (awaiting && record.id != id::string && record.id != id::sharedFormula && record.id != id::array && record.id != id::table
                && record.id != id::continued) {
                ++report.formulasWithoutValue;
                awaiting.reset();
            }
            switch (record.id) {
                case id::filePass:
                    Fail("encrypted", "The worksheet is encrypted with a password.");
                case id::labelSst: {
                    const auto at = cellAt(record);
                    record.need(10);
                    const auto index = U32(data, 6);
                    if (index >= strings_.size()) CorruptStrings();
                    // Before the copy: many cells may share one long string.
                    grid.checkText(strings_[index].value.size());
                    putText(at, Text(strings_[index]));
                    break;
                }
                case id::label:
                case id::rString: {
                    const auto at = cellAt(record);
                    Chain chain(record, records);
                    chain.skip(6);
                    auto value = text(chain, 2);
                    if (record.id == id::rString) value.rich = true;
                    putText(at, std::move(value));
                    break;
                }
                case id::number: {
                    const auto at = cellAt(record);
                    record.need(14);
                    putNumber(at, U16(data, 4), F64(data, 6));
                    break;
                }
                case id::rk: {
                    const auto at = cellAt(record);
                    record.need(10);
                    putNumber(at, U16(data, 4), RkValue(U32(data, 6)));
                    break;
                }
                case id::mulRk: {
                    record.need(12);
                    if (data.size() % 6) CorruptRecord();
                    const auto row = U16(data, 0), column = U16(data, 2);
                    const auto count = static_cast<std::uint32_t>(data.size() / 6 - 1);
                    if (column + count > 256 || U16(data, data.size() - 2) != column + count - 1) CorruptCell();
                    for (std::uint32_t i = 0; i < count; ++i)
                        putNumber({row, column + i}, U16(data, 4 + i * 6), RkValue(U32(data, 6 + i * 6)));
                    break;
                }
                case id::boolErr: {
                    const auto at = cellAt(record);
                    record.need(8);
                    putCode(at, U8(data, 6), U8(data, 7) != 0);
                    break;
                }
                case id::formula:
                case id::formula3:
                case id::formula4: {
                    const auto at = cellAt(record);
                    record.need(14);
                    ++report.formulas;
                    if (U16(data, 12) != 0xffff) {
                        putNumber(at, U16(data, 4), F64(data, 6));
                        break;
                    }
                    const auto type = U8(data, 6);
                    if (type == 0) awaiting = at;
                    else if (type == 1 || type == 2) putCode(at, U8(data, 8), type == 2);
                    else if (type != 3) CorruptCell(); // 3 is an empty string
                    break;
                }
                case id::string:
                    if (awaiting) {
                        Chain chain(record, records);
                        putText(*awaiting, text(chain, 2));
                        awaiting.reset();
                    }
                    break;
                case id::mergedCells: {
                    record.need(2);
                    const auto count = U16(data, 0);
                    record.need(2 + std::size_t(count) * 8);
                    if (report.mergedRanges.size() + count > limits_.maximumMergedRanges)
                        Fail("merge_limit", "The worksheet holds more merged ranges than this conversion admits.");
                    for (std::size_t i = 0; i < count; ++i) {
                        const auto p = 2 + i * 8;
                        const auto r1 = U16(data, p), r2 = U16(data, p + 2), c1 = U16(data, p + 4), c2 = U16(data, p + 6);
                        if (r1 > r2 || c1 > c2 || c2 > 255) CorruptRecord();
                        report.mergedRanges.push_back(RangeName(r1, r2, c1, c2));
                    }
                    break;
                }
                case id::note:
                    // BIFF5 splits long notes; the further pieces carry row 0xffff.
                    if (biff8() || (data.size() >= 2 && U16(data, 0) != 0xffff)) ++details.comments;
                    break;
                case id::hyperlink:
                    ++details.hyperlinks;
                    break;
                case id::object:
                    ++details.objects;
                    break;
                default:
                    break;
            }
        }
        if (awaiting) ++report.formulasWithoutValue;
        out_.table = grid.finish();
        report.rows = out_.table.rows.size();
        report.columns = out_.table.columns;
    }

    Bytes stream_;
    const Limits& limits_;
    DecodeResult& out_;
    std::uint32_t codePage_ = 1252;
    std::vector<std::uint32_t> positions_;
    std::vector<DateClass> dates_; // by XF index
    std::vector<Text> strings_;
};

bool RawStream(Bytes b) {
    return b.size() >= 8 && U16(b, 0) == id::bof && U16(b, 2) >= 4 && U16(b, 2) <= 16 && (U16(b, 4) == 0x0500 || U16(b, 4) == 0x0600);
}
constexpr std::array<std::string_view, 2> streamNames{"Workbook", "Book"}; // a dual-format file holds both; BIFF8 wins

DecodeResult Run(Bytes source, const Selection& selection, const Limits& limits) noexcept {
    DecodeResult result;
    const auto failed = [](Failure failure) {
        DecodeResult empty;
        empty.failure = failure;
        return empty;
    };
    try {
        if (source.size() > limits.maximumSourceBytes) return failed({"source_limit", "The workbook is larger than this conversion admits."});
        if (RawStream(source)) {
            result.details.rawStream = true;
            Workbook(source, limits, result).read(selection);
            return result;
        }
        if (!cfb::HasSignature(source)) {
            if (source.size() >= 4) {
                RejectOldVersion(U16(source, 0));
                if (U32(source, 0) == 0x04034b50) Fail("wrong_magic", "The file is a ZIP package (probably XLSX or ODS), not a binary Excel workbook.");
                if (U8(source, 0) == '<' || (U32(source, 0) & 0xffffff) == 0xbfbbef)
                    Fail("wrong_magic", "The file is text (HTML, XML or delimited), not a binary Excel workbook.");
            }
            Fail("wrong_magic", "The file is not a binary Excel workbook.");
        }
        cfb::Limits container;
        container.maximumSourceBytes = limits.maximumSourceBytes;
        container.maximumStreamBytes = source.size();
        const auto opened = cfb::Open(source, container);
        if (!opened) return failed({cfb::ErrorCode(opened.error), cfb::ErrorMessage(opened.error)});
        auto entry = cfb::noEntry;
        for (const auto name : streamNames)
            if (entry == cfb::noEntry) entry = opened.file.find(name);
        if (entry == cfb::noEntry) {
            if (opened.file.contains("EncryptedPackage")) Fail("encrypted", "The file is a password-protected Office package.");
            Fail("not_a_workbook", "The compound file holds no Excel workbook.");
        }
        const auto stream = opened.file.read(entry);
        if (!stream) return failed({cfb::ErrorCode(stream.error), cfb::ErrorMessage(stream.error)});
        result.details.macros = opened.file.contains("_VBA_PROJECT_CUR") || opened.file.contains("_VBA_PROJECT");
        Workbook(stream.bytes, limits, result).read(selection);
        return result;
    } catch (const Stop& stop) {
        return failed(stop.failure);
    } catch (const std::bad_alloc&) {
        return failed({"allocation_failed", "The conversion ran out of memory."});
    } catch (...) {
        return failed({"internal_failure", "The conversion failed unexpectedly."});
    }
}
} // namespace

DecodeResult Decode(Bytes source, const tabular::SheetSelector& selector, const Limits& limits) noexcept {
    return Run(source, Selection(&selector), limits);
}
DecodeResult Decode(Bytes source, std::string_view text, const Limits& limits) noexcept {
    return Run(source, Selection(text), limits);
}
bool Sniff(Bytes source) noexcept {
    if (RawStream(source)) return true;
    if (!cfb::HasSignature(source)) return false;
    const auto opened = cfb::Open(source);
    if (!opened) return false;
    return std::any_of(streamNames.begin(), streamNames.end(), [&](std::string_view name) { return opened.file.contains(name); });
}
} // namespace arken::fmt::xls
