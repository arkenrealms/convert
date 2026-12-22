#include "arken_fmt_dbf_v1/dbf.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include "code_pages.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <new>

namespace arken::fmt::dbf {
namespace {
using Bytes = std::span<const std::byte>;
using arken::document::v1::tabular::CellKind;
using arken::document::v1::tabular::TableCell;

std::uint32_t U8(Bytes b, std::size_t p) { return std::to_integer<std::uint32_t>(b[p]); }
std::uint32_t Le16(Bytes b, std::size_t p) { return U8(b, p) | (U8(b, p + 1) << 8); }
std::uint32_t Le32(Bytes b, std::size_t p) { return Le16(b, p) | (Le16(b, p + 2) << 16); }
std::uint64_t Le64(Bytes b, std::size_t p) { return std::uint64_t(Le32(b, p)) | (std::uint64_t(Le32(b, p + 4)) << 32); }
std::uint64_t Be(Bytes b, std::size_t p, std::size_t count) {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < count; ++i) value = (value << 8) | U8(b, p + i);
    return value;
}
bool Blank(std::byte b) { return b == std::byte{' '} || b == std::byte{0}; }
bool AllBlank(Bytes b) { return std::all_of(b.begin(), b.end(), Blank); }
Bytes TrimRight(Bytes b) {
    while (!b.empty() && Blank(b.back())) b = b.first(b.size() - 1);
    return b;
}
// Numbers, dates and flags: the text without surrounding blanks, NULs and tabs.
std::string Trimmed(Bytes b) {
    const auto skip = [](std::byte x) { return Blank(x) || x == std::byte{'\t'}; };
    while (!b.empty() && skip(b.back())) b = b.first(b.size() - 1);
    while (!b.empty() && skip(b.front())) b = b.subspan(1);
    std::string text(b.size(), '\0');
    std::transform(b.begin(), b.end(), text.begin(), [](std::byte x) { return std::to_integer<char>(x); });
    return text;
}

enum class Layout : std::uint8_t { classic, dbase2, level7 };
struct Field {
    std::string_view rawName; // points into the source
    char type = 0;
    std::uint32_t length = 0;
    std::uint32_t offset = 0; // from the start of the record, past the deletion flag
    std::uint8_t flags = 0;   // Visual FoxPro only
    int lengthBit = -1, nullBit = -1; // positions in _NullFlags
};
struct Header {
    Layout layout = Layout::classic;
    std::uint8_t version = 0;
    bool visualFoxPro = false;
    std::uint64_t records = 0, headerBytes = 0, recordBytes = 0, padding = 0;
    std::uint8_t driver = 0;
    std::string_view driverName;
    std::uint32_t year = 0, month = 0, day = 0;
    bool terminator = true, incomplete = false;
    std::vector<Field> fields;
    int nullFlags = -1; // index of the _NullFlags field
};
std::string_view Name(Bytes source, std::size_t at, std::size_t size) {
    // char access to object bytes is always allowed.
    const std::string_view raw(reinterpret_cast<const char*>(source.data()) + at, size);
    return raw.substr(0, raw.find('\0'));
}
// Memo references: "M" everywhere, "G" (OLE), "P" (picture), "W" (blob); "B" unless it is an 8-byte double.
bool IsMemo(const Field& f) {
    return f.type == 'M' || f.type == 'G' || f.type == 'P' || f.type == 'W' || (f.type == 'B' && f.length != 8);
}
bool SupportedField(const Field& f, const Header& h) {
    switch (f.type) {
        case 'C': case 'N': case 'F': case 'L': case 'V': return f.length > 0;
        case 'M': case 'G': case 'P': case 'W': return f.length == 4 || f.length == 10;
        case 'B': return f.length == 4 || f.length == 8 || f.length == 10;
        case 'D': return f.length >= 8; // some writers pad the date with blanks
        case 'I': return f.length == 4;
        case '+': return h.layout == Layout::level7 && f.length == 4;
        case 'O': case 'Y': return f.length == 8;
        case 'T': return f.length == 8 || f.length == 14;
        case 'Q': case '0': case '7': return h.visualFoxPro && f.length > 0;
        default: return false;
    }
}
Error ReadHeader(Bytes source, Header& h) {
    if (source.empty()) return Error::truncated;
    h.version = static_cast<std::uint8_t>(U8(source, 0));
    switch (h.version) {
        case 0x02: h.layout = Layout::dbase2; break;
        case 0x04: case 0x8c: h.layout = Layout::level7; break;
        case 0x30: case 0x31: case 0x32: h.visualFoxPro = true; break;
        case 0x03: case 0x05: case 0x43: case 0x63: case 0x7b: case 0x83: case 0x87: case 0x8b: case 0x8e:
        case 0xcb: case 0xe5: case 0xeb: case 0xf5: case 0xfb: break;
        default: return Error::unsupported_version;
    }
    std::size_t at = 0, descriptor = 0, nameBytes = 11;
    if (h.layout == Layout::dbase2) {
        // Fixed 521-byte header: count, date (month, day, year), record length, up to 32 descriptors.
        if (source.size() < 521) return Error::truncated;
        h.records = Le16(source, 1);
        h.month = U8(source, 3); h.day = U8(source, 4); h.year = U8(source, 5);
        h.recordBytes = Le16(source, 6); h.headerBytes = 521;
        at = 8; descriptor = 16;
    } else {
        const std::size_t fixed = h.layout == Layout::level7 ? 68 : 32;
        if (source.size() < 32) return Error::truncated;
        h.year = U8(source, 1); h.month = U8(source, 2); h.day = U8(source, 3);
        h.records = Le32(source, 4); h.headerBytes = Le16(source, 8); h.recordBytes = Le16(source, 10);
        h.incomplete = U8(source, 14) == 1;
        if (!h.visualFoxPro && U8(source, 15) == 1) return Error::encrypted;
        h.driver = static_cast<std::uint8_t>(U8(source, 29));
        if (h.headerBytes <= fixed) return Error::invalid_header;
        if (h.headerBytes > source.size()) return Error::truncated;
        if (h.layout == Layout::level7) {
            h.driverName = Name(source, 32, 32);
            descriptor = 48; nameBytes = 32;
        } else descriptor = 32;
        at = fixed;
    }
    // The header length bounds this loop to 2047 descriptors.
    std::uint64_t plain = 1, extended = 1;
    std::vector<std::uint32_t> high;
    h.terminator = false;
    for (;;) {
        if (at < h.headerBytes && U8(source, at) == 0x0d) { h.terminator = true; break; }
        // Old shapelib ends the list with a line feed and some writers with NUL.
        if (at + descriptor > h.headerBytes || U8(source, at) == 0) break;
        Field f;
        f.rawName = Name(source, at, nameBytes);
        f.type = static_cast<char>(U8(source, at + nameBytes));
        std::uint32_t upper = 0;
        if (h.layout == Layout::classic) {
            f.length = U8(source, at + 16); upper = U8(source, at + 17);
            if (h.visualFoxPro) f.flags = static_cast<std::uint8_t>(U8(source, at + 18));
        } else {
            f.length = U8(source, at + nameBytes + 1);
            if (h.layout == Layout::level7) upper = U8(source, at + nameBytes + 2);
        }
        if (f.type != 'C') upper = 0;
        plain += f.length; extended += f.length + upper * 256ull;
        high.push_back(upper);
        h.fields.push_back(f);
        at += descriptor;
    }
    // Without the terminator the descriptors must fill the header, but for one stray byte, or
    // end at a NUL (which then has to agree with the record length below).
    if (!h.terminator && h.headerBytes - at > 1 && U8(source, at) != 0) return Error::invalid_header;
    if (h.fields.empty()) return h.headerBytes - at > 1 && !h.terminator ? Error::invalid_header : Error::no_fields;
    // Clipper and FoxPro keep the high byte of long character fields in the decimal count, other
    // writers leave noise there: the record length tells which.
    if (extended == h.recordBytes && extended != plain) {
        for (std::size_t i = 0; i < high.size(); ++i) h.fields[i].length += high[i] * 256;
        plain = extended;
    }
    if (plain > h.recordBytes) return Error::invalid_header;
    h.padding = h.recordBytes - plain;
    // Long fields whose high length bytes match neither reading: the columns cannot be placed.
    if (h.padding >= 256 && extended != plain) return Error::invalid_header;
    if (!h.terminator && h.padding) return Error::invalid_header;
    std::uint32_t offset = 1;
    int bit = 0;
    for (std::size_t i = 0; i < h.fields.size(); ++i) {
        auto& f = h.fields[i];
        if (!SupportedField(f, h)) return Error::unsupported_field_type;
        f.offset = offset; offset += f.length;
        if (!h.visualFoxPro) continue;
        if (f.type == '0') {
            if (h.nullFlags >= 0) return Error::invalid_header;
            h.nullFlags = static_cast<int>(i);
            continue;
        }
        if (f.type == 'V' || f.type == 'Q') f.lengthBit = bit++;
        if (f.flags & 0x02) f.nullBit = bit++;
    }
    return Error::none;
}

std::string TwoDigits(std::uint32_t v) { return {static_cast<char>('0' + v / 10 % 10), static_cast<char>('0' + v % 10)}; }
std::string IsoDate(std::uint32_t y, std::uint32_t m, std::uint32_t d) {
    return TwoDigits(y / 100) + TwoDigits(y % 100) + '-' + TwoDigits(m) + '-' + TwoDigits(d);
}
bool ParseDigits(std::string_view text, std::uint32_t& out) {
    out = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        out = out * 10 + static_cast<std::uint32_t>(c - '0');
    }
    return !text.empty();
}
// [+-]digits[(.|,)digits][(e|d)[+-]digits] -> JSON number grammar without changing any digit.
bool NormalizeNumber(std::string_view text, std::string& out) {
    std::size_t at = 0;
    const auto digits = [&] {
        const std::size_t from = at;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9') ++at;
        return text.substr(from, at - from);
    };
    out.clear();
    if (at < text.size() && (text[at] == '+' || text[at] == '-')) {
        if (text[at] == '-') out.push_back('-');
        ++at;
    }
    auto whole = digits();
    std::string_view fraction;
    if (at < text.size() && (text[at] == '.' || text[at] == ',')) { ++at; fraction = digits(); }
    if (whole.empty() && fraction.empty()) return false;
    while (whole.size() > 1 && whole.front() == '0') whole.remove_prefix(1);
    if (whole.empty()) whole = "0";
    out += whole;
    if (!fraction.empty()) { out.push_back('.'); out += fraction; }
    if (at < text.size() && (text[at] == 'e' || text[at] == 'E' || text[at] == 'd' || text[at] == 'D')) {
        ++at;
        out.push_back('e');
        if (at < text.size() && (text[at] == '+' || text[at] == '-')) out.push_back(text[at++]);
        const auto exponent = digits();
        if (exponent.empty()) return false;
        out += exponent;
    }
    return at == text.size();
}

