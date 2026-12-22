#include "content_line.hpp"
#include <algorithm>

namespace arken::fmt::vcard {
namespace {
constexpr char32_t cp1252High[32] = {
    0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
    0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178};

char UpperChar(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }
void AppendUtf8(std::string& out, char32_t c) {
    if (c < 0x80) out.push_back(static_cast<char>(c));
    else if (c < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (c >> 18)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
}
int Hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}
int Base64Digit(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}
bool DecodeBase64(std::string_view in, std::string& out) {
    std::uint32_t bits = 0;
    unsigned have = 0, digits = 0, padding = 0;
    for (const char c : in) {
        if (c == ' ' || c == '\t') continue;
        if (c == '=') { ++padding; continue; }
        const int digit = Base64Digit(c);
        if (digit < 0 || padding) return false;
        bits = (bits << 6) | static_cast<std::uint32_t>(digit);
        have += 6;
        digits = (digits + 1) & 3;
        if (have >= 8) {
            have -= 8;
            out.push_back(static_cast<char>((bits >> have) & 0xFF));
            bits &= (1u << have) - 1;
        }
    }
    return digits != 1 && padding <= 2;
}
bool NameChar(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}
// The header of a line (before the first unquoted colon) names quoted-printable.
bool IsQuotedPrintable(std::string_view line) {
    bool quoted = false;
    std::size_t end = 0;
    while (end < line.size() && (quoted || line[end] != ':')) {
        if (line[end] == '"') quoted = !quoted;
        ++end;
    }
    if (end == line.size()) return false;
    const auto header = line.substr(0, end);
    constexpr std::string_view token = "QUOTED-PRINTABLE";
    for (std::size_t at = header.find(';'); at != std::string_view::npos; at = header.find_first_of(";=,", at + 1)) {
        const auto rest = header.substr(at + 1);
        if (StartsNoCase(rest, token)) return true;
    }
    return false;
}
bool HeaderIsBase64(std::string_view line) {
    const auto header = line.substr(0, line.find(':'));
    if (header.size() == line.size()) return false;
    for (std::size_t at = header.find(';'); at != std::string_view::npos; at = header.find(';', at + 1)) {
        const auto rest = header.substr(at + 1);
        const auto parameter = Trim(rest.substr(0, rest.find(';')));
        if (EqualsNoCase(parameter, "BASE64") || EqualsNoCase(parameter, "ENCODING=BASE64") || EqualsNoCase(parameter, "ENCODING=B"))
            return true;
    }
    return false;
}
}

void Fail(std::string code, std::string message) { throw Stop{{std::move(code), std::move(message)}}; }

std::string Upper(std::string_view in) {
    std::string out(in);
    for (auto& c : out) c = UpperChar(c);
    return out;
}
std::string Lower(std::string_view in) {
    std::string out(in);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}
bool EqualsNoCase(std::string_view a, std::string_view b) { return a.size() == b.size() && StartsNoCase(a, b); }
bool StartsNoCase(std::string_view text, std::string_view prefix) {
    if (text.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i)
        if (UpperChar(text[i]) != UpperChar(prefix[i])) return false;
    return true;
}
std::string_view Trim(std::string_view s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    return s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}
bool IsAscii(std::string_view s) {
    return std::none_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; });
}
bool ValidUtf8(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto at = [&](std::size_t k) { return k < s.size() ? static_cast<unsigned char>(s[k]) : 0u; };
        const unsigned a = at(i);
        if (a < 0x80) { ++i; continue; }
        const unsigned b = at(i + 1), c = at(i + 2), d = at(i + 3);
        const auto tail = [](unsigned x) { return (x & 0xC0) == 0x80; };
        if (a >= 0xC2 && a <= 0xDF && tail(b)) i += 2;
        else if (a >= 0xE0 && a <= 0xEF && tail(b) && tail(c) && !(a == 0xE0 && b < 0xA0) && !(a == 0xED && b >= 0xA0)) i += 3;
        else if (a >= 0xF0 && a <= 0xF4 && tail(b) && tail(c) && tail(d) && !(a == 0xF0 && b < 0x90) && !(a == 0xF4 && b >= 0x90)) i += 4;
        else return false;
    }
    return true;
}
bool ToUtf8(std::string_view bytes, Charset charset, std::string& out) {
    out.clear();
    out.reserve(bytes.size() + bytes.size() / 4);
    for (const char raw : bytes) {
        const auto c = static_cast<unsigned char>(raw);
        char32_t code = c;
        if (charset == Charset::windows1252 && c >= 0x80 && c < 0xA0) {
            code = cp1252High[c - 0x80];
            if (!code) return false;
        }
        AppendUtf8(out, code);
    }
    return true;
}

