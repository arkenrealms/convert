#include "detail.hpp"
#include <charconv>

namespace arken::fmt::hwp::detail {
namespace {
constexpr std::size_t maximumElementDepth = 256, maximumAttributes = 128;
[[noreturn]] void Malformed(std::string_view detail = {}) { Fail(Error::xml_malformed, detail); }
bool Space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
bool NameCharacter(char c) {
    const auto u = static_cast<unsigned char>(c);
    return u >= 0x80 || (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_' || u == ':' || u == '-' || u == '.';
}
std::string_view Local(std::string_view name) {
    const auto colon = name.rfind(':');
    return colon == std::string_view::npos ? name : name.substr(colon + 1);
}
bool ValidCharacter(char32_t c) {
    return c == 9 || c == 10 || c == 13 || (c >= 0x20 && c < 0xd800) || (c >= 0xe000 && c < 0xfffe) || (c >= 0x10000 && c < 0x110000);
}
void ValidateUtf8(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        if (lead < 0x80) {
            if (!ValidCharacter(lead)) Malformed("An XML part holds a control character.");
            ++i;
            continue;
        }
        const std::size_t length = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : 2;
        if (lead < 0xc2 || lead > 0xf4 || text.size() - i < length) Malformed("An XML part is not valid UTF-8.");
        char32_t value = lead & (0x7fu >> length);
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xc0) != 0x80) Malformed("An XML part is not valid UTF-8.");
            value = (value << 6) | (next & 0x3f);
        }
        constexpr char32_t least[] = {0, 0, 0x80, 0x800, 0x10000};
        if (value < least[length] || !ValidCharacter(value)) Malformed("An XML part is not valid UTF-8.");
        i += length;
    }
}
// Predefined entities and numeric references; CR LF and CR become LF.
void Decode(std::string_view raw, std::string& out) {
    for (std::size_t i = 0; i < raw.size();) {
        if (raw[i] == '\r') {
            out.push_back('\n');
            i += i + 1 < raw.size() && raw[i + 1] == '\n' ? 2 : 1;
            continue;
        }
        if (raw[i] != '&') {
            out.push_back(raw[i++]);
            continue;
        }
        const auto end = raw.substr(i, 16).find(';');
        if (end == std::string_view::npos) Malformed("An XML entity is not terminated.");
        const auto entity = raw.substr(i + 1, end - 1);
        i += end + 1;
        if (entity == "amp") out.push_back('&');
        else if (entity == "lt") out.push_back('<');
        else if (entity == "gt") out.push_back('>');
        else if (entity == "quot") out.push_back('"');
        else if (entity == "apos") out.push_back('\'');
        else {
            if (entity.size() < 2 || entity[0] != '#') Malformed("An XML part uses an undefined entity.");
            const bool hexadecimal = entity[1] == 'x';
            const auto digits = entity.substr(hexadecimal ? 2 : 1);
            std::uint32_t value = 0;
            const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), value, hexadecimal ? 16 : 10);
            if (digits.empty() || parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size() || !ValidCharacter(value))
                Malformed("An XML character reference is not valid.");
            AppendUtf8(out, value);
        }
    }
}
}

