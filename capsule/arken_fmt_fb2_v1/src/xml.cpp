#include "xml.hpp"
#include <algorithm>
#include <iterator>

namespace arken::fmt::fb2::detail {
namespace {
#include "tables.inc"

struct CodePage {
    std::string_view name;
    const char16_t* upper;
};
constexpr CodePage codePages[] = {
    {"windows-1250", windows1250}, {"windows-1251", windows1251}, {"windows-1252", windows1252},
    {"windows-1253", windows1253}, {"windows-1254", windows1254}, {"windows-1257", windows1257},
    {"koi8-r", koi8r}, {"koi8-u", koi8u}, {"iso-8859-2", iso88592}, {"iso-8859-5", iso88595},
    {"iso-8859-15", iso885915}, {"ibm866", ibm866},
};
struct Alias {
    std::string_view alias, name;
};
constexpr Alias aliases[] = {
    {"cp1250", "windows-1250"}, {"cp1251", "windows-1251"}, {"cp-1251", "windows-1251"}, {"win-1251", "windows-1251"},
    {"windows1251", "windows-1251"}, {"x-cp1251", "windows-1251"}, {"cp1252", "windows-1252"},
    {"iso-8859-1", "windows-1252"}, {"iso8859-1", "windows-1252"}, {"latin1", "windows-1252"}, {"latin-1", "windows-1252"},
    {"cp1253", "windows-1253"}, {"cp1254", "windows-1254"}, {"iso-8859-9", "windows-1254"}, {"cp1257", "windows-1257"},
    {"koi8r", "koi8-r"}, {"koi8u", "koi8-u"}, {"cp866", "ibm866"}, {"dos-866", "ibm866"},
};
std::string Lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}
bool Digit(char c) { return c >= '0' && c <= '9'; }
bool NameStart(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' || static_cast<unsigned char>(c) >= 0x80;
}
bool NameCharacter(char c) { return NameStart(c) || Digit(c) || c == '-' || c == '.'; }

// The encoding pseudo-attribute of an XML declaration at the start of ASCII-compatible text; empty without one.
std::string DeclaredEncoding(std::string_view text) {
    if (!text.starts_with("<?xml") || text.size() < 6 || !Space(text[5])) return {};
    const auto end = text.substr(0, 1024).find("?>");
    if (end == std::string_view::npos) return {};
    const auto declaration = text.substr(5, end - 5);
    auto at = declaration.find("encoding");
    if (at == std::string_view::npos) return {};
    at += 8;
    while (at < declaration.size() && Space(declaration[at])) ++at;
    if (at >= declaration.size() || declaration[at] != '=') return {};
    ++at;
    while (at < declaration.size() && Space(declaration[at])) ++at;
    if (at >= declaration.size() || (declaration[at] != '"' && declaration[at] != '\'')) return {};
    const auto close = declaration.find(declaration[at], at + 1);
    if (close == std::string_view::npos) return {};
    return Lower(declaration.substr(at + 1, close - at - 1));
}
// Multi-byte characters of well-formed UTF-8; nullopt when it is not.
std::optional<std::uint64_t> CountUtf8(std::string_view text) {
    std::uint64_t count = 0;
    for (std::size_t at = 0; at < text.size();) {
        if (static_cast<unsigned char>(text[at]) < 0x80) {
            ++at;
            continue;
        }
        char32_t c = 0;
        if (!NextUtf8(text, at, c)) return std::nullopt;
        ++count;
    }
    return count;
}
void RequireXmlCharacters(std::string_view text) {
    for (std::size_t at = 0; at < text.size();) {
        const auto byte = static_cast<unsigned char>(text[at]);
        if (byte >= 0x20 && byte < 0x80) {
            ++at;
            continue;
        }
        char32_t c = 0;
        if (!NextUtf8(text, at, c)) throw Fail{Error::invalid_encoding};
        if (!XmlCharacter(c)) throw Fail{Error::invalid_character};
    }
}
// CRLF and CR become LF, in place.
void NormalizeLines(std::string& text) {
    if (text.find('\r') == std::string::npos) return;
    std::size_t out = 0;
    for (std::size_t in = 0; in < text.size(); ++in) {
        if (text[in] == '\r') {
            if (in + 1 < text.size() && text[in + 1] == '\n') ++in;
            text[out++] = '\n';
        } else {
            text[out++] = text[in];
        }
    }
    text.resize(out);
}
std::string DecodeUtf16(std::span<const std::byte> source, bool bigEndian) {
    if (source.size() % 2) throw Fail{Error::invalid_encoding};
    std::string out;
    out.reserve(source.size());
    const auto unit = [&](std::size_t at) {
        const auto a = std::to_integer<unsigned>(source[at]), b = std::to_integer<unsigned>(source[at + 1]);
        return static_cast<char32_t>(bigEndian ? a << 8 | b : b << 8 | a);
    };
    for (std::size_t at = 0; at < source.size(); at += 2) {
        auto c = unit(at);
        if (c >= 0xdc00 && c < 0xe000) throw Fail{Error::invalid_encoding};
        if (c >= 0xd800 && c < 0xdc00) {
            if (source.size() - at < 4) throw Fail{Error::invalid_encoding};
            const auto low = unit(at + 2);
            if (low < 0xdc00 || low >= 0xe000) throw Fail{Error::invalid_encoding};
            c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
            at += 2;
        }
        AppendUtf8(out, c);
    }
    return out;
}

class Reader {
public:
    Reader(std::string_view text, const Limits& limits, Handler& handler) : text_(text), limits_(limits), handler_(handler) {}
    std::uint64_t Run() {
        SkipSpace(); // a blank line before the declaration is common and harmless
        if (Rest().starts_with("<?xml") && at_ + 5 < text_.size() && Space(text_[at_ + 5])) Declaration();
        while (at_ < text_.size()) {
            if (text_[at_] == '<') {
                Markup();
            } else if (open_.empty()) {
                if (!Space(text_[at_])) throw Fail{Error::malformed_xml};
                ++at_;
            } else {
                CharacterData();
            }
        }
        if (!open_.empty()) throw Fail{Error::truncated};
        if (!root_) throw Fail{Error::malformed_xml};
        return named_;
    }

private:
    [[nodiscard]] std::string_view Rest() const { return text_.substr(at_); }
    void SkipSpace() {
        while (at_ < text_.size() && Space(text_[at_])) ++at_;
    }
    char Peek() const {
        if (at_ >= text_.size()) throw Fail{Error::truncated};
        return text_[at_];
    }
    void Expect(char c) {
        if (Peek() != c) throw Fail{Error::malformed_xml};
        ++at_;
    }
    std::string_view Name() {
        if (!NameStart(Peek())) throw Fail{Error::malformed_xml};
        const auto start = at_;
        while (at_ < text_.size() && NameCharacter(text_[at_])) ++at_;
        return text_.substr(start, at_ - start);
    }
    static std::string_view Local(std::string_view name) {
        const auto colon = name.rfind(':');
        if (colon == std::string_view::npos) return name;
        if (colon + 1 == name.size()) throw Fail{Error::malformed_xml};
        return name.substr(colon + 1);
    }
    // Everything up to `end`, which is consumed.
    std::string_view Until(std::string_view end) {
        const auto found = text_.find(end, at_);
        if (found == std::string_view::npos) throw Fail{Error::truncated};
        const auto body = text_.substr(at_, found - at_);
        at_ = found + end.size();
        return body;
    }
    // version, then optionally encoding and standalone; the encoding was already applied.
    void Declaration() {
        at_ += 5;
        constexpr std::string_view names[] = {"version", "encoding", "standalone"};
        std::size_t next = 0;
        for (;;) {
            const auto before = at_;
            SkipSpace();
            if (Rest().starts_with("?>")) break;
            if (before == at_) throw Fail{Error::malformed_xml};
            const auto name = Name();
            while (next < std::size(names) && names[next] != name) {
                if (!next) throw Fail{Error::malformed_xml};
                ++next;
            }
            if (next++ >= std::size(names)) throw Fail{Error::malformed_xml};
            SkipSpace();
            Expect('=');
            SkipSpace();
            const auto quote = Peek();
            if (quote != '"' && quote != '\'') throw Fail{Error::malformed_xml};
            ++at_;
            const auto value = Until(std::string_view(&quote, 1));
            if (name == "version" && value != "1.0" && value != "1.1") throw Fail{Error::malformed_xml};
            if (value.find_first_of("<>&") != std::string_view::npos) throw Fail{Error::malformed_xml};
        }
        if (!next) throw Fail{Error::malformed_xml};
        at_ += 2;
    }
    void Markup() {
        const auto rest = Rest();
        if (rest.starts_with("<!--")) {
            at_ += 4;
            (void)Until("--");
            Expect('>');
        } else if (rest.starts_with("<![CDATA[")) {
            if (open_.empty()) throw Fail{Error::malformed_xml};
            at_ += 9;
            const auto body = Until("]]>");
            if (!body.empty()) handler_.Text(body);
        } else if (rest.starts_with("<!DOCTYPE")) {
            throw Fail{Error::doctype_rejected};
        } else if (rest.starts_with("<?")) {
            at_ += 2;
            if (Lower(Name()) == "xml") throw Fail{Error::malformed_xml};
            if (!Rest().starts_with("?>") && !Space(Peek())) throw Fail{Error::malformed_xml};
            (void)Until("?>");
        } else if (rest.starts_with("</")) {
            at_ += 2;
            const auto name = Name();
            SkipSpace();
            Expect('>');
            if (open_.empty() || open_.back() != name) throw Fail{Error::malformed_xml};
            open_.pop_back();
            handler_.End();
        } else if (rest.size() < 9 && (std::string_view("<![CDATA[").starts_with(rest) || std::string_view("<!DOCTYPE").starts_with(rest))) {
            throw Fail{Error::truncated};
        } else {
            Element();
        }
    }
    void Element() {
        ++at_;
        const auto name = Name();
        if (open_.empty() && root_) throw Fail{Error::malformed_xml}; // a second root
        root_ = true;
        attributes_.clear();
        for (;;) {
            const auto before = at_;
            SkipSpace();
            const auto c = Peek();
            if (c == '>' || c == '/') break;
            if (before == at_) throw Fail{Error::malformed_xml};
            if (attributes_.size() >= limits_.maximumAttributes) throw Fail{Error::attribute_limit};
            Attribute attribute;
            attribute.name = Name();
            attribute.local = Local(attribute.name);
            for (const auto& other : attributes_)
                if (other.name == attribute.name) throw Fail{Error::malformed_xml};
            SkipSpace();
            Expect('=');
            SkipSpace();
            AttributeValue(attribute.value);
            attributes_.push_back(std::move(attribute));
        }
        const bool empty = text_[at_] == '/';
        if (empty) ++at_;
        Expect('>');
        if (open_.size() >= limits_.maximumDepth) throw Fail{Error::depth_limit};
        handler_.Start(Local(name), attributes_);
        if (empty)
            handler_.End();
        else
            open_.push_back(name);
    }
    void AttributeValue(std::string& value) {
        const auto quote = Peek();
        if (quote != '"' && quote != '\'') throw Fail{Error::malformed_xml};
        ++at_;
        for (;;) {
            const auto c = Peek();
            if (c == quote) break;
            if (c == '<') throw Fail{Error::malformed_xml};
            if (c == '&') {
                Reference(value);
            } else {
                value.push_back(Space(c) ? ' ' : c);
                ++at_;
            }
        }
        ++at_;
    }
    void Reference(std::string& out) {
        ++at_;
        const auto end = Rest().substr(0, 34).find(';');
        if (end == std::string_view::npos) throw Fail{text_.size() - at_ < 34 ? Error::truncated : Error::malformed_xml};
        const auto body = Rest().substr(0, end);
        at_ += end + 1;
        if (body.starts_with('#')) {
            const bool hex = body.size() > 1 && body[1] == 'x';
            const auto digits = body.substr(hex ? 2 : 1);
            if (digits.empty()) throw Fail{Error::malformed_xml};
            char32_t value = 0;
            for (const auto c : digits) {
                char32_t digit = 0;
                if (Digit(c)) digit = static_cast<char32_t>(c - '0');
                else if (hex && c >= 'a' && c <= 'f') digit = static_cast<char32_t>(c - 'a' + 10);
                else if (hex && c >= 'A' && c <= 'F') digit = static_cast<char32_t>(c - 'A' + 10);
                else throw Fail{Error::malformed_xml};
                value = value * (hex ? 16 : 10) + digit;
                if (value > 0x10ffff) throw Fail{Error::invalid_character};
            }
            if (!XmlCharacter(value)) throw Fail{Error::invalid_character};
            AppendUtf8(out, value);
            return;
        }
        if (body.empty() || !NameStart(body.front()) || !std::all_of(body.begin(), body.end(), NameCharacter))
            throw Fail{Error::malformed_xml};
        if (body == "amp") out.push_back('&');
        else if (body == "lt") out.push_back('<');
        else if (body == "gt") out.push_back('>');
        else if (body == "quot") out.push_back('"');
        else if (body == "apos") out.push_back('\'');
        else {
            const auto found = std::lower_bound(std::begin(namedEntities), std::end(namedEntities), body,
                [](const NamedEntity& entity, std::string_view name) { return entity.name < name; });
            if (found == std::end(namedEntities) || found->name != body) throw Fail{Error::unknown_entity};
            AppendUtf8(out, found->code);
            ++named_;
        }
    }
    void CharacterData() {
        if (text_[at_] == '&') {
            std::string decoded;
            Reference(decoded);
            handler_.Text(decoded);
            return;
        }
        const auto end = std::min(text_.find_first_of("<&", at_), text_.size());
        const auto body = text_.substr(at_, end - at_);
        if (body.find("]]>") != std::string_view::npos) throw Fail{Error::malformed_xml};
        at_ = end;
        handler_.Text(body);
    }

