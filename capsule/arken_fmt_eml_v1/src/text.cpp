#include "detail.hpp"
#include <algorithm>
#include <array>

namespace arken::fmt::eml::detail {
void Fail(std::string code, std::string message) { throw Stop{{std::move(code), std::move(message)}}; }
void Context::charge(std::uint64_t bytes) {
    if (bytes > limits.maximumModelBytes || used > limits.maximumModelBytes - bytes)
        Fail("model_limit", "The decoded message is larger than this conversion admits.");
    used += bytes;
}
void Context::defect(const char* counter, std::string code, std::string message) {
    if (!options.lossy) Fail(std::move(code), std::move(message));
    repaired = true;
    ++counts[counter];
}
void Context::append(registry::Report& report) const {
    for (const auto& [name, n] : counts) report.emplace_back(name, std::to_string(n));
    if (repaired) report.emplace_back("lossy_output", "true");
}

char Lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
std::string Lowered(std::string_view s) {
    std::string out(s);
    for (auto& c : out) c = Lower(c);
    return out;
}
bool EqualsNoCase(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return Lower(x) == Lower(y); });
}
std::string_view Trim(std::string_view s) noexcept {
    constexpr std::string_view space = " \t\r\n";
    const auto first = s.find_first_not_of(space);
    if (first == std::string_view::npos) return {};
    return s.substr(first, s.find_last_not_of(space) - first + 1);
}
int Hex(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

namespace {
int Base64Value(char c) noexcept {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
// Complete base64 groups and white space only, with at least one group.
bool CompleteBase64(std::string_view s) noexcept {
    int have = 0;
    bool any = false, padding = false;
    for (const char c : s) {
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
        if (c == '=' ? have < 2 : padding || Base64Value(c) < 0) return false;
        padding = c == '=';
        any = true;
        if (++have == 4) { have = 0; padding = false; }
    }
    return any && have == 0;
}
}
Base64 DecodeBase64(std::string_view s) {
    Base64 result;
    result.bytes.reserve(s.size() / 4 * 3 + 3);
    std::uint32_t group = 0;
    int have = 0;
    std::size_t at = 0;
    bool padded = false, joined = false;
    const auto partial = [&] { // the last group has 2 or 3 characters
        result.bytes.push_back(static_cast<char>((group >> (have == 2 ? 4 : 10)) & 0xff));
        if (have == 3) result.bytes.push_back(static_cast<char>((group >> 2) & 0xff));
    };
    for (; at < s.size() && !padded; ++at) {
        const char c = s[at];
        const int value = Base64Value(c);
        if (value >= 0) {
            group = (group << 6) | static_cast<std::uint32_t>(value);
            if (++have == 4) {
                for (int shift = 16; shift >= 0; shift -= 8) result.bytes.push_back(static_cast<char>((group >> shift) & 0xff));
                have = 0;
                group = 0;
            }
        } else if (c == '=' && have >= 2) {
            // Some writers encode a file in separately padded pieces; the pieces after the first
            // are data, not a footer, when all that follows is complete base64.
            const auto rest = std::min(s.find_first_not_of("= \t\r\n", at), s.size());
            if (rest < s.size() && (joined || CompleteBase64(s.substr(rest)))) {
                joined = true; // the whole remainder was checked
                ++result.joined;
                partial();
                have = 0;
                group = 0;
                at = rest - 1;
                continue;
            }
            padded = true;
        } else if (c != '\r' && c != '\n' && c != ' ' && c != '\t') {
            ++result.ignored;
        }
    }
    if (have == 1) result.dangling = true;
    if (have >= 2) {
        partial();
        result.missingPadding = !padded;
    }
    for (; at < s.size(); ++at)
        if (std::string_view("= \t\r\n").find(s[at]) == std::string_view::npos) ++result.ignored;
    return result;
}

Quoted DecodeQuotedPrintable(std::string_view s) {
    Quoted result;
    result.bytes.reserve(s.size());
    for (std::size_t at = 0; at < s.size();) {
        const char c = s[at];
        if (c == ' ' || c == '\t') { // white space at the end of a line was added in transport
            const auto end = std::min(s.find_first_not_of(" \t", at), s.size());
            const bool lineEnd = end == s.size() || s[end] == '\n' || (s[end] == '\r' && end + 1 < s.size() && s[end + 1] == '\n');
            if (!lineEnd) result.bytes.append(s.substr(at, end - at));
            at = end;
            continue;
        }
        if (c != '=') { result.bytes.push_back(c); ++at; continue; }
        const int high = at + 1 < s.size() ? Hex(s[at + 1]) : -1;
        const int low = at + 2 < s.size() ? Hex(s[at + 2]) : -1;
        if (high >= 0 && low >= 0) {
            result.bytes.push_back(static_cast<char>(high * 16 + low));
            at += 3;
            continue;
        }
        const auto next = std::min(s.find_first_not_of(" \t", at + 1), s.size());
        if (next < s.size() && (s[next] == '\n' || s[next] == '\r')) { // soft line break
            at = next + (s[next] == '\r' && next + 1 < s.size() && s[next + 1] == '\n' ? 2 : 1);
            continue;
        }
        if (next == s.size() || (high >= 0 && at + 2 == s.size())) { result.cut = true; break; }
        ++result.invalidEscapes;
        result.bytes.push_back('=');
        ++at;
    }
    return result;
}

bool DecodeUuencode(std::string_view s, std::string& out) {
    std::size_t at = 0;
    bool begun = false;
    while (at < s.size()) {
        auto end = std::min(s.find('\n', at), s.size());
        auto line = s.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!begun) {
            if (line.starts_with("begin ")) begun = true;
            else if (!Trim(line).empty()) return false;
            continue;
        }
        if (line == "end") return at >= s.size() || Trim(s.substr(at)).empty(); // a second file would be lost
        if (line.empty()) continue;
        const auto six = [&](std::size_t i) {
            return i < line.size() ? (static_cast<unsigned>(static_cast<unsigned char>(line[i])) - 32u) & 63u : 0u;
        };
        const std::size_t length = six(0);
        if (line[0] < ' ' || line[0] > '`' || (line.size() - 1) * 3 / 4 + 2 < length) return false;
        for (std::size_t i = 1, left = length; left; i += 4) {
            const auto group = (six(i) << 18) | (six(i + 1) << 12) | (six(i + 2) << 6) | six(i + 3);
            for (int shift = 16; shift >= 0 && left; shift -= 8, --left) out.push_back(static_cast<char>((group >> shift) & 0xff));
        }
    }
    return false;
}

void AppendUtf8(std::string& out, char32_t c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<char>(0xc0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 63)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xe0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 63)));
        out.push_back(static_cast<char>(0x80 | (c & 63)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (c >> 18)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12) & 63)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 63)));
        out.push_back(static_cast<char>(0x80 | (c & 63)));
    }
}