class Reader {
public:
    Reader(Bytes source, const Header& header, const DecodeOptions& options, const Limits& limits, DecodeResult& result)
        : source_(source), h_(header), options_(options), limits_(limits), result_(result) {}

    Error run() {
        auto& report = result_.report;
        // Which records are read, before anything is allocated.
        for (std::uint64_t i = 0; i < h_.records; ++i) {
            const auto flag = U8(source_, recordAt(i));
            if (flag == '*') ++report.deletedRecords;
            else if (flag == 0) ++report.nulRecordFlags;
            else if (flag != ' ') return Error::invalid_record;
        }
        report.records = h_.records - (options_.includeDeleted ? 0 : report.deletedRecords);
        for (std::size_t i = 0; i < h_.fields.size(); ++i) {
            if (h_.fields[i].type == '0') { ++report.systemFields; continue; }
            if (IsMemo(h_.fields[i])) ++report.memoFields;
            shown_.push_back(i);
        }
        if (shown_.empty()) return Error::no_fields;
        report.columns = shown_.size();
        const std::uint64_t rows = report.records + (options_.header ? 1 : 0); // both factors are below 2^33
        if (rows * shown_.size() > limits_.maximumCells) return Error::item_limit;
        model_ = rows * (sizeof(std::vector<TableCell>) + shown_.size() * sizeof(TableCell));
        if (model_ > limits_.maximumModelBytes) return Error::model_limit;
        if (const auto error = chooseEncoding(); error != Error::none) return error;

        auto& table = result_.table;
        table.columns = shown_.size();
        table.rows.reserve(static_cast<std::size_t>(rows));
        if (options_.header) {
            auto& row = table.rows.emplace_back(shown_.size());
            for (std::size_t c = 0; c < shown_.size(); ++c) {
                const auto name = nameBytes(h_.fields[shown_[c]]);
                if (!text(name, row[c])) return Error::model_limit;
            }
        }
        for (std::uint64_t i = 0; i < h_.records; ++i) {
            if (!included(i)) continue;
            const auto record = source_.subspan(static_cast<std::size_t>(recordAt(i)), static_cast<std::size_t>(h_.recordBytes));
            auto& row = table.rows.emplace_back(shown_.size());
            for (std::size_t c = 0; c < shown_.size(); ++c)
                if (!cell(h_.fields[shown_[c]], record, row[c])) return Error::model_limit;
        }
        return Error::none;
    }

private:
    [[nodiscard]] std::uint64_t recordAt(std::uint64_t i) const { return h_.headerBytes + i * h_.recordBytes; }
    [[nodiscard]] bool included(std::uint64_t i) const { return options_.includeDeleted || U8(source_, recordAt(i)) != '*'; }
    [[nodiscard]] static Bytes nameBytes(const Field& f) { return TrimRight(std::as_bytes(std::span(f.rawName))); }
    // _NullFlags bit of this record.
    [[nodiscard]] bool bit(Bytes record, int index) const {
        if (index < 0 || h_.nullFlags < 0) return false;
        const auto& flags = h_.fields[static_cast<std::size_t>(h_.nullFlags)];
        const auto byte = static_cast<std::uint32_t>(index) / 8;
        return byte < flags.length && ((U8(record, flags.offset + byte) >> (index % 8)) & 1u) != 0;
    }
    // The bytes of a character field that carry text: up to a NUL, without trailing blanks. A
    // variable-length field with its length bit set keeps its size in its last byte.
    [[nodiscard]] Bytes characters(const Field& f, Bytes record, std::uint64_t& dropped) const {
        const auto all = record.subspan(f.offset, f.length);
        if (f.lengthBit >= 0 && h_.nullFlags >= 0) {
            if (!bit(record, f.lengthBit)) return all;
            const auto size = U8(all, all.size() - 1);
            if (size < all.size()) return all.first(size);
            return TrimRight(all.first(all.size() - 1));
        }
        const auto end = std::find(all.begin(), all.end(), std::byte{0});
        const auto kept = static_cast<std::size_t>(end - all.begin());
        for (const auto b : all.subspan(kept)) dropped += Blank(b) ? 0 : 1;
        return TrimRight(all.first(kept));
    }
    Error chooseEncoding() {
        auto& report = result_.report;
        bool ascii = true, utf8 = true, sequences = false;
        const auto scan = [&](Bytes text, bool full) {
            for (std::size_t at = 0; at < text.size();) {
                if (U8(text, at) < 0x80) { ++at; continue; }
                ascii = false;
                if (!utf8) return;
                const auto step = detail::ReadUtf8(text, at);
                // Writers cut long text at the field width, sometimes inside a character.
                if (step.length == 0 && step.cut && full) return;
                if (step.length == 0) { utf8 = false; return; }
                sequences = true;
                at += step.length;
            }
        };
        // Names are cut like values, at 10 bytes (31 in dBASE 7), sometimes inside a character.
        const std::size_t longestName = h_.layout == Layout::level7 ? 31 : 10;
        for (const auto i : shown_) {
            const auto name = nameBytes(h_.fields[i]);
            scan(name, name.size() >= longestName);
        }
        for (std::uint64_t r = 0; r < h_.records && (utf8 || ascii); ++r) {
            if (!included(r)) continue;
            const auto record = source_.subspan(static_cast<std::size_t>(recordAt(r)), static_cast<std::size_t>(h_.recordBytes));
            for (const auto i : shown_) {
                const auto& f = h_.fields[i];
                if (f.type != 'C' && f.type != 'V') continue;
                std::uint64_t ignored = 0;
                const auto text = characters(f, record, ignored);
                scan(text, text.size() == f.length);
            }
        }
        std::string_view name;
        if (options_.encoding != "auto") {
            name = options_.encoding; report.encodingSource = "option";
        } else {
            name = detail::DriverCodePage(h_.driver); report.encodingSource = "declared";
            if (name.empty()) name = driverNamePage();
            if (name.empty()) {
                report.encodingSource = "detected";
                name = ascii ? "us-ascii" : utf8 && sequences ? "utf-8" : "cp1252";
            }
        }
        report.encoding = std::string(name);
        utf8_ = name == "utf-8" || name == "us-ascii";
        page_ = utf8_ ? nullptr : detail::FindCodePage(name);
        // Declared pages without a table still read when no byte needs one.
        if (!utf8_ && !page_ && !ascii) return Error::unsupported_encoding;
        return Error::none;
    }
    // dBASE 7 names its driver: "DB437US0", "DB850DE0", "DBWINUS0", "DBWINWE0", ...
    [[nodiscard]] std::string_view driverNamePage() const {
        const auto name = h_.driverName;
        if (!name.starts_with("DB")) return {};
        const auto page = name.substr(2, 3);
        if (page == "WIN") return name.size() >= 7 && (name.substr(5, 2) == "US" || name.substr(5, 2) == "WE" || name.substr(5, 2) == "ES")
            ? std::string_view("cp1252") : std::string_view();
        for (const auto& known : detail::CodePages())
            if (known.name.size() == 5 && known.name.starts_with("cp") && known.name.substr(2) == page) return known.name;
        return {};
    }
    [[nodiscard]] bool charge(const TableCell& cell) {
        model_ += cell.value.size() + cell.formatted.size();
        return model_ <= limits_.maximumModelBytes;
    }
    [[nodiscard]] std::string decode(Bytes text) {
        std::string out;
        out.reserve(text.size());
        for (std::size_t at = 0; at < text.size();) {
            const auto byte = U8(text, at);
            if (byte < 0x80) { out.push_back(static_cast<char>(byte)); ++at; continue; }
            std::uint32_t scalar = 0xfffd;
            std::size_t used = 1;
            if (page_) {
                if (const auto mapped = page_->upper[byte - 0x80]) scalar = mapped;
                else ++result_.report.replacedCharacters;
            } else {
                const auto step = detail::ReadUtf8(text, at);
                if (step.length) { scalar = step.scalar; used = step.length; }
                else {
                    ++result_.report.replacedCharacters;
                    if (step.cut) used = text.size() - at;
                }
            }
            detail::AppendUtf8(out, scalar);
            at += used;
        }
        return out;
    }
    [[nodiscard]] bool text(Bytes bytes, TableCell& out) {
        if (bytes.empty()) return true;
        out.kind = CellKind::text;
        out.value = decode(bytes);
        return charge(out);
    }
    // A value its field type cannot hold stays visible as text.
    [[nodiscard]] bool invalid(Bytes bytes, TableCell& out) {
        ++result_.report.invalidValues;
        const auto raw = Trimmed(bytes);
        const auto cut = std::string_view(raw).substr(0, raw.find('\0'));
        for (const char c : std::string_view(raw).substr(cut.size())) result_.report.bytesAfterNul += c == '\0' || c == ' ' ? 0 : 1;
        return text(std::as_bytes(std::span(cut)), out);
    }
    [[nodiscard]] bool invalidBinary(Bytes bytes, TableCell& out) {
        ++result_.report.invalidValues;
        return hex(bytes, out);
    }
    [[nodiscard]] bool hex(Bytes bytes, TableCell& out) {
        if (bytes.empty()) return true;
        ++result_.report.hexValues;
        out.kind = CellKind::text;
        out.value.reserve(bytes.size() * 2);
        for (const auto b : bytes)
            for (const int shift : {4, 0}) out.value.push_back("0123456789abcdef"[(std::to_integer<unsigned>(b) >> shift) & 15u]);
        return charge(out);
    }
    [[nodiscard]] bool number(Bytes bytes, TableCell& out) {
        auto raw = Trimmed(bytes);
        if (raw.empty()) return true;
        if (raw.find_first_not_of('*') == std::string::npos) { ++result_.report.overflowValues; return true; }
        std::string value;
        if (!NormalizeNumber(raw, value)) return invalid(bytes, out);
        out.kind = CellKind::number;
        if (value != raw) out.formatted = std::move(raw);
        out.value = std::move(value);
        return charge(out);
    }
    [[nodiscard]] bool real(std::uint64_t bits, TableCell& out) {
        const double value = std::bit_cast<double>(bits);
        char buffer[40];
        const auto end = arken::number_text::ToChars(buffer, buffer + sizeof buffer, value).ptr;
        if (!std::isfinite(value)) ++result_.report.invalidValues;
        out.kind = std::isfinite(value) ? CellKind::number : CellKind::text;
        out.value.assign(buffer, end);
        return charge(out);
    }
    [[nodiscard]] bool integer(std::int64_t value, TableCell& out) {
        out.kind = CellKind::number;
        out.value = std::to_string(value);
        return charge(out);
    }
    [[nodiscard]] bool dateTime(Bytes bytes, TableCell& out) {
        // Julian day number and milliseconds since midnight. Blank and day 0 are empty values.
        if (AllBlank(bytes)) return true;
        const std::uint32_t julian = Le32(bytes, 0), milliseconds = Le32(bytes, 4);
        if (julian == 0) return true;
        // 1721426 is 0001-01-01 and 5373484 is 9999-12-31 in the proleptic Gregorian calendar.
        if (julian < 1721426 || julian > 5373484 || milliseconds > 86'400'000) {
            return invalidBinary(bytes, out);
        }
        const std::uint32_t day = julian + milliseconds / 86'400'000 - 1721120; // days since 0000-03-01
        const std::uint32_t era = day / 146097, doe = day % 146097;
        const std::uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        const std::uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
        const std::uint32_t month = mp < 10 ? mp + 3 : mp - 9;
        const std::uint32_t year = yoe + era * 400 + (month <= 2 ? 1 : 0);
        const std::uint32_t time = milliseconds % 86'400'000;
        if (year > 9999) return invalidBinary(bytes, out);
        out.kind = CellKind::date;
        out.value = IsoDate(year, month, doy - (153 * mp + 2) / 5 + 1) + 'T' + TwoDigits(time / 3'600'000) + ':'
            + TwoDigits(time / 60'000 % 60) + ':' + TwoDigits(time / 1000 % 60);
        if (const auto rest = time % 1000) {
            out.value.push_back('.');
            out.value.push_back(static_cast<char>('0' + rest / 100));
            out.value += TwoDigits(rest % 100);
        }
        return charge(out);
    }
    [[nodiscard]] bool dateText(Bytes bytes, TableCell& out) {
        // YYYYMMDD, or YYYYMMDDhhmmss in the 14-byte form of T.
        auto raw = Trimmed(bytes);
        if (raw.find_first_not_of('0') == std::string::npos) return true;
        std::uint32_t part[6] = {};
        bool good = raw.size() == 8 || (raw.size() == 14 && bytes.size() == 14);
        const std::string_view view = raw;
        good = good && ParseDigits(view.substr(0, 4), part[0]) && ParseDigits(view.substr(4, 2), part[1])
            && ParseDigits(view.substr(6, 2), part[2]) && detail::ValidDate(part[0], part[1], part[2]);
        if (good && raw.size() == 14)
            good = ParseDigits(view.substr(8, 2), part[3]) && ParseDigits(view.substr(10, 2), part[4])
                && ParseDigits(view.substr(12, 2), part[5]) && part[3] < 24 && part[4] < 60 && part[5] < 60;
        if (!good) return invalid(bytes, out);
        out.kind = CellKind::date;
        out.value = IsoDate(part[0], part[1], part[2]);
        if (raw.size() == 14) out.value += 'T' + TwoDigits(part[3]) + ':' + TwoDigits(part[4]) + ':' + TwoDigits(part[5]);
        out.formatted = std::move(raw);
        return charge(out);
    }
    [[nodiscard]] bool cell(const Field& f, Bytes record, TableCell& out) {
        const auto bytes = record.subspan(f.offset, f.length);
        auto& report = result_.report;
        if (bit(record, f.nullBit)) { ++report.nullValues; return true; }
        if (IsMemo(f)) {
            const auto none = [](std::byte b) { return Blank(b) || b == std::byte{'0'}; };
            const bool blank = f.length == 4 ? Le32(bytes, 0) == 0 || AllBlank(bytes) : std::all_of(bytes.begin(), bytes.end(), none);
            if (!blank) ++report.memoValuesBlank;
            return true;
        }
        const bool level7 = h_.layout == Layout::level7;
        switch (f.type) {
            case 'C': case 'V': return text(characters(f, record, report.bytesAfterNul), out);
            case 'Q': return hex(characters(f, record, report.bytesAfterNul), out);
            case '7': return hex(bytes, out);
            case 'N': case 'F': return number(bytes, out);
            case 'L': {
                const auto raw = Trimmed(bytes);
                if (raw.empty() || raw == "?") return true;
                const bool yes = raw == "T" || raw == "t" || raw == "Y" || raw == "y";
                if (!yes && raw != "F" && raw != "f" && raw != "N" && raw != "n") return invalid(bytes, out);
                out.kind = CellKind::boolean;
                out.value = yes ? "TRUE" : "FALSE";
                out.formatted = raw;
                return charge(out);
            }
            case 'D': return dateText(bytes, out);
            case 'T': return f.length == 14 ? dateText(bytes, out) : dateTime(bytes, out);
            case 'I': case '+': {
                if (!level7) return integer(static_cast<std::int32_t>(Le32(bytes, 0)), out);
                // dBASE 7: big-endian with the sign bit inverted; all zero bytes are an empty value.
                const auto raw = static_cast<std::uint32_t>(Be(bytes, 0, 4));
                return raw == 0 || integer(static_cast<std::int32_t>(raw ^ 0x80000000u), out);
            }
            case 'O': {
                // dBASE 7: big-endian, sign bit inverted, and every bit inverted for negative numbers.
                // The one known writer that puts O in an older layout inverts only the sign bit.
                const auto raw = Be(bytes, 0, 8);
                if (raw == 0) return true;
                return real(raw >> 63 || !level7 ? raw ^ (std::uint64_t(1) << 63) : ~raw, out);
            }
            case 'B': return real(Le64(bytes, 0), out);
            case 'Y': {
                const auto raw = static_cast<std::int64_t>(Le64(bytes, 0));
                const auto magnitude = raw < 0 ? 0 - static_cast<std::uint64_t>(raw) : static_cast<std::uint64_t>(raw);
                const auto fraction = static_cast<std::uint32_t>(magnitude % 10000);
                out.kind = CellKind::number;
                out.value = (raw < 0 ? "-" : "") + std::to_string(magnitude / 10000) + '.' + TwoDigits(fraction / 100) + TwoDigits(fraction % 100);
                return charge(out);
            }
            default: return invalid(bytes, out);
        }
    }

    Bytes source_;
    const Header& h_;
    const DecodeOptions& options_;
    const Limits& limits_;
    DecodeResult& result_;
    std::vector<std::size_t> shown_;
    std::uint64_t model_ = 0;
    const detail::CodePage* page_ = nullptr;
    bool utf8_ = true;
};
DecodeResult Fail(Error error) {
    DecodeResult result;
    result.error = error;
    return result;
}
}