Xml::Xml(std::string_view document, std::uint64_t& nodes) : doc_(document), nodes_(&nodes) {
    if (doc_.starts_with("\xef\xbb\xbf")) doc_.remove_prefix(3);
    ValidateUtf8(doc_);
    if (doc_.starts_with("<?xml")) {
        const auto declaration = doc_.substr(0, doc_.find("?>"));
        const auto encoding = declaration.find("encoding");
        if (encoding != std::string_view::npos && declaration.find("UTF-8") == std::string_view::npos && declaration.find("utf-8") == std::string_view::npos)
            Malformed("Only UTF-8 XML parts are supported.");
    }
}
Xml::Event Xml::next() {
    if (pendingEnd_) { // second half of <name/>
        pendingEnd_ = false;
        stack_.pop_back();
        return Event::end;
    }
    for (;;) {
        if (at_ == doc_.size()) {
            if (!stack_.empty() || !rootSeen_) Malformed("An XML part is truncated.");
            return Event::eof;
        }
        if (!*nodes_) Fail(Error::record_limit);
        --*nodes_;
        const auto rest = doc_.substr(at_);
        if (rest[0] != '<') {
            const auto raw = rest.substr(0, rest.find('<'));
            at_ += raw.size();
            if (stack_.empty()) {
                for (const char c : raw)
                    if (!Space(c)) Malformed();
                continue;
            }
            text_.clear();
            Decode(raw, text_);
            return Event::text;
        }
        const auto through = [&](std::string_view opening, std::string_view closing) {
            const auto end = rest.find(closing, opening.size());
            if (end == std::string_view::npos) Malformed("An XML part is truncated.");
            at_ += end + closing.size();
            return rest.substr(opening.size(), end - opening.size());
        };
        if (rest.starts_with("<!--")) {
            through("<!--", "-->");
            continue;
        }
        if (rest.starts_with("<?")) {
            through("<?", "?>");
            continue;
        }
        if (rest.starts_with("<![CDATA[")) {
            if (stack_.empty()) Malformed();
            text_ = through("<![CDATA[", "]]>");
            return Event::text;
        }
        if (rest.starts_with("<!")) Malformed("XML document type declarations are not admitted.");

        const bool closing = rest.starts_with("</");
        std::size_t p = closing ? 2 : 1;
        const auto begin = p;
        while (p < rest.size() && NameCharacter(rest[p])) ++p;
        const auto qualified = rest.substr(begin, p - begin);
        if (qualified.empty()) Malformed();
        const auto space = [&] {
            const auto from = p;
            while (p < rest.size() && Space(rest[p])) ++p;
            if (p == rest.size()) Malformed("An XML part is truncated.");
            return p != from;
        };
        name_ = Local(qualified);
        attributes_.clear();
        if (closing) {
            space();
            if (rest[p] != '>' || stack_.empty() || stack_.back() != qualified) Malformed("XML elements are not properly nested.");
            stack_.pop_back();
            at_ += p + 1;
            return Event::end;
        }
        if (stack_.empty() && rootSeen_) Malformed("An XML part has two root elements.");
        rootSeen_ = true;
        if (stack_.size() >= maximumElementDepth) Fail(Error::depth_limit);
        for (;;) {
            const bool separated = space();
            if (rest[p] == '>') {
                ++p;
                break;
            }
            if (rest[p] == '/') {
                if (p + 1 >= rest.size() || rest[p + 1] != '>') Malformed();
                p += 2;
                pendingEnd_ = true;
                break;
            }
            if (!separated || attributes_.size() >= maximumAttributes) Malformed();
            Attribute attribute;
            const auto from = p;
            while (p < rest.size() && NameCharacter(rest[p])) ++p;
            attribute.qualified = rest.substr(from, p - from);
            attribute.name = Local(attribute.qualified);
            if (attribute.qualified.empty()) Malformed();
            space();
            if (rest[p] != '=') Malformed();
            ++p;
            space();
            const char quote = rest[p];
            if (quote != '"' && quote != '\'') Malformed();
            const auto end = rest.find(quote, p + 1);
            if (end == std::string_view::npos) Malformed("An XML part is truncated.");
            attribute.raw = rest.substr(p + 1, end - p - 1);
            if (attribute.raw.find('<') != std::string_view::npos) Malformed();
            for (const auto& other : attributes_)
                if (other.qualified == attribute.qualified) Malformed("An XML element repeats an attribute.");
            attributes_.push_back(attribute);
            p = end + 1;
        }
        text_.clear(); // keeps bookmarks cheap
        stack_.push_back(qualified);
        at_ += p;
        return Event::start;
    }
}
std::string Xml::attribute(std::string_view name) const {
    std::string out;
    for (const auto& attribute : attributes_) {
        if (attribute.name != name) continue;
        Decode(attribute.raw, out);
        break;
    }
    return out;
}
std::uint64_t Xml::number(std::string_view name, std::uint64_t fallback) const {
    for (const auto& attribute : attributes_) {
        if (attribute.name != name) continue;
        std::uint64_t value = 0;
        const auto* last = attribute.raw.data() + attribute.raw.size();
        const auto parsed = std::from_chars(attribute.raw.data(), last, value);
        return parsed.ec == std::errc{} && parsed.ptr == last ? value : fallback;
    }
    return fallback;
}
void Xml::chargeReplay(const Xml& bookmark) {
    const auto cost = static_cast<std::uint64_t>(at_ - bookmark.at_) / 32;
    if (cost > *nodes_) Fail(Error::record_limit);
    *nodes_ -= cost;
}
void Xml::skip() {
    for (std::size_t depth = 1; depth;) {
        const auto event = next();
        if (event == Event::start) ++depth;
        else if (event == Event::end) --depth;
        else if (event == Event::eof) Malformed();
    }
}
} // namespace arken::fmt::hwp::detail