namespace {
constexpr char32_t replacement = 0xfffd;
// Length of the well-formed UTF-8 sequence at `at`, 0 when there is none.
std::size_t Utf8Length(std::string_view s, std::size_t at) noexcept {
    const auto byte = [&](std::size_t i) { return static_cast<unsigned>(static_cast<unsigned char>(s[i])); };
    const unsigned a = byte(at);
    if (a < 0x80) return 1;
    const std::size_t n = a >= 0xc2 && a <= 0xdf ? 2 : a >= 0xe0 && a <= 0xef ? 3 : a >= 0xf0 && a <= 0xf4 ? 4 : 0;
    if (!n || s.size() - at < n) return 0;
    const unsigned b = byte(at + 1);
    if (b < (a == 0xe0 ? 0xa0u : a == 0xf0 ? 0x90u : 0x80u) || b > (a == 0xed ? 0x9fu : a == 0xf4 ? 0x8fu : 0xbfu)) return 0;
    for (std::size_t i = 2; i < n; ++i)
        if ((byte(at + i) & 0xc0) != 0x80) return 0;
    return n;
}
// Windows-1252 0x80..0x9F; 0 marks the five undefined bytes.
constexpr std::array<char16_t, 32> cp1252 = {
    0x20ac, 0, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017d, 0,
    0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0, 0x017e, 0x0178};

enum class Charset { undeclared, ascii, utf8, latin1, latin9, windows1252, utf16, utf16le, utf16be, asciiCompatible, other };
std::string Label(std::string_view raw) {
    raw = Trim(raw);
    while (!raw.empty() && (raw.front() == '"' || raw.front() == '\'')) raw.remove_prefix(1);
    std::string out;
    for (const char c : raw.substr(0, 64)) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == ':' || c == '+')) break;
        out.push_back(c == '_' ? '-' : Lower(c));
    }
    return out;
}
Charset Find(const std::string& label) {
    static const std::map<std::string, Charset, std::less<>> names = {
        {"", Charset::undeclared}, {"unknown-8bit", Charset::undeclared}, {"x-unknown", Charset::undeclared}, {"unknown", Charset::undeclared},
        {"us-ascii", Charset::ascii}, {"ascii", Charset::ascii}, {"ansi-x3.4-1968", Charset::ascii}, {"iso646-us", Charset::ascii}, {"iso-ir-6", Charset::ascii}, {"us", Charset::ascii}, {"cp367", Charset::ascii}, {"646", Charset::ascii},
        {"utf-8", Charset::utf8}, {"utf8", Charset::utf8}, {"unicode-1-1-utf-8", Charset::utf8}, {"cp65001", Charset::utf8},
        {"iso-8859-1", Charset::latin1}, {"iso8859-1", Charset::latin1}, {"iso88591", Charset::latin1}, {"iso-8859-1:1987", Charset::latin1}, {"latin1", Charset::latin1}, {"latin-1", Charset::latin1}, {"l1", Charset::latin1}, {"cp819", Charset::latin1}, {"ibm819", Charset::latin1},
        {"iso-8859-15", Charset::latin9}, {"iso8859-15", Charset::latin9}, {"iso885915", Charset::latin9}, {"latin9", Charset::latin9}, {"latin-9", Charset::latin9}, {"l9", Charset::latin9},
        {"windows-1252", Charset::windows1252}, {"cp1252", Charset::windows1252}, {"cp-1252", Charset::windows1252}, {"x-cp1252", Charset::windows1252}, {"win-1252", Charset::windows1252}, {"ansi", Charset::windows1252},
        {"utf-16", Charset::utf16}, {"utf16", Charset::utf16}, {"utf-16le", Charset::utf16le}, {"utf16le", Charset::utf16le}, {"utf-16be", Charset::utf16be}, {"utf16be", Charset::utf16be}};
    const auto it = names.find(label);
    if (it != names.end()) return it->second;
    // Stateless supersets of ASCII: 7-bit text in them is exactly ASCII, so it needs no table.
    for (const std::string_view prefix : {"iso-8859-", "iso8859-", "windows-125", "windows-874", "cp125", "koi8-", "gb2312", "gbk", "gb18030", "big5",
                                          "euc-", "ks-c-5601", "tis-620", "macintosh", "x-mac-", "cp437", "cp850", "ibm437", "ibm850", "cp866", "ibm866"})
        if (label.starts_with(prefix)) return Charset::asciiCompatible;
    return Charset::other;
}
bool HasHighByte(std::string_view s) noexcept {
    return std::any_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; });
}
void DecodeUtf8(std::string_view s, Text& out) {
    if (s.starts_with("\xef\xbb\xbf")) s.remove_prefix(3);
    for (std::size_t at = 0; at < s.size();) {
        const auto n = Utf8Length(s, at);
        if (!n) {
            out.status = TextStatus::corrupt;
            AppendUtf8(out.text, replacement);
            ++at;
        } else {
            out.text.append(s.substr(at, n));
            at += n;
        }
    }
}
void DecodeSingleByte(std::string_view s, Charset charset, Text& out) {
    for (const char raw : s) {
        const auto c = static_cast<unsigned char>(raw);
        char32_t mapped = c;
        if (c >= 0x80 && c < 0xa0 && charset != Charset::latin9) {
            const char32_t windows = cp1252[c - 0x80u];
            if (charset == Charset::windows1252) {
                mapped = windows ? windows : replacement;
                if (!windows) out.status = TextStatus::corrupt;
            } else if (windows) { // "ISO-8859-1" mail with these bytes is Windows-1252
                mapped = windows;
                out.relabelled = true;
            }
        } else if (charset == Charset::latin9) {
            switch (c) {
                case 0xa4: mapped = 0x20ac; break;
                case 0xa6: mapped = 0x0160; break;
                case 0xa8: mapped = 0x0161; break;
                case 0xb4: mapped = 0x017d; break;
                case 0xb8: mapped = 0x017e; break;
                case 0xbc: mapped = 0x0152; break;
                case 0xbd: mapped = 0x0153; break;
                case 0xbe: mapped = 0x0178; break;
                default: break;
            }
        }
        AppendUtf8(out.text, mapped);
    }
}
void DecodeUtf16(std::string_view s, Charset charset, Text& out) {
    bool little = charset == Charset::utf16le;
    if (s.size() >= 2) {
        if (s[0] == '\xff' && s[1] == '\xfe' && charset != Charset::utf16be) { little = true; s.remove_prefix(2); }
        else if (s[0] == '\xfe' && s[1] == '\xff' && charset != Charset::utf16le) { little = false; s.remove_prefix(2); }
    }
    const auto unit = [&](std::size_t i) {
        const auto a = static_cast<unsigned char>(s[i]), b = static_cast<unsigned char>(s[i + 1]);
        return static_cast<char32_t>(little ? a | (b << 8) : (a << 8) | b);
    };
    std::size_t at = 0;
    for (; at + 1 < s.size(); at += 2) {
        char32_t c = unit(at);
        if (c >= 0xd800 && c < 0xe000) {
            const char32_t low = c < 0xdc00 && at + 3 < s.size() ? unit(at + 2) : 0;
            if (low >= 0xdc00 && low < 0xe000) {
                c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                at += 2;
            } else {
                c = replacement;
                out.status = TextStatus::corrupt;
            }
        }
        AppendUtf8(out.text, c);
    }
    if (at < s.size()) { out.status = TextStatus::corrupt; AppendUtf8(out.text, replacement); }
}
}
bool ValidUtf8(std::string_view s) noexcept {
    for (std::size_t at = 0; at < s.size();) {
        const auto n = Utf8Length(s, at);
        if (!n) return false;
        at += n;
    }
    return true;
}
std::string CharsetName(std::string_view label) { return Label(label); }

