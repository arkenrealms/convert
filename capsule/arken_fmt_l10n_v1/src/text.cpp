#include "internal.hpp"
#include <algorithm>
#include <array>

namespace arken::fmt::l10n::detail {
namespace {
constexpr std::array<std::string_view, 7> columnNames{"key", "source", "target", "context", "comment", "plural_index", "flags"};
constexpr std::array<std::string Unit::*, 7> columnFields{&Unit::key, &Unit::source, &Unit::target, &Unit::context, &Unit::comment,
    &Unit::plural, &Unit::flags};
// 0x80..0x9f of Windows-1252; 0 marks an unassigned byte.
constexpr std::array<std::uint16_t, 32> windows1252High{0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0, 0x017D, 0, 0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,
    0x017E, 0x0178};
std::uint32_t Latin9(std::uint8_t c) {
    switch (c) {
        case 0xA4: return 0x20AC; case 0xA6: return 0x0160; case 0xA8: return 0x0161; case 0xB4: return 0x017D;
        case 0xB8: return 0x017E; case 0xBC: return 0x0152; case 0xBD: return 0x0153; case 0xBE: return 0x0178;
        default: return c;
    }
}
// Length of the valid sequence at `at`, 0 when invalid.
std::size_t Utf8Length(std::string_view s, std::size_t at) noexcept {
    const auto byte = [&](std::size_t i) { return static_cast<std::uint8_t>(s[i]); };
    const auto tail = [&](std::size_t i) { return i < s.size() && (byte(i) & 0xC0) == 0x80; };
    const auto c = byte(at);
    if (c < 0x80) return 1;
    if (c >= 0xC2 && c <= 0xDF) return tail(at + 1) ? 2 : 0;
    if ((c & 0xF0) == 0xE0) {
        if (!tail(at + 1) || !tail(at + 2)) return 0;
        if ((c == 0xE0 && byte(at + 1) < 0xA0) || (c == 0xED && byte(at + 1) > 0x9F)) return 0;
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        if (!tail(at + 1) || !tail(at + 2) || !tail(at + 3)) return 0;
        if ((c == 0xF0 && byte(at + 1) < 0x90) || (c == 0xF4 && byte(at + 1) > 0x8F)) return 0;
        return 4;
    }
    return 0;
}
[[noreturn]] void BadEncoding() { Fail("invalid_encoding", "The file holds bytes that are not valid in its character encoding."); }
}

void Fail(std::string code, std::string message) { throw Error{std::move(code), std::move(message)}; }

Decoded Finish(Reading&& reading) {
    namespace tabular = arken::document::v1::tabular;
    tabular::Table table;
    table.columns = columnNames.size();
    table.rows.reserve(reading.units.items.size() + 1);
    auto& header = table.rows.emplace_back();
    for (const auto name : columnNames) header.push_back({tabular::CellKind::text, std::string(name), {}});
    for (auto& unit : reading.units.items) {
        auto& row = table.rows.emplace_back(columnNames.size());
        for (std::size_t i = 0; i < columnNames.size(); ++i) {
            auto& text = unit.*columnFields[i];
            if (text.empty()) continue;
            row[i].kind = tabular::CellKind::text;
            row[i].value = std::move(text);
        }
    }
    Decoded result;
    result.report.emplace_back("rows", std::to_string(reading.units.items.size()));
    for (auto& entry : reading.report) result.report.push_back(std::move(entry));
    reading.counts.into(result.report);
    result.model = registry::MakeModel(registry::kind::table, std::move(table));
    return result;
}

Writing FromTable(const Table& table, std::initializer_list<std::string_view> required, const Limits& limits) {
    Writing writing;
    if (table.rows.empty()) Fail("missing_header", "The table needs a header row that names its columns (key, source, target, ...).");
    std::array<std::size_t, columnNames.size()> at;
    at.fill(table.rows.front().size());
    const auto absent = table.rows.front().size();
    for (std::size_t c = 0; c < absent; ++c) {
        const auto name = Lower(Trim(table.rows.front()[c].value));
        const auto found = std::find(columnNames.begin(), columnNames.end(), name);
        if (found == columnNames.end()) {
            writing.counts.add("unknown_columns_ignored");
            continue;
        }
        auto& slot = at[static_cast<std::size_t>(found - columnNames.begin())];
        if (slot != absent) Fail("duplicate_column", "The table's header row names the column '" + name + "' twice.");
        slot = c;
    }
    for (const auto name : required)
        if (at[static_cast<std::size_t>(std::find(columnNames.begin(), columnNames.end(), name) - columnNames.begin())] == absent)
            Fail("missing_column", "The table's header row has no '" + std::string(name) + "' column, which this format requires.");
    if (table.rows.size() - 1 > limits.maximumItems) Fail("item_limit", "The table holds more rows than this conversion admits.");
    Units units(limits);
    for (std::size_t r = 1; r < table.rows.size(); ++r) {
        const auto& row = table.rows[r];
        Unit unit;
        bool any = false;
        for (std::size_t c = absent; c < row.size(); ++c)
            if (!row[c].value.empty()) writing.counts.add("cells_without_column_ignored");
        for (std::size_t i = 0; i < columnNames.size(); ++i) {
            if (at[i] == absent || at[i] >= row.size()) continue;
            const auto& value = row[at[i]].value;
            if (value.empty()) continue;
            if (!ValidUtf8(value) || value.find('\0') != std::string::npos) Fail("invalid_text", "A table cell is not valid UTF-8 text.");
            unit.*columnFields[i] = value;
            any = true;
        }
        if (!any) {
            writing.counts.add("empty_rows_skipped");
            continue;
        }
        unit.plural = std::string(Trim(unit.plural));
        std::string flags;
        for (const auto& flag : SplitFlags(unit.flags)) Join(flags, flag, ", ");
        unit.flags = std::move(flags);
        units.add(std::move(unit));
    }
    writing.units = std::move(units.items);
    return writing;
}
Encoded FinishWrite(Writing&& writing, const std::string& bytes) {
    Encoded result;
    const auto view = std::as_bytes(std::span(bytes));
    result.bytes.assign(view.begin(), view.end());
    result.report = std::move(writing.report);
    writing.counts.into(result.report);
    return result;
}

std::optional<Charset> CharsetByName(std::string_view name) {
    std::string id;
    for (const char c : Lower(name))
        if (c != '-' && c != '_') id += c;
    // "CHARSET" is the placeholder of an uninitialised template.
    if (id.empty() || id == "charset" || id == "utf8" || id == "ascii" || id == "usascii" || id == "ansix3.41968") return Charset::utf8;
    if (id == "iso88591" || id == "latin1") return Charset::latin1;
    if (id == "iso885915" || id == "latin9") return Charset::latin9;
    if (id == "windows1252" || id == "cp1252") return Charset::windows1252;
    return std::nullopt;
}
bool ValidUtf8(std::string_view s) noexcept {
    for (std::size_t i = 0; i < s.size();) {
        const auto n = Utf8Length(s, i);
        if (!n) return false;
        i += n;
    }
    return true;
}
void AppendUtf8(std::string& out, std::uint32_t c) {
    const auto put = [&](std::uint32_t b) { out.push_back(static_cast<char>(static_cast<std::uint8_t>(b))); };
    if (c < 0x80) put(c);
    else if (c < 0x800) {
        put(0xC0 | (c >> 6));
        put(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        put(0xE0 | (c >> 12));
        put(0x80 | ((c >> 6) & 0x3F));
        put(0x80 | (c & 0x3F));
    } else {
        put(0xF0 | (c >> 18));
        put(0x80 | ((c >> 12) & 0x3F));
        put(0x80 | ((c >> 6) & 0x3F));
        put(0x80 | (c & 0x3F));
    }
}
std::string ToUtf8(std::string_view bytes, Charset charset) {
    if (charset == Charset::utf8) {
        if (bytes.starts_with("\xEF\xBB\xBF")) bytes.remove_prefix(3);
        if (!ValidUtf8(bytes)) BadEncoding();
        return std::string(bytes);
    }
    std::string out;
    out.reserve(bytes.size());
    if (charset == Charset::utf16le || charset == Charset::utf16be) {
        if (bytes.size() % 2) BadEncoding();
        const auto unit = [&](std::size_t i) {
            const std::uint32_t a = static_cast<std::uint8_t>(bytes[i]), b = static_cast<std::uint8_t>(bytes[i + 1]);
            return charset == Charset::utf16le ? a | (b << 8) : (a << 8) | b;
        };
        for (std::size_t i = 0; i < bytes.size(); i += 2) {
            auto c = unit(i);
            if (i == 0 && c == 0xFEFF) continue;
            if (c >= 0xDC00 && c < 0xE000) BadEncoding();
            if (c >= 0xD800 && c < 0xDC00) {
                if (i + 4 > bytes.size()) BadEncoding();
                const auto low = unit(i + 2);
                if (low < 0xDC00 || low >= 0xE000) BadEncoding();
                c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            }
            AppendUtf8(out, c);
        }
        return out;
    }
    for (const char raw : bytes) {
        const auto c = static_cast<std::uint8_t>(raw);
        std::uint32_t point = c;
        if (charset == Charset::latin9) point = Latin9(c);
        else if (charset == Charset::windows1252 && c >= 0x80 && c < 0xA0) {
            point = windows1252High[c - 0x80];
            if (!point) BadEncoding();
        }
        AppendUtf8(out, point);
    }
    return out;
}
std::string Utf8ToUtf16Le(std::string_view text, const Limits& limits) {
    // Never more than two output bytes per input byte, plus the mark.
    if (text.size() > (limits.maximumOutputBytes < 2 ? 0 : limits.maximumOutputBytes - 2) && text.size() / 2 > limits.maximumOutputBytes)
        Fail("output_limit", "The converted file is larger than this conversion admits.");
    std::string out("\xFF\xFE", 2);
    const auto put = [&](std::uint32_t u) {
        out.push_back(static_cast<char>(static_cast<std::uint8_t>(u & 0xFF)));
        out.push_back(static_cast<char>(static_cast<std::uint8_t>(u >> 8)));
    };
    for (std::size_t i = 0; i < text.size();) {
        const auto n = Utf8Length(text, i);
        if (!n) BadEncoding();
        std::uint32_t c = static_cast<std::uint8_t>(text[i]);
        if (n > 1) c &= 0xFFu >> (n + 1);
        for (std::size_t k = 1; k < n; ++k) c = (c << 6) | (static_cast<std::uint8_t>(text[i + k]) & 0x3F);
        i += n;
        if (c >= 0x10000) {
            put(0xD800 + ((c - 0x10000) >> 10));
            put(0xDC00 + ((c - 0x10000) & 0x3FF));
        } else put(c);
        if (out.size() > limits.maximumOutputBytes) Fail("output_limit", "The converted file is larger than this conversion admits.");
    }
    return out;
}
std::string_view Chars(Bytes bytes) noexcept { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
bool IsSpace(char c) noexcept { return c == ' ' || (c >= '\t' && c <= '\r'); }
int HexDigit(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
std::string_view Trim(std::string_view s) noexcept {
    while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && IsSpace(s.back())) s.remove_suffix(1);
    return s;
}
std::string Lower(std::string_view s) {
    std::string out(s);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}
void Join(std::string& to, std::string_view text, std::string_view separator) {
    if (text.empty()) return;
    if (!to.empty()) to += separator;
    to += text;
}
std::string SniffText(Bytes bytes, std::size_t maximum) {
    auto s = Chars(bytes).substr(0, maximum & ~std::size_t{1});
    if (s.starts_with("\xEF\xBB\xBF")) return std::string(s.substr(3));
    const bool le = s.starts_with("\xFF\xFE") || (s.size() >= 2 && s[0] && !s[1]);
    const bool be = s.starts_with("\xFE\xFF") || (s.size() >= 2 && !s[0] && s[1]);
    if (!le && !be) return std::string(s);
    std::string out; // ASCII is enough to recognise a format
    for (std::size_t i = 0; i + 1 < s.size(); i += 2) {
        const char low = le ? s[i] : s[i + 1], high = le ? s[i + 1] : s[i];
        if (i == 0 && static_cast<std::uint8_t>(high) == 0xFE) continue;
        out.push_back(!high && static_cast<std::uint8_t>(low) < 0x80 ? low : '?');
    }
    return out;
}

std::vector<std::string> SplitFlags(std::string_view text) {
    std::vector<std::string> flags;
    for (std::size_t at = 0; at <= text.size();) {
        const auto end = std::min(text.find_first_of(",\n\r", at), text.size());
        if (const auto flag = Trim(text.substr(at, end - at)); !flag.empty()) flags.emplace_back(flag);
        at = end + 1;
    }
    return flags;
}
void AddFlag(std::string& flags, std::string_view flag) { Join(flags, flag, ", "); }
bool HasFlag(std::string_view flags, std::string_view flag) {
    for (const auto& f : SplitFlags(flags))
        if (f == flag) return true;
    return false;
}
std::string LanguageTag(std::string_view text) {
    text = Trim(text);
    if (text.empty() || text.size() > 64) return {};
    for (const char c : text)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '@' || c == '.')) return {};
    return std::string(text);
}
std::string HeaderField(std::string_view header, std::string_view name) {
    const auto wanted = Lower(name) + ":";
    for (std::size_t at = 0; at < header.size();) {
        const auto end = std::min(header.find('\n', at), header.size());
        const auto line = header.substr(at, end - at);
        if (line.size() >= wanted.size() && Lower(line.substr(0, wanted.size())) == wanted) return std::string(Trim(line.substr(wanted.size())));
        at = end + 1;
    }
    return {};
}
Charset HeaderCharset(std::string_view header) {
    const auto type = Lower(HeaderField(header, "Content-Type"));
    const auto at = type.find("charset=");
    if (at == std::string::npos) return Charset::utf8;
    const auto name = std::string_view(type).substr(at + 8);
    const auto charset = CharsetByName(Trim(name.substr(0, name.find_first_of("; \t"))));
    if (!charset) Fail("unsupported_charset", "The file declares a character encoding other than UTF-8, ISO-8859-1, ISO-8859-15 or Windows-1252.");
    return *charset;
}

std::string SingleKey(const Unit& unit, bool suffixPlurals, Counts& counts) {
    std::string key;
    if (!unit.context.empty()) {
        key = unit.context + "|";
        counts.add("contexts_joined_to_key");
    }
    key += unit.key;
    if (suffixPlurals && !unit.plural.empty()) {
        key += "[" + unit.plural + "]";
        counts.add("plural_forms_joined_to_key");
    }
    return key;
}
const std::string& SingleValue(const Unit& unit, Counts& counts) {
    if (!unit.target.empty()) {
        if (!unit.source.empty()) counts.add("sources_dropped");
        return unit.target;
    }
    if (!unit.source.empty()) counts.add("values_from_source");
    return unit.source;
}
void DropHeaders(Writing& writing) {
    const auto removed = std::erase_if(writing.units, [](const Unit& u) { return IsHeader(u); });
    writing.counts.add("header_rows_dropped", removed);
    for (const auto& unit : writing.units)
        if (unit.key.empty()) Fail("missing_key", "A table row has text but no key.");
}
int CategoryRank(std::string_view name) noexcept {
    constexpr std::array<std::string_view, 6> names{"zero", "one", "two", "few", "many", "other"};
    for (std::size_t i = 0; i < names.size(); ++i)
        if (names[i] == name) return static_cast<int>(i);
    return -1;
}
std::string_view PluralCategory(std::size_t n, std::size_t count) {
    using List = std::array<std::string_view, 6>;
    static constexpr std::array<List, 6> lists{List{"other"}, List{"one", "other"}, List{"one", "few", "other"}, List{"one", "two", "few", "other"},
        List{"one", "two", "few", "many", "other"}, List{"zero", "one", "two", "few", "many", "other"}};
    if (count == 0 || count > lists.size() || n >= count) return {};
    return lists[count - 1][n];
}
bool ParseIndex(std::string_view text, std::size_t maximum, std::size_t& out) {
    std::size_t value = 0;
    if (text.empty() || text.size() > 9) return false;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + static_cast<std::size_t>(c - '0');
    }
    if (value > maximum) return false;
    out = value;
    return true;
}
} // namespace arken::fmt::l10n::detail
