#include "xml.hpp"
#include <algorithm>

namespace arken::fmt::l10n::detail {
namespace {
constexpr std::size_t maximumDepth = 128, maximumAttributes = 64, maximumBindings = 64, maximumUris = 1024;
constexpr std::string_view xmlUri = "http://www.w3.org/XML/1998/namespace";
bool NameStart(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' || static_cast<std::uint8_t>(c) >= 0x80;
}
bool NameChar(char c) { return NameStart(c) || (c >= '0' && c <= '9') || c == '-' || c == '.'; }
bool XmlSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
// First byte offset of a character XML 1.0 forbids, or npos. `s` is valid UTF-8.
std::size_t Forbidden(std::string_view s) {
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto c = static_cast<std::uint8_t>(s[i]);
        if (c < 0x20 && c != '\t' && c != '\n' && c != '\r') return i;
        if (c == 0xEF && s.size() - i >= 3 && static_cast<std::uint8_t>(s[i + 1]) == 0xBF && static_cast<std::uint8_t>(s[i + 2]) >= 0xBE) return i;
    }
    return std::string_view::npos;
}
}
std::string XmlText(Bytes bytes) {
    const auto raw = Chars(bytes);
    auto charset = Charset::utf8;
    if (raw.starts_with("\xFF\xFE") || raw.starts_with(std::string_view("<\0", 2))) charset = Charset::utf16le;
    else if (raw.starts_with("\xFE\xFF") || raw.starts_with(std::string_view("\0<", 2))) charset = Charset::utf16be;
    else if (raw.starts_with("<?xml") && !raw.starts_with("\xEF\xBB\xBF")) {
        const auto declaration = raw.substr(0, std::min(raw.find("?>"), std::size_t{256}));
        if (const auto at = declaration.find("encoding"); at != std::string_view::npos) {
            const auto open = declaration.find_first_of("\"'", at);
            const auto close = open == std::string_view::npos ? open : declaration.find(declaration[open], open + 1);
            if (close != std::string_view::npos) {
                const auto named = CharsetByName(declaration.substr(open + 1, close - open - 1));
                if (!named) Fail("unsupported_charset", "The XML declares a character encoding other than UTF-8, UTF-16, ISO-8859-1, ISO-8859-15 or Windows-1252.");
                charset = *named;
            }
        }
    }
    auto text = ToUtf8(raw, charset);
    if (Forbidden(text) != std::string::npos) Fail("xml_malformed", "The XML holds a character that XML 1.0 forbids.");
    return text;
}
XmlReader::XmlReader(std::string_view text) : s_(text), uris_{std::string(), std::string(xmlUri)} {
    if (s_.starts_with("<?xml") && s_.size() > 5 && XmlSpace(s_[5])) {
        const auto end = s_.find("?>");
        if (end == std::string_view::npos) malformed("the declaration is not closed");
        at_ = end + 2;
    }
}
void XmlReader::malformed(const char* what) const {
    const auto line = 1 + std::count(s_.begin(), s_.begin() + static_cast<std::ptrdiff_t>(std::min(at_, s_.size())), '\n');
    Fail("xml_malformed", "The XML is not well formed near line " + std::to_string(line) + ": " + what + ".");
}
void XmlReader::spaces() {
    while (at_ < s_.size() && XmlSpace(s_[at_])) ++at_;
}
std::string_view XmlReader::takeName() {
    const auto from = at_;
    if (at_ >= s_.size() || !NameStart(s_[at_])) malformed("a name is missing");
    while (at_ < s_.size() && NameChar(s_[at_])) ++at_;
    return s_.substr(from, at_ - from);
}
void XmlReader::decode(std::string_view raw, bool attribute, std::string& out) const {
    out.reserve(out.size() + raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '\r') {
            if (i + 1 < raw.size() && raw[i + 1] == '\n') continue;
            out += attribute ? ' ' : '\n';
        } else if (attribute && (c == '\n' || c == '\t')) out += ' ';
        else if (c != '&') out += c;
        else {
            const auto end = raw.substr(i, 16).find(';');
            if (end == std::string_view::npos) malformed("an entity reference is not closed");
            const auto entity = raw.substr(i + 1, end - 1);
            i += end;
            if (entity == "amp") out += '&';
            else if (entity == "lt") out += '<';
            else if (entity == "gt") out += '>';
            else if (entity == "quot") out += '"';
            else if (entity == "apos") out += '\'';
            else if (entity.size() > 1 && entity[0] == '#') {
                const bool hex = entity[1] == 'x';
                const auto digits = entity.substr(hex ? 2 : 1);
                std::uint32_t value = 0;
                if (digits.empty()) malformed("a character reference is empty");
                for (const char d : digits) {
                    const int digit = HexDigit(d);
                    if (digit < 0 || (!hex && digit > 9)) malformed("a character reference is invalid");
                    value = value * (hex ? 16 : 10) + static_cast<std::uint32_t>(digit);
                    if (value > 0x10FFFF) malformed("a character reference is out of range");
                }
                if ((value < 0x20 && value != 9 && value != 10 && value != 13) || (value >= 0xD800 && value < 0xE000) || (value & 0xFFFE) == 0xFFFE)
                    malformed("a character reference names a forbidden character");
                AppendUtf8(out, value);
            } else Fail("xml_entity", "The XML uses an entity other than the five predefined ones and numeric references.");
        }
    }
}
std::size_t XmlReader::resolve(std::string_view prefix) const {
    if (prefix == "xml") return 1;
    for (auto i = bindings_.size(); i-- > 0;)
        if (bindings_[i].prefix == prefix) return bindings_[i].uri;
    if (!prefix.empty()) malformed("a namespace prefix is not declared");
    return 0;
}
const std::string* XmlReader::attribute(std::string_view name, std::string_view prefix) const noexcept {
    for (const auto& a : attributes_)
        if (a.name == name && a.prefix == prefix) return &a.value;
    return nullptr;
}
const std::string* XmlReader::attributeIn(std::string_view name, std::string_view uri) const {
    for (const auto& a : attributes_)
        if (a.name == name && !a.prefix.empty() && a.prefix != "xmlns" && uris_[resolve(a.prefix)].starts_with(uri)) return &a.value;
    return nullptr;
}
XmlReader::Event XmlReader::closeElement() {
    name_ = stack_.back().qualified;
    if (const auto colon = name_.find(':'); colon != std::string_view::npos) name_.remove_prefix(colon + 1);
    space_ = stack_.back().space;
    bindings_.resize(stack_.back().bindings);
    stack_.pop_back();
    return Event::end;
}
XmlReader::Event XmlReader::startTag() {
    if (stack_.empty() && rootSeen_) malformed("there is more than one root element");
    rootSeen_ = true;
    if (stack_.size() >= maximumDepth) Fail("xml_limit", "The XML is nested deeper than this conversion admits.");
    const auto qualified = takeName();
    const auto before = bindings_.size();
    attributes_.clear();
    for (;;) {
        const auto from = at_;
        spaces();
        if (at_ >= s_.size()) malformed("a tag is not closed");
        if (s_[at_] == '>') {
            ++at_;
            break;
        }
        if (s_[at_] == '/') {
            if (at_ + 1 >= s_.size() || s_[at_ + 1] != '>') malformed("a tag is invalid");
            at_ += 2;
            emptyElement_ = true;
            break;
        }
        if (from == at_) malformed("attributes are not separated");
        const auto full = takeName();
        spaces();
        if (at_ >= s_.size() || s_[at_] != '=') malformed("an attribute has no value");
        ++at_;
        spaces();
        if (at_ >= s_.size() || (s_[at_] != '"' && s_[at_] != '\'')) malformed("an attribute value is not quoted");
        const auto end = s_.find(s_[at_], at_ + 1);
        if (end == std::string_view::npos) malformed("an attribute value is not closed");
        const auto raw = s_.substr(at_ + 1, end - at_ - 1);
        if (raw.find('<') != std::string_view::npos) malformed("an attribute value holds '<'");
        if (attributes_.size() >= maximumAttributes) Fail("xml_limit", "An XML element has more attributes than this conversion admits.");
        Attribute attribute;
        const auto colon = full.find(':');
        attribute.name = colon == std::string_view::npos ? full : full.substr(colon + 1);
        if (colon != std::string_view::npos) attribute.prefix = full.substr(0, colon);
        if (attribute.name.empty() || attribute.name.find(':') != std::string_view::npos || colon == 0) malformed("an attribute name is invalid");
        for (const auto& other : attributes_)
            if (other.name == attribute.name && other.prefix == attribute.prefix) malformed("an attribute is repeated");
        decode(raw, true, attribute.value);
        at_ = end + 1;
        if (attribute.prefix == "xmlns" || full == "xmlns") {
            if (bindings_.size() >= maximumBindings) Fail("xml_limit", "The XML declares more nested namespaces than this conversion admits.");
            auto known = std::find(uris_.begin(), uris_.end(), attribute.value);
            if (known == uris_.end()) {
                if (uris_.size() >= maximumUris) Fail("xml_limit", "The XML declares more namespaces than this conversion admits.");
                known = uris_.insert(uris_.end(), attribute.value);
            }
            bindings_.push_back({attribute.prefix.empty() ? std::string_view() : attribute.name, static_cast<std::size_t>(known - uris_.begin())});
        }
        attributes_.push_back(std::move(attribute));
    }
    for (const auto& a : attributes_)
        if (!a.prefix.empty() && a.prefix != "xmlns") (void)resolve(a.prefix);
    const auto colon = qualified.find(':');
    name_ = colon == std::string_view::npos ? qualified : qualified.substr(colon + 1);
    if (name_.empty() || colon == 0 || name_.find(':') != std::string_view::npos) malformed("an element name is invalid");
    space_ = resolve(colon == std::string_view::npos ? std::string_view() : qualified.substr(0, colon));
    stack_.push_back({qualified, space_, before});
    return Event::start;
}
XmlReader::Event XmlReader::endTag() {
    const auto qualified = takeName();
    spaces();
    if (at_ >= s_.size() || s_[at_] != '>') malformed("an end tag is not closed");
    if (stack_.empty() || stack_.back().qualified != qualified) malformed("an end tag does not match its start tag");
    ++at_;
    return closeElement();
}
XmlReader::Event XmlReader::next() {
    if (emptyElement_) {
        emptyElement_ = false;
        return closeElement();
    }
    for (;;) {
        if (at_ >= s_.size()) {
            if (!stack_.empty()) malformed("the file ends inside an element");
            if (!rootSeen_) malformed("there is no root element");
            return Event::done;
        }
        if (s_[at_] != '<') {
            const auto end = std::min(s_.find('<', at_), s_.size());
            const auto raw = s_.substr(at_, end - at_);
            if (stack_.empty()) {
                if (!std::all_of(raw.begin(), raw.end(), XmlSpace)) malformed("there is text outside the root element");
                at_ = end;
                continue;
            }
            if (raw.find("]]>") != std::string_view::npos) malformed("text holds ']]>'");
            text_.clear();
            decode(raw, false, text_);
            at_ = end;
            return Event::text;
        }
        const auto rest = s_.substr(at_);
        if (rest.starts_with("<!--")) {
            const auto end = s_.find("--", at_ + 4);
            if (end == std::string_view::npos || end + 2 >= s_.size() || s_[end + 2] != '>') malformed("a comment is invalid");
            text_.clear();
            for (const char c : s_.substr(at_ + 4, end - at_ - 4))
                if (c != '\r') text_ += c;
            at_ = end + 3;
            return Event::comment;
        }
        if (rest.starts_with("<![CDATA[")) {
            if (stack_.empty()) malformed("there is text outside the root element");
            const auto end = s_.find("]]>", at_ + 9);
            if (end == std::string_view::npos) malformed("a CDATA section is not closed");
            text_.clear();
            const auto raw = s_.substr(at_ + 9, end - at_ - 9);
            for (std::size_t i = 0; i < raw.size(); ++i) {
                if (raw[i] != '\r') text_ += raw[i];
                else if (i + 1 >= raw.size() || raw[i + 1] != '\n') text_ += '\n';
            }
            at_ = end + 3;
            return Event::text;
        }
        if (rest.starts_with("<!DOCTYPE")) Fail("xml_doctype", "The XML has a document type declaration, which is not accepted.");
        if (rest.starts_with("<?")) {
            const auto end = s_.find("?>", at_ + 2);
            if (end == std::string_view::npos) malformed("a processing instruction is not closed");
            at_ = end + 2;
            ++instructions_;
            continue;
        }
        if (rest.starts_with("</")) {
            at_ += 2;
            return endTag();
        }
        ++at_;
        return startTag();
    }
}
XmlReader::Event XmlReader::child(Counts& counts) {
    for (;;) {
        const auto event = next();
        if (event == Event::comment) counts.add("xml_comments_dropped");
        else if (event != Event::text) return event;
        else if (!Trim(text_).empty()) counts.add("stray_text_dropped");
    }
}
void XmlReader::skip() {
    const auto level = depth();
    while (next() != Event::end || depth() >= level) {}
}
std::string XmlReader::content(std::uint64_t& elements) {
    std::string out;
    const auto level = depth();
    for (;;) {
        const auto event = next();
        if (event == Event::end && depth() < level) return out;
        if (event == Event::text) out += text_;
        if (event == Event::start) ++elements;
        if (event == Event::comment) ++innerComments_;
    }
}
void WriteXml(Out& out, std::string_view text, bool attribute) {
    if (Forbidden(text) != std::string_view::npos)
        Fail("unrepresentable_text", "The text holds a control character that XML 1.0 cannot represent.");
    std::size_t from = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        std::string_view replacement;
        switch (text[i]) {
            case '&': replacement = "&amp;"; break;
            case '<': replacement = "&lt;"; break;
            case '>': replacement = "&gt;"; break;
            case '\r': replacement = "&#13;"; break;
            case '"': if (attribute) replacement = "&quot;"; break;
            case '\n': if (attribute) replacement = "&#10;"; break;
            case '\t': if (attribute) replacement = "&#9;"; break;
            default: break;
        }
        if (replacement.empty()) continue;
        out << text.substr(from, i - from) << replacement;
        from = i + 1;
    }
    out << text.substr(from);
}
void WriteXmlComment(Out& out, std::string_view indent, std::string_view text, Counts& counts) {
    if (text.empty()) return;
    std::string safe;
    for (const char c : text) {
        if (static_cast<std::uint8_t>(c) < 0x20 && c != '\n' && c != '\t') continue;
        if (c == '-' && !safe.empty() && safe.back() == '-') safe += ' ';
        safe += c;
    }
    if (Forbidden(safe) != std::string::npos)
        Fail("unrepresentable_text", "The text holds a character that XML 1.0 cannot represent.");
    if (safe != text) counts.add("comments_adjusted");
    out << indent << "<!-- " << safe << " -->\n";
}
std::string XmlRootName(std::string_view s) {
    if (const auto start = s.find_first_not_of(" \t\r\n"); start == std::string_view::npos || s[start] != '<') return {};
    for (std::size_t at = 0; at < s.size();) {
        at = s.find('<', at);
        if (at == std::string_view::npos || at + 1 >= s.size()) return {};
        const auto rest = s.substr(at);
        const std::string_view close = rest.starts_with("<!--") ? "-->" : rest.starts_with("<?") ? "?>" : rest.starts_with("<!") ? ">" : "";
        if (close.empty()) {
            std::size_t end = 1;
            while (end < rest.size() && NameChar(rest[end])) ++end;
            auto name = rest.substr(1, end - 1);
            if (const auto colon = name.find(':'); colon != std::string_view::npos) name.remove_prefix(colon + 1);
            return std::string(name);
        }
        const auto end = s.find(close, at + 2);
        if (end == std::string_view::npos) return {};
        at = end + close.size();
    }
    return {};
}
} // namespace arken::fmt::l10n::detail