Text DecodeCharset(std::string_view bytes, std::string_view rawLabel, bool lossy) {
    Text out;
    auto charset = Find(Label(rawLabel));
    if (charset == Charset::undeclared || charset == Charset::ascii) {
        if (HasHighByte(bytes)) {
            out.guessed = true;
            charset = ValidUtf8(bytes) ? Charset::utf8 : Charset::windows1252;
        } else charset = Charset::utf8;
    }
    if (charset == Charset::asciiCompatible) charset = HasHighByte(bytes) ? Charset::other : Charset::utf8;
    switch (charset) {
        case Charset::utf8: DecodeUtf8(bytes, out); break;
        case Charset::latin1: case Charset::latin9: case Charset::windows1252: DecodeSingleByte(bytes, charset, out); break;
        case Charset::utf16: case Charset::utf16le: case Charset::utf16be: DecodeUtf16(bytes, charset, out); break;
        default:
            out.status = TextStatus::unsupported;
            if (lossy)
                for (const char c : bytes) AppendUtf8(out.text, static_cast<unsigned char>(c) < 0x80 ? static_cast<char32_t>(c) : replacement);
            break;
    }
    if (out.status != TextStatus::ok && !lossy) out.text.clear();
    return out;
}

std::string UnixLines(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\r') { out.push_back(s[i]); continue; }
        out.push_back('\n');
        if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
    }
    return out;
}
std::string CleanText(Context& context, std::string_view s) {
    auto text = UnixLines(s);
    std::size_t write = 0;
    std::uint64_t dropped = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == '\f' || c == '\v') { text[write++] = '\n'; continue; }
        if ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7f) { ++dropped; continue; }
        if (c == 0xc2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) < 0xa0) { ++dropped; ++i; continue; }
        text[write++] = text[i];
    }
    text.resize(write);
    context.count("control_characters_dropped", dropped);
    return text;
}