DecodeResult Decode(Bytes source, const DecodeOptions& options, const Limits& limits) noexcept {
    try {
        if (options.encoding != "auto" && options.encoding != "utf-8" && !detail::FindCodePage(options.encoding)) return Fail(Error::invalid_options);
        if (source.size() > limits.maximumSourceBytes) return Fail(Error::source_limit);
        Header header;
        if (const auto error = ReadHeader(source, header); error != Error::none) return Fail(error);
        // At most 2^32 records of 2^16 bytes: no overflow.
        const std::uint64_t end = header.headerBytes + header.records * header.recordBytes;
        if (end > source.size()) return Fail(Error::truncated);
        DecodeResult result;
        auto& report = result.report;
        report.version = header.version;
        // Two-digit years: 80..99 are 19xx, 0..79 are 20xx, larger values count from 1900.
        const auto year = header.year < 80 ? header.year + 2000 : header.year + 1900;
        if (detail::ValidDate(year, header.month, header.day)) report.lastUpdate = IsoDate(year, header.month, header.day);
        report.recordPaddingBytes = header.padding;
        report.headerTerminator = header.terminator;
        report.incompleteTransaction = header.incomplete;
        report.trailingBytes = source.size() - end;
        if (report.trailingBytes && U8(source, static_cast<std::size_t>(end)) == 0x1a) { report.endMarker = true; --report.trailingBytes; }
        if (const auto error = Reader(source, header, options, limits, result).run(); error != Error::none) return Fail(error);
        return result;
    } catch (const std::bad_alloc&) {
        return Fail(Error::allocation_failed);
    } catch (...) {
        return Fail(Error::allocation_failed); // std::length_error and similar: the size was refused
    }
}

