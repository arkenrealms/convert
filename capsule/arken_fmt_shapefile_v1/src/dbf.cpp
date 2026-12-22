#include "detail.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>

namespace arken::fmt::shapefile::detail {
namespace {
std::string_view TrimRight(std::string_view text) {
    while (!text.empty() && (text.back() == ' ' || text.back() == '\0')) text.remove_suffix(1);
    return text;
}
std::string_view Trim(std::string_view text) {
    text = TrimRight(text);
    while (!text.empty() && (text.front() == ' ' || text.front() == '\0' || text.front() == '\t')) text.remove_prefix(1);
    return text;
}
bool Digits(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}
Value Number(std::string_view raw, bool whole, DbfStats& stats) {
    // The number ends at a NUL; what follows is left over from an earlier value.
    auto text = Trim(raw.substr(0, raw.find('\0')));
    if (text.empty()) return Value::Null();
    if (text.find_first_not_of('*') == std::string_view::npos) { // did not fit, or QGIS's null
        ++stats.overflowed;
        return Value::Null();
    }
    if (text.front() == '+' && text.size() > 1 && text[1] != '-' && text[1] != '+') text.remove_prefix(1);
    const char* first = text.data();
    const char* last = first + text.size();
    if (whole) {
        std::int64_t integer = 0;
        const auto parsed = std::from_chars(first, last, integer);
        if (parsed.ptr == last && parsed.ec == std::errc{}) return Value::Integer(integer);
        std::uint64_t large = 0;
        const auto parsedLarge = std::from_chars(first, last, large);
        if (parsedLarge.ptr == last && parsedLarge.ec == std::errc{}) return Value::Unsigned(large);
    }
    double real = 0;
    const auto parsed = arken::number_text::FromChars(first, last, real);
    if (parsed.ptr != last || parsed.ec != std::errc{} || !std::isfinite(real)) {
        ++stats.invalidNumbers;
        return Value::Null();
    }
    if (whole) {
        if (Digits(text.front() == '-' ? text.substr(1) : text)) ++stats.roundedIntegers; // beyond 64 bits
        else if (std::trunc(real) == real && std::fabs(real) < 9007199254740992.0) return Value::Integer(static_cast<std::int64_t>(real));
    }
    return Value::Real(real);
}
Value Logical(std::string_view raw, DbfStats& stats) {
    const auto text = Trim(raw);
    if (text.empty() || text == "?") return Value::Null();
    if (text.size() == 1) {
        if (std::string_view("TtYy1").find(text[0]) != std::string_view::npos) return Value::Boolean(true);
        if (std::string_view("FfNn0").find(text[0]) != std::string_view::npos) return Value::Boolean(false);
    }
    ++stats.invalidLogicals;
    return Value::Null();
}
bool ValidDate(std::string_view text) {
    if (text.size() != 8 || !Digits(text)) return false;
    const auto number = [&](std::size_t at, std::size_t size) {
        int value = 0;
        for (std::size_t i = 0; i < size; ++i) value = value * 10 + (text[at + i] - '0');
        return value;
    };
    const int year = number(0, 4), month = number(4, 2), day = number(6, 2);
    constexpr int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (year < 1 || month < 1 || month > 12 || day < 1) return false;
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return day <= days[month - 1] + (month == 2 && leap ? 1 : 0);
}
} // namespace

Dbf::Dbf(Bytes bytes, const std::optional<CodePage>& cpg, Encoding chosen, const Budget& budget) : bytes_(bytes) {
    if (bytes.size() < 33) Fail("truncated", "The attribute table (.dbf) ends inside its header.");
    const auto version = U8(bytes, 0);
    // The low three bits: 3 for dBASE III to IV and FoxBASE, 5 for dBASE V; dBASE II (2) and
    // dBASE 7 (4) lay their headers out differently. 0x30 to 0x32 are Visual FoxPro.
    if ((version & 7) != 3 && (version & 7) != 5 && !(version >= 0x30 && version <= 0x32))
        Fail("unsupported_dbf_version", "The attribute table (.dbf) is not in the dBASE III or IV layout.");
    rows_ = Le32(bytes, 4);
    first_ = Le16(bytes, 8);
    recordLength_ = Le16(bytes, 10);
    if (first_ < 33 || recordLength_ < 1) Fail("invalid_dbf_header", "The attribute table (.dbf) header is inconsistent.");
    if (first_ > bytes.size()) Fail("truncated", "The attribute table (.dbf) ends inside its header.");
    if (rows_ > (bytes.size() - first_) / recordLength_) Fail("truncated", "The attribute table (.dbf) is shorter than its header declares.");
    // Each row becomes a feature; checked before any pass over the rows.
    if (rows_ > budget.remainingNodes() / 4) Fail("item_limit", "The attribute table (.dbf) holds more records than this conversion admits.");
    // After the rows: the end marker and padding, or rows the header does not count.
    auto rest = Text(bytes.subspan(static_cast<std::size_t>(first_ + rows_ * recordLength_)));
    while (!rest.empty() && (rest.back() == '\0' || rest.back() == '\x1a' || rest.back() == ' ')) rest.remove_suffix(1);
    bytesAfterRows_ = rest.size();

    std::uint64_t plain = 1, extended = 1;
    for (std::uint64_t at = 32; at + 1 <= first_ && U8(bytes, at) != 0x0d; at += 32) {
        if (at + 32 > first_) {
            // Another byte in the terminator's place, or zero padding, is harmless.
            for (auto rest = at; rest < first_ && first_ - at > 1; ++rest)
                if (U8(bytes, rest) != 0) Fail("invalid_dbf_header", "The attribute table (.dbf) field list is damaged.");
            break;
        }
        if (U8(bytes, at) == 0) Fail("invalid_dbf_header", "The attribute table (.dbf) has a field without a name.");
        DbfField field;
        const auto name = Text(bytes.subspan(static_cast<std::size_t>(at), 11));
        rawNames_.emplace_back(TrimRight(name.substr(0, name.find('\0'))));
        field.type = static_cast<char>(U8(bytes, at + 11));
        field.width = U8(bytes, at + 16);
        field.decimals = U8(bytes, at + 17);
        switch (field.type) {
        case 'C': case 'N': case 'F': case 'L': case 'D': break;
        case 'M': Fail("unsupported_field_type", "The attribute table (.dbf) has a memo field, whose text lives in a file that shapefiles do not carry.");
        default: Fail("unsupported_field_type", "The attribute table (.dbf) has a field that is not text, number, logical or date.");
        }
        plain += field.width;
        extended += field.type == 'C' ? field.width + 256u * field.decimals : field.width;
        fields_.push_back(std::move(field));
    }
    // Clipper and FoxPro store text wider than 255 bytes with the high byte in the decimal
    // count; that reading applies only when it is the one that matches the record length.
    const bool wide = plain != recordLength_ && extended == recordLength_;
    if (!wide && plain > recordLength_) Fail("invalid_dbf_header", "The attribute table (.dbf) fields are wider than its records.");
    padding_ = wide ? 0 : recordLength_ - plain;
    std::uint32_t offset = 1;
    for (auto& field : fields_) {
        if (wide && field.type == 'C') field.width += 256u * field.decimals;
        field.offset = offset;
        offset += field.width;
    }

    chooseEncoding(cpg, chosen, U8(bytes, 29));
    // Names must be unique in the output: a repeated one gets the next free numeric suffix.
    std::set<std::string, std::less<>> used;
    TextStats ignored;
    for (std::size_t i = 0; i < fields_.size(); ++i) {
        auto name = DecodeText(rawNames_[i], encoding_, rawNames_[i].size() >= 10, ignored);
        if (name.empty()) name = "FIELD_" + std::to_string(i + 1);
        auto unique = name;
        for (std::uint32_t n = 1; !used.insert(unique).second; ++n) unique = name + "_" + std::to_string(n);
        if (unique != name || rawNames_[i].empty()) ++renamed_;
        fields_[i].name = std::move(unique);
    }
}

std::array<std::uint64_t, 4> Dbf::utf8Evidence() const {
    std::array<std::uint64_t, 4> counts{};
    const auto test = [&](std::string_view text, bool fullWidth) { ++counts[static_cast<std::size_t>(TestUtf8(text, fullWidth))]; };
    for (const auto& name : rawNames_) test(name, name.size() >= 10);
    for (const auto& field : fields_) {
        if (field.type != 'C') continue;
        if (field.width == 0) { // no bytes to read, and so no bound on this work from the file size
            counts[static_cast<std::size_t>(Utf8Evidence::ascii)] += rows_;
            continue;
        }
        for (std::uint64_t row = 0; row < rows_; ++row) {
            const auto text = TrimRight(Text(bytes_.subspan(static_cast<std::size_t>(first_ + row * recordLength_ + field.offset), field.width)));
            test(text, text.size() == field.width);
        }
    }
    return counts;
}

void Dbf::chooseEncoding(const std::optional<CodePage>& cpg, Encoding chosen, std::uint8_t driver) {
    CodePage page;
    if (chosen != Encoding::automatic) {
        page = {chosen, std::string(EncodingName(chosen))};
        encodingSource_ = "option";
    } else if (cpg && !cpg->name.empty()) {
        page = *cpg;
        encodingSource_ = "cpg";
    } else if (page = CodePageFromDriver(driver); !page.name.empty()) {
        encodingSource_ = "language_driver";
    } else {
        // Nothing names a code page: UTF-8 when all the text is valid UTF-8, otherwise Windows-1252.
        // A character cut by the end of its field speaks for UTF-8 only beside whole ones.
        const auto evidence = utf8Evidence();
        const auto valid = evidence[1], cut = evidence[2], invalid = evidence[3];
        page.encoding = invalid || (cut && !valid) ? Encoding::windows1252 : Encoding::utf8;
        page.name = std::string(EncodingName(page.encoding));
        encodingSource_ = "assumed";
    }
    if (page.encoding == Encoding::automatic) {
        if (utf8Evidence()[0] != rawNames_.size() + rows_ * static_cast<std::uint64_t>(std::count_if(fields_.begin(), fields_.end(), [](const DbfField& f) { return f.type == 'C'; })))
            Fail("unsupported_encoding", "The attribute text uses a code page this converter has no table for; choose one with the encoding option.");
        page.encoding = Encoding::utf8; // plain ASCII
    }
    encoding_ = page.encoding;
    encodingName_ = std::move(page.name);
}

Value Dbf::row(std::uint64_t index, Budget& budget, DbfStats& stats) const {
    const auto record = Text(bytes_.subspan(static_cast<std::size_t>(first_ + index * recordLength_), recordLength_));
    if (record[0] == '*') {
        ++stats.deleted;
        return Value::Null();
    }
    if (record[0] != ' ') ++stats.unknownFlags;
    std::uint64_t names = 0;
    for (const auto& field : fields_) names += field.name.size() > 15 ? field.name.size() + 1 : 0;
    budget.nodes(fields_.size(), names);
    Value properties = Value::Object();
    properties.object.reserve(fields_.size());
    for (const auto& field : fields_) {
        const auto raw = record.substr(field.offset, field.width);
        Value value;
        switch (field.type) {
        case 'N': case 'F': value = Number(raw, field.decimals == 0 && field.type == 'N', stats); break;
        case 'L': value = Logical(raw, stats); break;
        case 'D': {
            const auto text = Trim(raw);
            if (text.empty() || text.find_first_not_of('0') == std::string_view::npos) break;
            if (ValidDate(text)) {
                std::string date(text.substr(0, 4));
                date.append("-").append(text.substr(4, 2)).append("-").append(text.substr(6, 2));
                value = Value::Timestamp(std::move(date));
            } else {
                ++stats.invalidDates;
                value = Value::Text(DecodeText(text, encoding_ == Encoding::utf8 ? Encoding::latin1 : encoding_, false, stats.text));
            }
            break;
        }
        default: {
            const auto text = TrimRight(raw);
            budget.bytes(text.size() * 3);
            value = Value::Text(DecodeText(text, encoding_, text.size() == field.width, stats.text));
        }
        }
        properties.object.push_back({field.name, std::move(value)});
    }
    return properties;
}
} // namespace arken::fmt::shapefile::detail