namespace {
struct Word { std::string_view charset, text; char encoding = 0; std::size_t end = 0; };
// Parses the encoded word at `at` ("=?charset?B|Q?text?="); end == 0 when there is none.
Word EncodedWord(std::string_view s, std::size_t at, bool& noMoreEnds) {
    Word word;
    const auto charsetEnd = s.substr(at + 2, 80).find('?');
    if (charsetEnd == std::string_view::npos || charsetEnd == 0) return word;
    const auto mark = at + 2 + charsetEnd;
    word.charset = s.substr(at + 2, charsetEnd);
    if (word.charset.find_first_of(" \t=") != std::string_view::npos) return word;
    if (mark + 2 >= s.size() || s[mark + 2] != '?') return word;
    word.encoding = Lower(s[mark + 1]);
    if (word.encoding != 'b' && word.encoding != 'q') return word;
    const auto end = s.find("?=", mark + 3);
    if (end == std::string_view::npos) { noMoreEnds = true; return word; }
    word.text = s.substr(mark + 3, end - mark - 3);
    word.charset = word.charset.substr(0, word.charset.find('*')); // RFC 2231 language suffix
    word.end = end + 2;
    return word;
}
bool WordBytes(const Word& word, std::string& out) {
    if (word.encoding == 'b') {
        auto decoded = DecodeBase64(word.text);
        if (decoded.dangling || decoded.ignored) return false;
        out = std::move(decoded.bytes);
        return true;
    }
    for (std::size_t i = 0; i < word.text.size(); ++i) {
        const char c = word.text[i];
        if (c == '=' && i + 2 < word.text.size() && Hex(word.text[i + 1]) >= 0 && Hex(word.text[i + 2]) >= 0) {
            out.push_back(static_cast<char>(Hex(word.text[i + 1]) * 16 + Hex(word.text[i + 2])));
            i += 2;
        } else out.push_back(c == '_' ? ' ' : c);
    }
    return true;
}
}
std::string DecodeHeader(Context& context, std::string_view raw, bool keepUndecodable) {
    std::string out, pending;      // pending: bytes of adjacent words sharing one charset
    std::string charset;
    std::size_t pendingFrom = 0, pendingTo = 0, words = 0;
    const auto literal = [&](std::string_view s) {
        auto text = DecodeCharset(s, {}, true); // undeclared bytes: UTF-8, else Windows-1252
        if (text.guessed) context.count("undeclared_8bit_header_text");
        if (text.status != TextStatus::ok) context.count("undefined_header_characters");
        out += text.text;
    };
    const auto flush = [&] {
        if (!words) return;
        auto text = DecodeCharset(pending, charset, false);
        if (text.status == TextStatus::unsupported && !keepUndecodable)
            context.defect("encoded_words_undecodable", "unsupported_charset",
                "A message header uses the charset '" + CharsetName(charset) + "', which is not supported (option lossy=true keeps the encoded text).");
        if (text.status != TextStatus::ok) {
            context.count("encoded_words_kept", words);
            out.append(raw.substr(pendingFrom, pendingTo - pendingFrom));
        } else out += text.text;
        if (text.relabelled) context.count("latin1_read_as_windows1252");
        pending.clear();
        words = 0;
    };
    std::size_t start = 0; // first byte not yet emitted
    bool noMoreEnds = false;
    for (std::size_t at = 0; at < raw.size() && !noMoreEnds;) {
        at = raw.find("=?", at);
        if (at == std::string_view::npos) break;
        const auto word = EncodedWord(raw, at, noMoreEnds);
        std::string bytes;
        if (!word.end) { at += 2; continue; }
        if (!WordBytes(word, bytes)) { context.count("encoded_words_kept"); at = word.end; continue; }
        const auto gap = raw.substr(start, at - start);
        const bool adjacent = words && Trim(gap).empty(); // white space between words is not text
        if (!adjacent) { flush(); literal(gap); }
        else if (!EqualsNoCase(charset, word.charset)) flush();
        if (!words) { charset = std::string(word.charset); pendingFrom = at; }
        pending += bytes;
        ++words;
        at = start = pendingTo = word.end;
    }
    flush();
    literal(raw.substr(start));
    auto clean = CleanText(context, out);
    for (auto& c : clean)
        if (c == '\n' || c == '\t') c = ' ';
    return std::string(Trim(clean));
}
} // namespace arken::fmt::eml::detail