bool LooksLikeDbf(Bytes source) noexcept {
    try {
        Header header;
        return ReadHeader(source, header) == Error::none && header.month <= 12 && header.day <= 31;
    } catch (...) { return false; }
}

std::vector<std::string_view> CodePageNames(bool writable) {
    std::vector<std::string_view> names{"utf-8"};
    for (const auto& page : detail::CodePages())
        if (!writable || page.driver) names.push_back(page.name);
    return names;
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::unsupported_version: return "unsupported_version";
        case Error::encrypted: return "encrypted";
        case Error::invalid_header: return "invalid_header";
        case Error::no_fields: return "no_fields";
        case Error::unsupported_field_type: return "unsupported_field_type";
        case Error::invalid_record: return "invalid_record";
        case Error::item_limit: return "item_limit";
        case Error::model_limit: return "model_limit";
        case Error::unsupported_encoding: return "unsupported_encoding";
        case Error::allocation_failed: return "allocation_failed";
        case Error::invalid_options: return "invalid_options";
        case Error::invalid_table: return "invalid_table";
        case Error::invalid_text: return "invalid_text";
        case Error::unrepresentable_text: return "unrepresentable_text";
        case Error::column_limit: return "column_limit";
        case Error::output_limit: return "output_limit";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "dBASE table converted.";
        case Error::source_limit: return "The dBASE file is larger than this conversion admits.";
        case Error::truncated: return "The dBASE file is shorter than its header declares.";
        case Error::unsupported_version: return "The file does not start with a supported dBASE or FoxPro version byte.";
        case Error::encrypted: return "Encrypted dBASE files are not supported.";
        case Error::invalid_header: return "The dBASE header, field list and record length do not agree.";
        case Error::no_fields: return "The dBASE file declares no fields, so it holds no table.";
        case Error::unsupported_field_type: return "The dBASE file uses a field type or field length outside the supported profile.";
        case Error::invalid_record: return "A dBASE record does not start with a space or a deletion mark.";
        case Error::item_limit: return "The dBASE file holds more cells than this conversion admits.";
        case Error::model_limit: return "The decoded dBASE table is larger than this conversion admits.";
        case Error::unsupported_encoding: return "The file declares a code page that is not supported and holds non-ASCII text; name its encoding with the encoding option.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
        case Error::invalid_options: return "The encoding, code_page or last_update option is not valid.";
        case Error::invalid_table: return "The table has no columns, no header row, or rows of different widths.";
        case Error::invalid_text: return "The table holds text that is not valid UTF-8.";
        case Error::unrepresentable_text: return "The table holds characters outside the chosen code page; use code_page utf-8 or auto.";
        case Error::column_limit: return "dBASE output holds at most 255 columns.";
        case Error::output_limit: return "The dBASE output is larger than this conversion admits.";
    }
    return "dBASE conversion failed.";
}
} // namespace arken::fmt::dbf