void Counts::add(std::string_view name, std::uint64_t by) {
    if (!by) return;
    for (auto& [key, count] : counters_)
        if (key == name) { count += by; return; }
    counters_.emplace_back(std::string(name), by);
}
void Counts::name(std::string_view entry, std::string_view value) {
    auto it = names_.find(entry);
    if (it == names_.end()) it = names_.emplace(std::string(entry), std::set<std::string>{}).first;
    if (it->second.size() >= 64) return;
    // Names can come straight from the source: the report holds printable ASCII only.
    std::string shown(value.substr(0, 64));
    for (auto& c : shown)
        if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) >= 0x7F) c = '?';
    it->second.insert(std::move(shown));
}
void Counts::dropped(std::string_view property) {
    add("properties_dropped");
    name("dropped_property", property);
}
void Counts::append(registry::Report& report) const {
    for (const auto& [key, count] : counters_) report.emplace_back(key, std::to_string(count));
    for (const auto& [key, values] : names_)
        for (const auto& value : values) report.emplace_back(key, value);
}

const Parameter* Line::find(std::string_view upper) const {
    for (const auto& parameter : parameters)
        if (parameter.name == upper) return &parameter;
    return nullptr;
}

LineReader::LineReader(registry::Bytes source, ReadContext& context, const registry::Limits& limits) : context_(context) {
    if (source.size() > limits.maximumSourceBytes) Fail("source_limit", "The file is larger than this conversion admits.");
    rest_ = std::string_view(reinterpret_cast<const char*>(source.data()), source.size());
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(rest_[i]); };
    if (rest_.size() >= 3 && byte(0) == 0xEF && byte(1) == 0xBB && byte(2) == 0xBF) rest_.remove_prefix(3);
    else if (rest_.size() >= 2 && ((byte(0) == 0xFF && byte(1) == 0xFE) || (byte(0) == 0xFE && byte(1) == 0xFF))) {
        const bool little = byte(0) == 0xFF;
        if (rest_.size() % 2) Fail("truncated", "The UTF-16 file ends in the middle of a character.");
        if (rest_.size() / 2 * 3 > limits.maximumModelBytes) Fail("model_limit", "The file needs more memory than this conversion admits.");
        const auto unit = [&](std::size_t i) { return static_cast<char32_t>(little ? byte(i) | (byte(i + 1) << 8) : (byte(i) << 8) | byte(i + 1)); };
        owned_.reserve(rest_.size());
        for (std::size_t i = 2; i < rest_.size(); i += 2) {
            char32_t c = unit(i);
            if (c >= 0xD800 && c < 0xDC00 && i + 2 < rest_.size()) {
                const char32_t low = unit(i + 2);
                if (low < 0xDC00 || low > 0xDFFF) Fail("invalid_utf16", "The UTF-16 text contains an unpaired surrogate.");
                c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            } else if (c >= 0xD800 && c < 0xE000) Fail("invalid_utf16", "The UTF-16 text contains an unpaired surrogate.");
            AppendUtf8(owned_, c);
        }
        rest_ = owned_;
        context_.transcoded = true;
        context_.counts.add("utf16_source");
    }
}
bool LineReader::peek(std::string_view& line) {
    if (rest_.empty()) return false;
    line = rest_.substr(0, rest_.find_first_of("\r\n"));
    return true;
}
bool LineReader::physical(std::string_view& line) {
    if (!peek(line)) return false;
    std::size_t used = line.size();
    // CRLF, LF, CR, and the doubled CR CR LF some mail gateways leave behind.
    while (used < rest_.size() && rest_[used] == '\r') {
        ++used;
        if (used < rest_.size() && rest_[used] == '\r' && used + 1 < rest_.size() && rest_[used + 1] == '\n') continue;
        break;
    }
    if (used < rest_.size() && rest_[used] == '\n') ++used;
    rest_.remove_prefix(used);
    return true;
}
bool LineReader::next(std::string& logical) {
    std::string_view line;
    do {
        if (!physical(line)) return false;
    } while (Trim(line).empty());
    logical.assign(line);
    bool folded = false;
    const auto unfold = [&](bool softBreaks) {
        while (peek(line)) {
            // A quoted-printable soft break: the next line continues as it is, a leading blank is content.
            if (softBreaks && !logical.empty() && logical.back() == '=') {
                logical.pop_back();
                logical.append(line);
            } else if (!line.empty() && (line[0] == ' ' || line[0] == '\t')) {
                logical.append(line.substr(1));
                folded = true;
            } else break;
            (void)physical(line);
        }
    };
    const bool quotedPrintable = IsQuotedPrintable(logical);
    unfold(quotedPrintable);
    if (!quotedPrintable && !logical.empty() && logical.back() == '=' && IsQuotedPrintable(logical)) unfold(true); // the header itself was folded
    else if (HeaderIsBase64(logical)) {
        // vCard 2.1 writers that wrap base64 without indenting end it with a blank line.
        while (peek(line) && !line.empty() && line.find(':') == std::string_view::npos) {
            logical.append(Trim(line));
            (void)physical(line);
        }
    }
    if (folded) context_.counts.add("folded_lines_joined");
    return true;
}

