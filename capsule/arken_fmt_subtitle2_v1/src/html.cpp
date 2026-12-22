#include "common.hpp"
#include "tables.hpp"
#include <charconv>

namespace arken::fmt::subtitle2::detail {
namespace {
struct Named { std::string_view name; std::uint16_t code; };
// Latin-1 names in code order from 0xa0, then the punctuation and symbols captions use.
constexpr std::string_view latin1[] = {
    "nbsp", "iexcl", "cent", "pound", "curren", "yen", "brvbar", "sect", "uml", "copy", "ordf", "laquo", "not", "shy", "reg", "macr",
    "deg", "plusmn", "sup2", "sup3", "acute", "micro", "para", "middot", "cedil", "sup1", "ordm", "raquo", "frac14", "frac12", "frac34", "iquest",
    "Agrave", "Aacute", "Acirc", "Atilde", "Auml", "Aring", "AElig", "Ccedil", "Egrave", "Eacute", "Ecirc", "Euml", "Igrave", "Iacute", "Icirc", "Iuml",
    "ETH", "Ntilde", "Ograve", "Oacute", "Ocirc", "Otilde", "Ouml", "times", "Oslash", "Ugrave", "Uacute", "Ucirc", "Uuml", "Yacute", "THORN", "szlig",
    "agrave", "aacute", "acirc", "atilde", "auml", "aring", "aelig", "ccedil", "egrave", "eacute", "ecirc", "euml", "igrave", "iacute", "icirc", "iuml",
    "eth", "ntilde", "ograve", "oacute", "ocirc", "otilde", "ouml", "divide", "oslash", "ugrave", "uacute", "ucirc", "uuml", "yacute", "thorn", "yuml"};
static_assert(std::size(latin1) == 96);
constexpr Named others[] = {
    {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"OElig", 0x152}, {"oelig", 0x153}, {"Scaron", 0x160}, {"scaron", 0x161},
    {"Yuml", 0x178}, {"fnof", 0x192}, {"circ", 0x2c6}, {"tilde", 0x2dc}, {"ensp", 0x2002}, {"emsp", 0x2003}, {"thinsp", 0x2009}, {"zwnj", 0x200c},
    {"zwj", 0x200d}, {"lrm", 0x200e}, {"rlm", 0x200f}, {"ndash", 0x2013}, {"mdash", 0x2014}, {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"sbquo", 0x201a},
    {"ldquo", 0x201c}, {"rdquo", 0x201d}, {"bdquo", 0x201e}, {"dagger", 0x2020}, {"Dagger", 0x2021}, {"bull", 0x2022}, {"hellip", 0x2026},
    {"permil", 0x2030}, {"lsaquo", 0x2039}, {"rsaquo", 0x203a}, {"euro", 0x20ac}, {"trade", 0x2122}, {"larr", 0x2190}, {"rarr", 0x2192}};
constexpr std::size_t maximumOpenTags = 64;

// Style bits that an element with this name and inline CSS turns on.
std::uint8_t StyleOf(std::string_view name, std::string_view inside) {
    std::uint8_t style = 0;
    if (name == "b" || name == "strong") style = bold;
    else if (name == "i" || name == "em") style = italic;
    else if (name == "u") style = underline;
    std::string css;
    if (inside.size() > name.size() && Attribute(inside, "style", css)) {
        const auto lowered = Lowered(css);
        const auto has = [&](std::string_view property, std::string_view value) {
            for (std::string_view rest = lowered; !rest.empty();) { // one declaration at a time keeps this linear
                const auto end = std::min(rest.find(';'), rest.size());
                const auto declaration = rest.substr(0, end);
                rest.remove_prefix(std::min(end + 1, rest.size()));
                const auto colon = declaration.find(':');
                if (colon != declaration.npos && Trimmed(declaration.substr(0, colon)) == property
                    && declaration.find(value, colon) != declaration.npos) return true;
            }
            return false;
        };
        if (has("font-style", "italic") || has("font-style", "oblique")) style |= italic;
        if (has("font-weight", "bold")) style |= bold;
        if (has("text-decoration", "underline")) style |= underline;
    }
    return style;
}
}

char32_t Entity(std::string_view text, std::size_t& at) {
    std::size_t p = at + 1;
    if (p < text.size() && text[p] == '#') {
        ++p;
        const bool hex = p < text.size() && Lower(text[p]) == 'x';
        if (hex) ++p;
        std::uint32_t value = 0;
        const auto window = text.substr(p, 8);
        const auto parsed = std::from_chars(window.data(), window.data() + window.size(), value, hex ? 16 : 10);
        if (parsed.ec != std::errc{} || parsed.ptr == window.data()) return 0;
        p += static_cast<std::size_t>(parsed.ptr - window.data());
        if (!value || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return 0;
        if (value >= 0x80 && value < 0xa0) // legacy pages write Windows-1252 numbers here
            value = tables::windows1252[value - 0x80] ? tables::windows1252[value - 0x80] : 0xfffd;
        if (p < text.size() && text[p] == ';') ++p;
        at = p;
        return value;
    }
    std::size_t end = p;
    while (end < text.size() && end - p < 8 && ((Lower(text[end]) >= 'a' && Lower(text[end]) <= 'z') || IsDigit(text[end]))) ++end;
    const auto name = text.substr(p, end - p);
    const bool closed = end < text.size() && text[end] == ';';
    char32_t code = 0;
    for (std::size_t i = 0; i < std::size(latin1) && !code; ++i)
        if (latin1[i] == name) code = static_cast<char32_t>(0xa0 + i);
    for (const auto& entry : others)
        if (entry.name == name) code = entry.code;
    if (!code && closed) { // &NBSP; and friends
        if (EqualIgnoreCase(name, "nbsp")) code = 0xa0;
        else if (EqualIgnoreCase(name, "amp")) code = U'&';
        else if (EqualIgnoreCase(name, "lt")) code = U'<';
        else if (EqualIgnoreCase(name, "gt")) code = U'>';
        else if (EqualIgnoreCase(name, "quot")) code = U'"';
    }
    if (!code && !closed) { // the classic references also work without a semicolon
        for (const auto& [prefix, value] : {std::pair<std::string_view, char32_t>{"nbsp", 0xa0}, {"amp", U'&'}, {"lt", U'<'}, {"gt", U'>'}})
            if (EqualIgnoreCase(name.substr(0, prefix.size()), prefix)) {
                at = p + prefix.size();
                return value;
            }
    }
    if (!code) return 0;
    at = closed ? end + 1 : end;
    return code;
}
std::string TagName(std::string_view inside) {
    std::size_t end = 0;
    if (end < inside.size() && inside[end] == '/') ++end;
    while (end < inside.size() && end < 64 && !IsSpace(inside[end]) && inside[end] != '/' && inside[end] != '>') ++end;
    return Lowered(inside.substr(0, end));
}
bool Attribute(std::string_view inside, std::string_view name, std::string& value) {
    std::size_t p = 0;
    while (p < inside.size() && !IsSpace(inside[p])) ++p; // element name
    while (p < inside.size()) {
        while (p < inside.size() && (IsSpace(inside[p]) || inside[p] == '/')) ++p;
        const auto first = p;
        while (p < inside.size() && !IsSpace(inside[p]) && inside[p] != '=') ++p;
        const auto key = inside.substr(first, p - first);
        auto q = p;
        while (q < inside.size() && IsSpace(inside[q])) ++q;
        if (q >= inside.size() || inside[q] != '=') {
            if (p == first) return false;
            continue;
        }
        p = q + 1;
        while (p < inside.size() && IsSpace(inside[p])) ++p;
        std::string_view content;
        if (p < inside.size() && (inside[p] == '"' || inside[p] == '\'')) {
            const auto close = inside.find(inside[p], p + 1);
            const auto end = close == inside.npos ? inside.size() : close;
            content = inside.substr(p + 1, end - p - 1);
            p = close == inside.npos ? end : close + 1;
        } else {
            const auto start = p;
            while (p < inside.size() && !IsSpace(inside[p])) ++p;
            content = inside.substr(start, p - start);
            if (p == inside.size() && content.ends_with('/')) content.remove_suffix(1);
        }
        if (EqualIgnoreCase(key, name)) { value = std::string(content); return true; }
    }
    return false;
}

void HtmlText::push(char32_t c) {
    if (glyphs_.size() >= limits_.maximumCueCharacters) Fail(Error::text_limit);
    glyphs_.push_back({c, style_});
}
void HtmlText::text(std::string_view text) {
    for (std::size_t at = 0; at < text.size();) {
        const char c = text[at];
        if (c == '&') {
            if (const auto code = Entity(text, at)) { push(code); continue; }
            counters_.add("unknown_entities_kept");
        } else if (collapse_ && IsSpace(c)) {
            while (at < text.size() && IsSpace(text[at])) ++at;
            if (glyphs_.empty() || glyphs_.back().code != softSpace) push(softSpace);
            continue;
        }
        char32_t code = 0;
        if (!NextUtf8(text, at, code)) Fail(Error::invalid_encoding);
        push(code);
    }
}
void HtmlText::tag(std::string_view inside) {
    const auto name = TagName(inside);
    if (name.empty() || name[0] == '!' || name[0] == '?' || name[0] == '-') { counters_.add("comments_dropped"); return; }
    if (name == "br" || name == "/br") { push(U'\n'); return; }
    if (name[0] == '/') {
        const auto wanted = std::string_view(name).substr(1);
        for (std::size_t i = stack_.size(); i-- > 0;)
            if (stack_[i].name == wanted) {
                style_ = stack_[i].previous;
                stack_.resize(i);
                return;
            }
        return;
    }
    const auto style = StyleOf(name, inside);
    if (!style) counters_.add("markup_tags_dropped");
    if (inside.ends_with('/')) return;
    if (stack_.size() >= maximumOpenTags) Fail(Error::nesting_limit);
    stack_.push_back({name, style_});
    style_ = static_cast<std::uint8_t>(style_ | style);
}
void HtmlText::fragment(std::string_view source) {
    std::size_t at = 0;
    while (at < source.size()) {
        const auto open = source.find('<', at);
        const auto end = std::min(open, source.size());
        if (end > at) text(source.substr(at, end - at));
        if (open == source.npos) return;
        const char next = open + 1 < source.size() ? Lower(source[open + 1]) : ' ';
        const bool tagged = (next >= 'a' && next <= 'z') || next == '/' || next == '!';
        const auto close = tagged ? source.find('>', open) : source.npos;
        if (close == source.npos) {
            push(U'<');
            at = open + 1;
            if (tagged) { // no tag can follow
                while (at < source.size()) {
                    const auto more = std::min(source.find('<', at), source.size());
                    text(source.substr(at, more - at));
                    if (more < source.size()) push(U'<');
                    at = more + 1;
                }
                return;
            }
            continue;
        }
        tag(source.substr(open + 1, close - open - 1));
        at = close + 1;
    }
}
} // namespace arken::fmt::subtitle2::detail
