#include "detail.hpp"
#include <algorithm>

// ComicInfo.xml (the ComicRack schema): direct text children of the ComicInfo root. A flat scan
// with a depth counter; no DTD, no entity other than the five predefined and numeric ones.
namespace arken::fmt::comic::detail {
namespace {
constexpr std::size_t maximumText = 1000; // characters kept per value

void PutUtf8(std::string& out, std::uint32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xc0 | c >> 6);
        out += static_cast<char>(0x80 | (c & 63));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xe0 | c >> 12);
        out += static_cast<char>(0x80 | (c >> 6 & 63));
        out += static_cast<char>(0x80 | (c & 63));
    } else {
        out += static_cast<char>(0xf0 | c >> 18);
        out += static_cast<char>(0x80 | (c >> 12 & 63));
        out += static_cast<char>(0x80 | (c >> 6 & 63));
        out += static_cast<char>(0x80 | (c & 63));
    }
}
bool Space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
bool Unescape(std::string_view text, std::string& out) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '&') { out += text[i]; continue; }
        const auto end = text.substr(i, 12).find(';');
        if (end == std::string_view::npos) return false;
        const auto name = text.substr(i + 1, end - 1);
        if (name == "amp") out += '&';
        else if (name == "lt") out += '<';
        else if (name == "gt") out += '>';
        else if (name == "quot") out += '"';
        else if (name == "apos") out += '\'';
        else if (name.size() > 1 && name[0] == '#') {
            const bool hex = name[1] == 'x';
            const auto digits = name.substr(hex ? 2 : 1);
            std::uint32_t code = 0;
            const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), code, hex ? 16 : 10);
            if (parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size() || code == 0 || code > 0x10ffff || (code >= 0xd800 && code < 0xe000)) return false;
            PutUtf8(out, code);
        } else {
            return false;
        }
        i += end;
    }
    return true;
}
// Whitespace and control characters collapse to single spaces; bounded without splitting a character.
std::string Tidy(std::string_view text, std::uint64_t& shortened) {
    std::string out;
    std::size_t characters = 0;
    bool gap = false;
    for (const char c : text) {
        const auto u = static_cast<std::uint8_t>(c);
        if (u <= 0x20 || u == 0x7f) { gap = !out.empty(); continue; }
        if ((u & 0xc0) != 0x80 && ++characters > maximumText) { ++shortened; break; }
        if (gap) out += ' ';
        gap = false;
        out += c;
    }
    return out;
}
std::string Utf16(Bytes b, bool little) {
    std::string out;
    for (std::uint64_t p = 2; p + 1 < b.size(); p += 2) {
        std::uint32_t c = little ? Le16(b, p) : Be16(b, p);
        if (c >= 0xd800 && c < 0xdc00 && p + 3 < b.size()) {
            const auto low = little ? Le16(b, p + 2) : Be16(b, p + 2);
            if (low >= 0xdc00 && low < 0xe000) {
                c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                p += 2;
            }
        }
        PutUtf8(out, c); // a lone surrogate fails the UTF-8 check that follows
    }
    return out;
}
bool Parse(std::string_view xml, ComicInfo& info) {
    std::uint64_t depth = 0;
    bool rooted = false, closed = false;
    std::string* target = nullptr;
    std::string value, manga;
    const auto select = [&](std::string_view name) -> std::string* {
        if (name == "Title") return &info.title;
        if (name == "Series") return &info.series;
        if (name == "Number") return &info.number;
        if (name == "Writer") return &info.writer;
        return name == "Manga" ? &manga : nullptr;
    };
    std::size_t p = 0;
    while (p < xml.size()) {
        if (xml[p] != '<') {
            const auto end = std::min(xml.find('<', p), xml.size());
            const auto text = xml.substr(p, end - p);
            if (depth == 0 && !std::all_of(text.begin(), text.end(), Space)) return false;
            if (target && depth == 2 && !Unescape(text, value)) return false;
            p = end;
            continue;
        }
        const auto rest = xml.substr(p);
        if (rest.starts_with("<!--")) {
            const auto end = xml.find("-->", p + 4);
            if (end == std::string_view::npos) return false;
            p = end + 3;
        } else if (rest.starts_with("<![CDATA[")) {
            const auto end = xml.find("]]>", p + 9);
            if (end == std::string_view::npos || depth == 0) return false;
            if (target && depth == 2) value += xml.substr(p + 9, end - p - 9);
            p = end + 3;
        } else if (rest.starts_with("<?")) {
            const auto end = xml.find("?>", p + 2);
            if (end == std::string_view::npos) return false;
            p = end + 2;
        } else if (rest.starts_with("<!")) {
            return false; // no DTD
        } else {
            // A tag ends at the first '>' outside quotes.
            auto end = p + 1;
            char quote = 0;
            for (; end < xml.size() && (quote || xml[end] != '>'); ++end) {
                const char c = xml[end];
                if (quote) { if (c == quote) quote = 0; }
                else if (c == '"' || c == '\'') quote = c;
                else if (c == '<') return false;
            }
            if (end >= xml.size()) return false;
            auto tag = xml.substr(p + 1, end - p - 1);
            p = end + 1;
            const bool closing = tag.starts_with('/');
            if (closing) tag.remove_prefix(1);
            const bool empty = !closing && tag.ends_with('/');
            const auto name = tag.substr(0, std::min(tag.find_first_of(" \t\r\n/"), tag.size()));
            if (name.empty()) return false;
            if (closing) {
                if (depth == 0) return false;
                if (depth == 2 && target) {
                    *target = Tidy(value, info.shortenedValues);
                    target = nullptr;
                }
                if (--depth == 0) {
                    if (name != "ComicInfo") return false;
                    closed = true;
                }
                continue;
            }
            if (depth == 0) {
                if (rooted || name != "ComicInfo") return false;
                rooted = true;
                closed = empty;
            }
            if (empty) continue;
            if (++depth == 2) {
                target = select(name);
                info.unusedFields += target == nullptr;
                value.clear();
            }
        }
    }
    info.rightToLeft = manga == "YesAndRightToLeft";
    return rooted && closed;
}
}

bool ParseComicInfo(Bytes b, ComicInfo& out) {
    std::string text;
    if (StartsWith(b, "\xff\xfe") || StartsWith(b, "\xfe\xff")) text = Utf16(b, StartsWith(b, "\xff\xfe"));
    else text.assign(reinterpret_cast<const char*>(b.data()), b.size());
    if (text.starts_with("\xef\xbb\xbf")) text.erase(0, 3);
    if (ValidUtf8(text) && Parse(text, out)) return true;
    out = {};
    return false;
}
} // namespace arken::fmt::comic::detail