bool ParseLine(std::string_view s, Line& out) {
    out.group.clear();
    out.parameters.clear();
    std::size_t at = 0;
    while (at < s.size() && (s[at] == ' ' || s[at] == '\t')) ++at;
    std::size_t start = at;
    while (at < s.size() && (NameChar(s[at]) || s[at] == '.')) {
        if (s[at] == '.') {
            if (at == start) return false;
            out.group = Lower(s.substr(start, at - start));
            start = at + 1;
        }
        ++at;
    }
    if (at == start) return false;
    out.name = Upper(s.substr(start, at - start));
    std::size_t values = 0;
    while (at < s.size() && (s[at] == ' ' || s[at] == '\t')) ++at;
    while (at < s.size() && s[at] == ';') {
        ++at;
        while (at < s.size() && (s[at] == ' ' || s[at] == '\t')) ++at;
        if (at < s.size() && (s[at] == ';' || s[at] == ':')) continue; // empty parameter
        if (out.parameters.size() == maximumParameters) Fail("parameter_limit", "A property has more parameters than this conversion admits.");
        const auto stop = s.find_first_of("=;:,\"", at);
        if (stop == std::string_view::npos) return false;
        Parameter parameter;
        if (s[stop] != '=') { // vCard 2.1 shorthand: TEL;HOME;VOICE:
            if (s[stop] == '"') return false;
            const auto bare = Trim(s.substr(at, stop - at));
            const bool encoding = EqualsNoCase(bare, "QUOTED-PRINTABLE") || EqualsNoCase(bare, "BASE64") || EqualsNoCase(bare, "8BIT") || EqualsNoCase(bare, "7BIT");
            const bool location = EqualsNoCase(bare, "INLINE") || EqualsNoCase(bare, "CONTENT-ID") || EqualsNoCase(bare, "CID");
            parameter.name = encoding ? "ENCODING" : location ? "VALUE" : "TYPE";
            at = stop;
            parameter.values.emplace_back(bare);
            while (at < s.size() && s[at] == ',') {
                const auto end = s.find_first_of(",;:", at + 1);
                if (end == std::string_view::npos || ++values > maximumParameterValues) return false;
                parameter.values.emplace_back(Trim(s.substr(at + 1, end - at - 1)));
                at = end;
            }
        } else {
            parameter.name = Upper(Trim(s.substr(at, stop - at)));
            if (parameter.name.empty()) return false;
            at = stop;
            do { // at '=' or ','
                ++at;
                if (++values > maximumParameterValues) Fail("parameter_limit", "A property has more parameter values than this conversion admits.");
                std::string value;
                while (at < s.size() && s[at] != ',' && s[at] != ';' && s[at] != ':') {
                    if (s[at] == '"') {
                        const auto close = s.find('"', at + 1);
                        if (close == std::string_view::npos) return false;
                        value.append(s.substr(at + 1, close - at - 1));
                        at = close + 1;
                    } else if (s[at] == '\\' && at + 1 < s.size() && (s[at + 1] == ';' || s[at + 1] == ',')) {
                        value.push_back(s[at + 1]);
                        at += 2;
                    } else value.push_back(s[at++]);
                }
                parameter.values.push_back(std::move(value));
            } while (at < s.size() && s[at] == ',');
        }
        out.parameters.push_back(std::move(parameter));
    }
    if (at >= s.size() || s[at] != ':') return false;
    out.value.assign(s.substr(at + 1));
    return true;
}
bool IsBase64(const Line& line) {
    const auto* encoding = line.find("ENCODING");
    return encoding && !encoding->values.empty() && (EqualsNoCase(encoding->values[0], "BASE64") || EqualsNoCase(encoding->values[0], "B"));
}
namespace {
// Lenient reading only: every byte outside a valid sequence becomes U+FFFD.
std::string Repaired(std::string_view bytes, ReadContext& context) {
    context.counts.add("invalid_utf8_values_repaired");
    std::string out;
    for (std::size_t i = 0; i < bytes.size();) {
        std::size_t length = 1;
        while (length < 4 && i + length <= bytes.size() && !ValidUtf8(bytes.substr(i, length))) ++length;
        if (length == 4 && !ValidUtf8(bytes.substr(i, 4))) length = 0;
        if (length && i + length <= bytes.size()) {
            out.append(bytes.substr(i, length));
            i += length;
        } else {
            out += "\xEF\xBF\xBD";
            ++i;
        }
    }
    return out;
}
// Bytes without a usable charset declaration.
std::string Undeclared(std::string_view bytes, ReadContext& context) {
    if (IsAscii(bytes)) return std::string(bytes);
    std::string out;
    if (context.transcoded) return std::string(bytes);
    switch (context.options.charset) {
        case Charset::latin1: case Charset::windows1252:
            if (!ToUtf8(bytes, context.options.charset, out)) Fail("invalid_charset_data", "A value contains bytes that Windows-1252 does not define.");
            context.counts.add("charset_converted_values");
            return out;
        case Charset::automatic: case Charset::utf8: break;
    }
    if (ValidUtf8(bytes)) return std::string(bytes);
    if (context.options.charset == Charset::automatic && context.assumeWindows && ToUtf8(bytes, Charset::windows1252, out)) {
        context.counts.add("windows_1252_assumed_values");
        return out;
    }
    if (context.options.lenient) return Repaired(bytes, context);
    Fail("invalid_utf8", "The file is not valid UTF-8; set source_charset when it uses ISO-8859-1 or Windows-1252.");
}
// Line ends become \n. Other control characters have no place in contact or calendar text.
std::string Clean(std::string text, ReadContext& context) {
    std::size_t to = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
            text[to++] = '\n';
        } else if ((static_cast<unsigned char>(c) < 0x20 && c != '\n' && c != '\t') || c == 0x7F) {
            context.counts.add("control_characters_removed");
        } else text[to++] = c;
    }
    text.resize(to);
    return text;
}
}
std::string DecodedValue(const Line& line, ReadContext& context) {
    std::string bytes;
    bool encoded = false;
    if (const auto* encoding = line.find("ENCODING"); encoding && !encoding->values.empty()) {
        const auto& name = encoding->values[0];
        if (EqualsNoCase(name, "QUOTED-PRINTABLE") || EqualsNoCase(name, "Q")) {
            encoded = true;
            bytes.reserve(line.value.size());
            for (std::size_t i = 0; i < line.value.size(); ++i) {
                if (line.value[i] != '=') { bytes.push_back(line.value[i]); continue; }
                const int high = i + 2 < line.value.size() ? Hex(line.value[i + 1]) : -1;
                const int low = i + 2 < line.value.size() ? Hex(line.value[i + 2]) : -1;
                if (high < 0 || low < 0) {
                    if (i + 1 == line.value.size()) break; // soft break before the end of the file
                    if (!context.options.lenient) Fail("invalid_quoted_printable", "A quoted-printable value contains an invalid escape.");
                    context.counts.add("malformed_values_kept");
                    bytes.push_back('=');
                    continue;
                }
                bytes.push_back(static_cast<char>(high * 16 + low));
                i += 2;
            }
        } else if (IsBase64(line)) {
            encoded = true;
            if (!DecodeBase64(line.value, bytes)) Fail("invalid_base64", "A base64 text value is malformed.");
        } else if (!EqualsNoCase(name, "8BIT") && !EqualsNoCase(name, "7BIT"))
            Fail("unsupported_encoding", "A value uses a transfer encoding other than quoted-printable, base64, 7bit or 8bit.");
    }
    const std::string_view raw = encoded ? std::string_view(bytes) : std::string_view(line.value);
    const auto* charset = line.find("CHARSET");
    if (charset && !charset->values.empty() && !IsAscii(raw) && (encoded || !context.transcoded)) {
        const auto name = Upper(Trim(charset->values[0]));
        if (name == "UTF-8" || name == "UTF8") {
            if (!ValidUtf8(raw)) {
                if (!context.options.lenient) Fail("invalid_utf8", "A value declared as UTF-8 is not valid UTF-8; set lenient to replace the damaged characters.");
                return Clean(Repaired(raw, context), context);
            }
        } else {
            const bool latin = name == "ISO-8859-1" || name == "ISO8859-1" || name == "ISO_8859-1" || name == "LATIN1" || name == "LATIN-1";
            const bool windows = name == "WINDOWS-1252" || name == "CP1252" || name == "CP-1252";
            if (!latin && !windows) Fail("unsupported_charset", "A value uses a character set other than UTF-8, ISO-8859-1 or Windows-1252.");
            std::string converted;
            if (!ToUtf8(raw, latin ? Charset::latin1 : Charset::windows1252, converted))
                Fail("invalid_charset_data", "A value contains bytes that Windows-1252 does not define.");
            context.counts.add("charset_converted_values");
            return Clean(std::move(converted), context);
        }
        return Clean(std::string(raw), context);
    }
    if (encoded && context.transcoded && !ValidUtf8(raw)) Fail("invalid_utf8", "An encoded value is not valid UTF-8.");
    return Clean(Undeclared(raw, context), context);
}
std::string ParameterText(std::string_view raw, ReadContext& context) {
    auto text = Clean(Undeclared(raw, context), context);
    if (!context.caret || text.find('^') == std::string::npos) return text;
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char next = i + 1 < text.size() ? text[i + 1] : '\0';
        if (text[i] == '^' && (next == '^' || next == 'n' || next == '\'')) {
            out.push_back(next == 'n' ? '\n' : next == '^' ? '^' : '"');
            ++i;
        } else out.push_back(text[i]);
    }
    return out;
}