    std::string_view text_;
    const Limits& limits_;
    Handler& handler_;
    std::size_t at_ = 0;
    std::vector<std::string_view> open_;
    std::vector<Attribute> attributes_;
    std::uint64_t named_ = 0;
    bool root_ = false;
};
}

void AppendUtf8(std::string& out, char32_t c) {
    const auto put = [&](char32_t byte) { out.push_back(static_cast<char>(static_cast<unsigned char>(byte))); };
    if (c < 0x80) {
        put(c);
    } else if (c < 0x800) {
        put(0xc0 | c >> 6);
        put(0x80 | (c & 63));
    } else if (c < 0x10000) {
        put(0xe0 | c >> 12);
        put(0x80 | (c >> 6 & 63));
        put(0x80 | (c & 63));
    } else {
        put(0xf0 | c >> 18);
        put(0x80 | (c >> 12 & 63));
        put(0x80 | (c >> 6 & 63));
        put(0x80 | (c & 63));
    }
}
bool NextUtf8(std::string_view text, std::size_t& at, char32_t& out) noexcept {
    const auto lead = static_cast<unsigned char>(text[at]);
    std::size_t more = 0;
    char32_t value = 0, minimum = 0;
    if (lead < 0x80) {
        out = lead;
        ++at;
        return true;
    }
    if (lead >= 0xc2 && lead < 0xe0) {
        more = 1;
        value = lead & 31u;
        minimum = 0x80;
    } else if (lead >= 0xe0 && lead < 0xf0) {
        more = 2;
        value = lead & 15u;
        minimum = 0x800;
    } else if (lead >= 0xf0 && lead < 0xf5) {
        more = 3;
        value = lead & 7u;
        minimum = 0x10000;
    } else {
        return false;
    }
    if (text.size() - at <= more) return false;
    for (std::size_t i = 1; i <= more; ++i) {
        const auto next = static_cast<unsigned char>(text[at + i]);
        if ((next & 0xc0) != 0x80) return false;
        value = value << 6 | (next & 63u);
    }
    if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value < 0xe000)) return false;
    at += more + 1;
    out = value;
    return true;
}

