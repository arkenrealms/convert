#include "detail.hpp"
#include <array>

namespace arken::fmt::tablemarkup::detail {
namespace {
struct Entity { std::string_view name; char32_t first, second; };
constexpr Entity entities[] = {
#include "entities.inc"
};
constexpr std::size_t longestEntity = 32; // "CounterClockwiseContourIntegral;"
constexpr std::array<char16_t, 32> windows1252{0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030,
    0x0160, 0x2039, 0x0152, 0x8D, 0x017D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122,
    0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178};

const Entity* Find(std::string_view name) noexcept {
    const auto* it = std::lower_bound(std::begin(entities), std::end(entities), name,
        [](const Entity& e, std::string_view n) { return e.name < n; });
    return it != std::end(entities) && it->name == name ? it : nullptr;
}
int HexValue(char c) noexcept {
    if (Digit(c)) return c - '0';
    c = Lower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
// The value of name="value" (quotes optional) after `key` inside one tag.
std::string_view Setting(std::string_view tag, std::string_view key) noexcept {
    for (std::size_t at = 0; (at = FindNoCase(tag, key, at)) != tag.npos;) {
        at += key.size();
        auto p = at;
        while (p < tag.size() && Space(tag[p])) ++p;
        if (p >= tag.size() || tag[p] != '=') continue;
        ++p;
        while (p < tag.size() && Space(tag[p])) ++p;
        if (p < tag.size() && (tag[p] == '"' || tag[p] == '\'')) ++p;
        const auto start = p;
        while (p < tag.size() && !Space(tag[p]) && tag[p] != '"' && tag[p] != '\'' && tag[p] != ';' && tag[p] != '>' && tag[p] != '?') ++p;
        return tag.substr(start, p - start);
    }
    return {};
}
std::string_view DeclaredCharset(std::string_view source) noexcept {
    const auto head = source.substr(0, 1024);
    if (head.starts_with("<?xml")) {
        const auto name = Setting(head.substr(0, head.find('>')), "encoding");
        if (!name.empty()) return name;
    }
    for (std::size_t p = 0; (p = head.find('<', p)) != head.npos;) {
        if (head.substr(p).starts_with("<!--")) {
            p = CommentEnd(head, p);
            if (p == head.npos) break;
            continue;
        }
        const auto end = std::min(head.find('>', p), head.size());
        if (EqualsNoCase(head.substr(p, 5), "<meta")) {
            const auto name = Setting(head.substr(p, end - p), "charset");
            if (!name.empty()) return name;
        }
        ++p;
    }
    return {};
}
void Utf16(std::string_view s, bool big, std::string& out) {
    if (s.size() % 2) Fail(Error::invalid_encoding);
    const auto unit = [&](std::size_t i) {
        const auto a = static_cast<unsigned char>(s[i]), b = static_cast<unsigned char>(s[i + 1]);
        return static_cast<char32_t>(big ? a << 8 | b : b << 8 | a);
    };
    for (std::size_t i = 0; i < s.size(); i += 2) {
        auto c = unit(i);
        if (c >= 0xD800 && c <= 0xDFFF) {
            if (c >= 0xDC00 || i + 4 > s.size()) Fail(Error::invalid_encoding);
            const auto low = unit(i + 2);
            if (low < 0xDC00 || low > 0xDFFF) Fail(Error::invalid_encoding);
            c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
            i += 2;
        }
        AppendUtf8(out, c);
    }
}
void NormalizeLineEnds(std::string& s) {
    if (s.find('\r') == s.npos) return;
    std::size_t out = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\r') { s[out++] = s[i]; continue; }
        s[out++] = '\n';
        if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
    }
    s.resize(out);
}
} // namespace

bool EqualsNoCase(std::string_view s, std::string_view lowercase) noexcept {
    if (s.size() != lowercase.size()) return false;
    for (std::size_t i = 0; i < s.size(); ++i)
        if (Lower(s[i]) != lowercase[i]) return false;
    return true;
}
std::size_t FindNoCase(std::string_view s, std::string_view lowercase, std::size_t from) noexcept {
    for (auto i = from; i + lowercase.size() <= s.size(); ++i)
        if (Lower(s[i]) == lowercase[0] && EqualsNoCase(s.substr(i, lowercase.size()), lowercase)) return i;
    return s.npos;
}
std::string_view TrimSpace(std::string_view s) noexcept {
    while (!s.empty() && Space(s.front())) s.remove_prefix(1);
    while (!s.empty() && Space(s.back())) s.remove_suffix(1);
    return s;
}
std::string Lowered(std::string_view s) {
    std::string out(s);
    for (auto& c : out) c = Lower(c);
    return out;
}
void AppendUtf8(std::string& out, char32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | c >> 6);
        out += static_cast<char>(0x80 | (c & 63));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | c >> 12);
        out += static_cast<char>(0x80 | (c >> 6 & 63));
        out += static_cast<char>(0x80 | (c & 63));
    } else {
        out += static_cast<char>(0xF0 | c >> 18);
        out += static_cast<char>(0x80 | (c >> 12 & 63));
        out += static_cast<char>(0x80 | (c >> 6 & 63));
        out += static_cast<char>(0x80 | (c & 63));
    }
}
bool ValidUtf8(std::string_view s) noexcept {
    for (std::size_t i = 0; i < s.size();) {
        const auto a = static_cast<unsigned char>(s[i]);
        if (a < 0x80) { ++i; continue; }
        const std::size_t length = a >= 0xC2 && a <= 0xDF ? 2 : (a & 0xF0) == 0xE0 ? 3 : a >= 0xF0 && a <= 0xF4 ? 4 : 0;
        if (!length || s.size() - i < length) return false;
        for (std::size_t k = 1; k < length; ++k)
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        const auto b = static_cast<unsigned char>(s[i + 1]);
        if ((a == 0xE0 && b < 0xA0) || (a == 0xED && b > 0x9F) || (a == 0xF0 && b < 0x90) || (a == 0xF4 && b > 0x8F)) return false;
        i += length;
    }
    return true;
}
std::string DecodeSource(std::span<const std::byte> bytes, Charset charset, bool html, std::string_view& used) {
    std::string_view s(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::string out;
    if (s.starts_with("\xFF\xFE") || s.starts_with("\xFE\xFF")) {
        used = s[0] == '\xFE' ? "utf-16be" : "utf-16le";
        Utf16(s.substr(2), s[0] == '\xFE', out);
        NormalizeLineEnds(out);
        return out;
    }
    used = "utf-8";
    if (s.starts_with("\xEF\xBB\xBF")) {
        s.remove_prefix(3);
        charset = Charset::utf8;
    }
    if (charset == Charset::automatic && html) {
        const auto name = DeclaredCharset(s);
        const auto is = [&](std::initializer_list<std::string_view> names) {
            return std::any_of(names.begin(), names.end(), [&](std::string_view n) { return EqualsNoCase(name, n); });
        };
        if (is({"windows-1252", "cp1252", "x-cp1252", "iso-8859-1", "iso8859-1", "iso_8859-1", "latin1", "latin-1", "l1", "us-ascii", "ascii"})) {
            charset = Charset::windows1252; // Latin-1 and ASCII labels mean Windows-1252 on the web
        } else if (!name.empty() && !is({"utf-8", "utf8", "unicode-1-1-utf-8", "utf-16", "utf-16le", "utf-16be"})) {
            // Every remaining web encoding agrees with ASCII outside escape sequences.
            if (std::any_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80 || c == '\x1B'; }) || is({"utf-7"}))
                Fail(Error::unsupported_charset);
        }
    }
    if (charset == Charset::windows1252) {
        used = "windows-1252";
        for (const char c : s) {
            const auto b = static_cast<unsigned char>(c);
            AppendUtf8(out, b >= 0x80 && b < 0xA0 ? windows1252[b - 0x80] : b);
        }
    } else {
        if (!ValidUtf8(s)) Fail(Error::invalid_encoding);
        out = s;
    }
    NormalizeLineEnds(out);
    return out;
}