std::string Unescape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char next = s[i + 1];
            if (next == 'n' || next == 'N') { out.push_back('\n'); ++i; continue; }
            if (next == ',' || next == ';' || next == ':' || next == '\\' || next == '"') { out.push_back(next); ++i; continue; }
        }
        out.push_back(s[i]);
    }
    return out;
}
std::string UnescapeUri(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size() && (s[i + 1] == ',' || s[i + 1] == ';' || s[i + 1] == ':')) ++i;
        out.push_back(s[i]);
    }
    return std::string(Trim(out));
}
std::vector<std::string_view> SplitEscaped(std::string_view s, char separator) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\') { ++i; continue; }
        if (s[i] != separator) continue;
        parts.push_back(s.substr(start, i - start));
        start = i + 1;
        if (parts.size() > maximumPropertiesPerEntry) Fail("value_limit", "A property value has more parts than this conversion admits.");
    }
    parts.push_back(s.substr(start));
    return parts;
}
std::string Escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '\n' || c == '\r') {
            if (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n') ++i;
            out += "\\n";
        } else {
            if (c == '\\' || c == ',' || c == ';') out.push_back('\\');
            out.push_back(c);
        }
    }
    return out;
}

void LineWriter::parameter(std::string_view name, const std::vector<std::string>& values, bool caret, Counts& counts) {
    line_.push_back(';');
    line_ += name;
    line_.push_back('=');
    bool first = true;
    for (const auto& value : values) {
        if (!first) line_.push_back(',');
        first = false;
        const bool quote = value.empty() || value.find_first_of(":;, \t\n\r'") != std::string::npos || !IsAscii(value);
        if (quote) line_.push_back('"');
        for (std::size_t i = 0; i < value.size(); ++i) {
            const char c = value[i];
            const bool newline = c == '\n' || c == '\r';
            if (c == '\r' && i + 1 < value.size() && value[i + 1] == '\n') continue;
            if (caret && c == '^') line_ += "^^";
            else if (caret && c == '"') line_ += "^'";
            else if (caret && newline) line_ += "^n";
            else if (c == '"' || newline) {
                line_.push_back(newline ? ' ' : '\'');
                counts.add("parameter_characters_replaced");
            } else line_.push_back(c);
        }
        if (quote) line_.push_back('"');
    }
}
void LineWriter::end(std::string_view value) {
    line_.push_back(':');
    line_ += value;
    if (!ValidUtf8(line_)) Fail("invalid_utf8", "The data contains text that is not valid UTF-8.");
    for (const char c : line_)
        if ((static_cast<unsigned char>(c) < 0x20 && c != '\t') || c == 0x7F)
            Fail("unrepresentable_text", "The data contains control characters that contact and calendar files cannot hold.");
    if (line_.size() + line_.size() / 70 * 3 + 8 > maximum_ || out_.size() > maximum_ - (line_.size() + line_.size() / 70 * 3 + 8))
        Fail("output_limit", "The converted file is larger than this conversion admits.");
    std::size_t at = 0, room = 75;
    while (line_.size() - at > room) {
        std::size_t cut = at + room;
        while ((static_cast<unsigned char>(line_[cut]) & 0xC0) == 0x80) --cut;
        out_.append(line_, at, cut - at);
        out_ += "\r\n ";
        at = cut;
        room = 74;
    }
    out_.append(line_, at);
    out_ += "\r\n";
    line_.clear();
}
} // namespace arken::fmt::vcard
