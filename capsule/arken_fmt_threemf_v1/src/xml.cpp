#include "xml.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <cmath>

namespace arken::fmt::threemf::detail {
namespace {
bool Blank(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
[[noreturn]] void Truncated() { throw Fail("truncated", "The XML document ends early."); }
[[noreturn]] void Syntax(const char* message) { throw Fail("invalid_syntax", message); }
bool NameChar(char c) noexcept {
    return !Blank(c) && c != '/' && c != '>' && c != '<' && c != '=' && c != '"' && c != '\'' && c != '&' && static_cast<unsigned char>(c) >= 0x20;
}
void AppendUtf8(std::uint32_t code, std::string& out) {
    if (code < 0x80) {
        out += static_cast<char>(code);
    } else if (code < 0x800) {
        out += static_cast<char>(0xc0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3f));
    } else if (code < 0x10000) {
        out += static_cast<char>(0xe0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (code & 0x3f));
    } else {
        out += static_cast<char>(0xf0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3f));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (code & 0x3f));
    }
}
} // namespace

Xml::Xml(std::string_view document) : text_(document) {
    if (text_.starts_with("\xff\xfe") || text_.starts_with("\xfe\xff") || text_.starts_with(std::string_view("<\0", 2))
        || text_.starts_with(std::string_view("\0<", 2)))
        throw Fail("unsupported_variant", "The XML document is not UTF-8 encoded.");
    if (text_.starts_with("\xef\xbb\xbf")) at_ = 3;
    if (!text_.substr(at_).starts_with("<?xml") || text_.size() <= at_ + 5 || !Blank(text_[at_ + 5])) return;
    const auto end = text_.find("?>", at_);
    if (end == std::string_view::npos) Truncated();
    const auto declaration = text_.substr(at_, end - at_);
    at_ = end + 2;
    const auto encoding = declaration.find("encoding");
    if (encoding == std::string_view::npos) return;
    const auto open = declaration.find_first_of("\"'", encoding);
    if (open == std::string_view::npos) Syntax("The XML declaration is malformed.");
    const auto close = declaration.find(declaration[open], open + 1);
    if (close == std::string_view::npos) Syntax("The XML declaration is malformed.");
    const auto name = Lowered(declaration.substr(open + 1, close - open - 1));
    if (name == "utf-8" || name == "utf8" || name == "us-ascii" || name == "ascii") return;
    // Another declared encoding is harmless as long as only ASCII is used.
    for (const char c : text_.substr(at_))
        if (static_cast<unsigned char>(c) >= 0x80) throw Fail("unsupported_variant", "The XML document is not UTF-8 encoded.");
}

void Xml::space0() noexcept {
    while (at_ < text_.size() && Blank(text_[at_])) ++at_;
}
std::string_view Xml::qualified() {
    const auto begin = at_;
    while (at_ < text_.size() && NameChar(text_[at_])) ++at_;
    if (at_ >= text_.size()) Truncated();
    if (at_ == begin) Syntax("The XML document has a malformed name.");
    return text_.substr(begin, at_ - begin);
}
void Xml::Split(std::string_view qname, std::string_view& prefix, std::string_view& local) {
    const auto colon = qname.find(':');
    prefix = colon == std::string_view::npos ? std::string_view{} : qname.substr(0, colon);
    local = colon == std::string_view::npos ? qname : qname.substr(colon + 1);
    if (local.empty() || colon == 0 || local.find(':') != std::string_view::npos) Syntax("The XML document has a malformed name.");
}
void Xml::Decode(std::string_view raw, std::string& out) {
    while (!raw.empty()) {
        const auto ampersand = raw.find('&');
        out += raw.substr(0, ampersand);
        if (ampersand == std::string_view::npos) return;
        raw.remove_prefix(ampersand + 1);
        const auto semicolon = raw.substr(0, 12).find(';');
        if (semicolon == std::string_view::npos) Syntax("The XML document has a malformed character reference.");
        const auto name = raw.substr(0, semicolon);
        raw.remove_prefix(semicolon + 1);
        if (name == "amp") out += '&';
        else if (name == "lt") out += '<';
        else if (name == "gt") out += '>';
        else if (name == "quot") out += '"';
        else if (name == "apos") out += '\'';
        else if (name.starts_with('#')) {
            const bool hex = name.starts_with("#x");
            const auto digits = name.substr(hex ? 2 : 1);
            std::uint32_t code = 0;
            const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), code, hex ? 16 : 10);
            if (parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size() || code == 0 || code > 0x10ffff
                || (code >= 0xd800 && code < 0xe000))
                Syntax("The XML document has a malformed character reference.");
            AppendUtf8(code, out);
        } else {
            Syntax("The XML document refers to an entity that is not predefined.");
        }
    }
}