std::size_t DecodeReference(std::string_view s, std::size_t at, References mode, std::string& out) {
    auto p = at + 1;
    if (p >= s.size()) return 0;
    if (s[p] == '#') {
        ++p;
        const bool hex = p < s.size() && (s[p] == 'x' || s[p] == 'X');
        if (hex) ++p;
        const auto start = p;
        std::uint32_t value = 0;
        for (; p < s.size(); ++p) {
            const int digit = hex ? HexValue(s[p]) : Digit(s[p]) ? s[p] - '0' : -1;
            if (digit < 0) break;
            value = std::min<std::uint32_t>(value * (hex ? 16u : 10u) + static_cast<std::uint32_t>(digit), 0x110000u);
        }
        if (p == start) return 0;
        const bool closed = p < s.size() && s[p] == ';';
        if (mode == References::markdown && (!closed || p - start > (hex ? 6u : 7u))) return 0;
        if (mode != References::markdown && value >= 0x80 && value < 0xA0) value = windows1252[value - 0x80];
        if (value == 0 || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) value = 0xFFFD;
        AppendUtf8(out, static_cast<char32_t>(value));
        return p + (closed ? 1 : 0) - at;
    }
    const auto start = p;
    while (p < s.size() && p - start < longestEntity && (Alpha(s[p]) || Digit(s[p]))) ++p;
    const Entity* entity = p < s.size() && s[p] == ';' ? Find(s.substr(start, p + 1 - start)) : nullptr;
    std::size_t length = p + 1 - start;
    if (!entity && mode != References::markdown)
        for (length = std::min<std::size_t>(p - start, 6); length >= 2 && !entity; --length)
            if ((entity = Find(s.substr(start, length)))) {
                const auto next = start + length;
                if (mode == References::attribute && next < s.size() && (s[next] == '=' || Alpha(s[next]) || Digit(s[next]))) return 0;
                break;
            }
    if (!entity) return 0;
    AppendUtf8(out, entity->first);
    if (entity->second) AppendUtf8(out, entity->second);
    return start + length - at;
}

bool IsJsonNumber(std::string_view s) noexcept {
    std::size_t p = 0;
    const auto digits = [&] { const auto start = p; while (p < s.size() && Digit(s[p])) ++p; return p - start; };
    if (p < s.size() && s[p] == '-') ++p;
    if (p >= s.size() || !Digit(s[p])) return false;
    if (s[p] == '0') ++p;
    else digits();
    if (p < s.size() && s[p] == '.') {
        ++p;
        if (!digits()) return false;
    }
    if (p < s.size() && (s[p] == 'e' || s[p] == 'E')) {
        ++p;
        if (p < s.size() && (s[p] == '+' || s[p] == '-')) ++p;
        if (!digits()) return false;
    }
    return p == s.size();
}
TableCell MakeCell(std::string text, bool infer) {
    TableCell cell;
    if (text.empty()) return cell;
    cell.kind = !infer ? CellKind::text : IsJsonNumber(text) ? CellKind::number
        : text == "true" || text == "false" ? CellKind::boolean : CellKind::text;
    cell.value = std::move(text);
    return cell;
}
} // namespace arken::fmt::tablemarkup::detail