SourceText DecodeSource(std::span<const std::byte> source) {
    SourceText result;
    const auto byte = [&](std::size_t i) { return i < source.size() ? std::to_integer<unsigned>(source[i]) : 0x100u; };
    // UTF-16 by its byte order mark, or by the zero bytes around the first '<'.
    const bool littleMark = byte(0) == 0xff && byte(1) == 0xfe, bigMark = byte(0) == 0xfe && byte(1) == 0xff;
    const bool wide = (littleMark && byte(2) == 0 && byte(3) == 0) || (byte(0) == 0 && byte(1) == 0);
    if (wide) throw Fail{Error::unsupported_encoding}; // UTF-32
    if (littleMark || bigMark || (byte(0) == '<' && byte(1) == 0) || (byte(0) == 0 && byte(1) == '<')) {
        const bool big = bigMark || byte(0) == 0;
        result.text = DecodeUtf16(source.subspan(littleMark || bigMark ? 2 : 0), big);
        result.encoding = big ? "utf-16be" : "utf-16le";
        const auto declared = DeclaredEncoding(result.text);
        result.declarationIgnored = !declared.empty() && !declared.starts_with("utf-16");
        RequireXmlCharacters(result.text);
        NormalizeLines(result.text);
        return result;
    }
    const std::string_view raw(reinterpret_cast<const char*>(source.data()), source.size());
    const bool mark = raw.starts_with("\xef\xbb\xbf");
    auto body = raw.substr(mark ? 3 : 0);
    while (!body.empty() && Space(body.front())) body.remove_prefix(1);
    auto declared = DeclaredEncoding(body);
    for (const auto& alias : aliases)
        if (declared == alias.alias) declared = alias.name;
    const CodePage* page = nullptr;
    for (const auto& candidate : codePages)
        if (declared == candidate.name) page = &candidate;
    const bool utf8 = declared.empty() || declared == "utf-8" || declared == "utf8" || declared == "us-ascii" || declared == "ascii";
    if (!mark && !page && !utf8 && !declared.starts_with("utf-16")) throw Fail{Error::unsupported_encoding};
    result.encoding = "utf-8";
    if (!mark && page) {
        // Books re-saved as UTF-8 often keep their old declaration. Text in a single-byte code page is
        // practically never well-formed UTF-8, so a well-formed file with several multi-byte characters
        // (or one with bytes the page does not assign) is read as UTF-8 and reported.
        const auto multibyte = CountUtf8(body);
        const bool unassigned = std::any_of(body.begin(), body.end(), [&](char c) {
            const auto value = static_cast<unsigned char>(c);
            return value >= 0x80 && !page->upper[value - 0x80];
        });
        if (!multibyte || (*multibyte < 8 && !unassigned)) {
            if (unassigned) throw Fail{Error::invalid_encoding};
            result.encoding = std::string(page->name);
            result.text.reserve(body.size() + body.size() / 2);
            for (const auto c : body) {
                const auto value = static_cast<unsigned char>(c);
                if (value < 0x80) result.text.push_back(c);
                else AppendUtf8(result.text, page->upper[value - 0x80]);
            }
        }
    }
    if (result.encoding == "utf-8") {
        result.declarationIgnored = !utf8;
        result.text.assign(body);
    }
    RequireXmlCharacters(result.text);
    NormalizeLines(result.text);
    return result;
}

std::uint64_t ParseXml(std::string_view text, const Limits& limits, Handler& handler) {
    return Reader(text, limits, handler).Run();
}
}