std::string_view Xml::resolve(std::string_view prefix) const noexcept {
    for (std::size_t i = bindings_.size(); i-- > 0;)
        if (bindings_[i].prefix == prefix) return bindings_[i].space;
    return {};
}
void Xml::open() {
    const auto qname = qualified();
    if (stack_.empty() && opened_) Syntax("The XML document has more than one root element.");
    if (stack_.size() >= maximumDepth) throw Fail("limit_exceeded", "The XML document is nested too deeply.");
    stack_.push_back(qname);
    opened_ = true;
    attributes_.clear();
    for (;;) {
        const auto before = at_;
        space0();
        if (at_ >= text_.size()) Truncated();
        if (text_[at_] == '>') { ++at_; break; }
        if (text_[at_] == '/') {
            if (at_ + 1 >= text_.size()) Truncated();
            if (text_[at_ + 1] != '>') Syntax("The XML document has a malformed tag.");
            at_ += 2;
            pending_ = true;
            break;
        }
        if (before == at_) Syntax("The XML document has a malformed tag.");
        const auto name = qualified();
        space0();
        if (at_ >= text_.size()) Truncated();
        if (text_[at_] != '=') Syntax("The XML document has an attribute without a value.");
        ++at_;
        space0();
        if (at_ >= text_.size()) Truncated();
        const char quote = text_[at_];
        if (quote != '"' && quote != '\'') Syntax("The XML document has an attribute value without quotes.");
        const auto end = text_.find(quote, at_ + 1);
        if (end == std::string_view::npos) Truncated();
        const auto value = text_.substr(at_ + 1, end - at_ - 1);
        if (value.find('<') != std::string_view::npos) Syntax("The XML document has a malformed attribute value.");
        at_ = end + 1;
        if (attributes_.size() >= maximumAttributes) throw Fail("limit_exceeded", "An XML element has too many attributes.");
        Attribute attribute;
        Split(name, attribute.prefix, attribute.local);
        attribute.value = value;
        for (const auto& other : attributes_)
            if (other.local == attribute.local && other.prefix == attribute.prefix) Syntax("An XML element repeats an attribute.");
        attributes_.push_back(attribute);
        const bool isDefault = attribute.prefix.empty() && attribute.local == "xmlns";
        if (isDefault || attribute.prefix == "xmlns") {
            if (bindings_.size() >= maximumBindings) throw Fail("limit_exceeded", "The XML document declares too many namespaces.");
            Binding binding{isDefault ? std::string_view{} : attribute.local, {}, stack_.size()};
            Decode(value, binding.space);
            bindings_.push_back(std::move(binding));
        }
    }
    std::string_view prefix;
    Split(qname, prefix, local_);
    space_ = resolve(prefix);
    // Published sample files use extension prefixes without declaring them. Such an element belongs to no
    // known vocabulary; it must not pass for one without a namespace.
    if (!prefix.empty() && space_.empty()) space_ = "undeclared";
}
void Xml::close() {
    while (!bindings_.empty() && bindings_.back().depth == stack_.size()) bindings_.pop_back();
    stack_.pop_back();
}
Xml::Event Xml::next() {
    if (pending_) {
        pending_ = false;
        close();
        return Event::end;
    }
    for (;;) {
        if (at_ >= text_.size()) {
            if (!stack_.empty() || !opened_) Truncated();
            return Event::finished;
        }
        if (text_[at_] != '<') {
            const auto end = std::min(text_.find('<', at_), text_.size());
            data_ = text_.substr(at_, end - at_);
            at_ = end;
            raw_ = false;
            if (!stack_.empty()) return Event::text;
            for (const char c : data_)
                if (!Blank(c)) Syntax("The XML document has text outside its root element.");
            continue;
        }
        const auto rest = text_.substr(at_);
        const auto skipTo = [&](std::size_t from, std::string_view end) {
            const auto found = text_.find(end, at_ + from);
            if (found == std::string_view::npos) Truncated();
            const auto inner = text_.substr(at_ + from, found - at_ - from);
            at_ = found + end.size();
            return inner;
        };
        if (rest.starts_with("<!--")) { skipTo(4, "-->"); continue; }
        if (rest.starts_with("<?")) { skipTo(2, "?>"); continue; }
        if (rest.starts_with("<![CDATA[")) {
            if (stack_.empty()) Syntax("The XML document has text outside its root element.");
            data_ = skipTo(9, "]]>");
            raw_ = true;
            return Event::text;
        }
        if (rest.starts_with("<!DOCTYPE")) throw Fail("unsupported_variant", "The XML document has a document type definition, which is not accepted.");
        if (rest.starts_with("<!")) {
            if (rest.size() < 9) Truncated();
            Syntax("The XML document has malformed markup.");
        }
        if (rest.starts_with("</")) {
            at_ += 2;
            const auto name = qualified();
            space0();
            if (at_ >= text_.size()) Truncated();
            if (text_[at_] != '>' || stack_.empty() || stack_.back() != name) Syntax("The XML document has a mismatched end tag.");
            ++at_;
            close();
            return Event::end;
        }
        ++at_;
        open();
        return Event::start;
    }
}
void Xml::root() {
    if (next() != Event::start) Truncated();
}
bool Xml::child() {
    for (;;) {
        const auto event = next();
        if (event == Event::start) return true;
        if (event == Event::end) return false;
        if (event == Event::finished) Truncated();
    }
}
std::string_view Xml::text() {
    const auto depth = stack_.size();
    std::string_view single;
    bool joined = false;
    buffer_.clear();
    for (;;) {
        const auto event = next();
        if (event == Event::end && stack_.size() < depth) return joined ? std::string_view(buffer_) : single;
        if (event != Event::text || stack_.size() != depth || data_.empty()) continue;
        const bool plain = raw_ || data_.find('&') == std::string_view::npos;
        if (!joined && single.empty() && plain) {
            single = data_;
            continue;
        }
        if (!joined) buffer_ = single;
        joined = true;
        if (plain) buffer_ += data_;
        else Decode(data_, buffer_);
    }
}
void Xml::skip() {
    const auto depth = stack_.size();
    while (next() != Event::end || stack_.size() >= depth) {}
}
void Xml::finish() {
    if (next() != Event::finished) Syntax("The XML document continues after its root element.");
}
bool Xml::raw(std::string_view name, std::string_view& out) const noexcept {
    for (const auto& attribute : attributes_)
        if (attribute.local == name && attribute.prefix.empty()) { out = attribute.value; return true; }
    return false;
}
std::string Xml::attribute(std::string_view name) const {
    std::string_view value;
    std::string out;
    if (raw(name, value)) Decode(value, out);
    return out;
}
std::string Xml::attribute(std::string_view space, std::string_view name) const {
    std::string out;
    for (const auto& attribute : attributes_)
        if (attribute.local == name && !attribute.prefix.empty() && resolve(attribute.prefix) == space) { Decode(attribute.value, out); break; }
    return out;
}

std::string_view Trim(std::string_view text) noexcept {
    while (!text.empty() && Blank(text.front())) text.remove_prefix(1);
    while (!text.empty() && Blank(text.back())) text.remove_suffix(1);
    return text;
}
double Number(std::string_view text) {
    text = Trim(text);
    if (text.size() > 1 && text[0] == '+' && text[1] != '-' && text[1] != '+') text.remove_prefix(1);
    double value = 0;
    const auto* end = text.data() + text.size();
    const auto parsed = arken::number_text::FromChars(text.data(), end, value);
    if (parsed.ptr != end || parsed.ec == std::errc::invalid_argument) Syntax("The model has a value that is not a number.");
    if (parsed.ec == std::errc::result_out_of_range) {
        const auto exponent = text.find_first_of("eE");
        const bool tiny = exponent != std::string_view::npos ? text.substr(exponent + 1).starts_with('-')
                                                             : text.find_first_of("123456789") > text.find('.');
        if (tiny) return 0;
        value = HUGE_VAL;
    }
    if (!std::isfinite(value)) throw Fail("non_finite_coordinate", "The model has a coordinate or transform that is not a finite number.");
    return value;
}
std::uint32_t Index(std::string_view text) {
    text = Trim(text);
    if (text.size() > 1 && text[0] == '+') text.remove_prefix(1);
    std::uint32_t value = 0;
    const auto* end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    if (parsed.ec == std::errc::result_out_of_range || value == 0xffffffffu || (text.size() > 1 && text[0] == '-'))
        throw Fail("index_range", "The model has an index or identifier outside the admitted range.");
    if (parsed.ec != std::errc{} || parsed.ptr != end) Syntax("The model has an index or identifier that is not a whole number.");
    return value;
}
bool ValidUtf8(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t length = lead < 0x80 ? 1 : lead >= 0xc2 && lead < 0xe0 ? 2 : lead >= 0xe0 && lead < 0xf0 ? 3 : lead >= 0xf0 && lead < 0xf5 ? 4 : 0;
        if (!length || length > text.size() - i) return false;
        for (std::size_t k = 1; k < length; ++k)
            if ((static_cast<unsigned char>(text[i + k]) & 0xc0) != 0x80) return false;
        if (length > 2) {
            const auto second = static_cast<unsigned char>(text[i + 1]);
            if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second > 0x9f) || (lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second > 0x8f)) return false;
            if (lead == 0xef && second == 0xbf && static_cast<unsigned char>(text[i + 2]) >= 0xbe) return false;
        }
        i += length;
    }
    return true;
}
std::string Escape(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}
} // namespace arken::fmt::threemf::detail
