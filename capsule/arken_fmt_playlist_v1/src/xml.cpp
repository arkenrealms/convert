#include "xml.hpp"
#include <algorithm>

namespace arken::fmt::playlist::detail {
namespace {
constexpr std::size_t maximumDepth = 64, maximumAttributes = 64, maximumNameBytes = 256;
bool Space(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
bool NameStart(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' || static_cast<unsigned char>(c) >= 0x80;
}
bool NameByte(char c) noexcept { return NameStart(c) || (c >= '0' && c <= '9') || c == '-' || c == '.'; }
Problem Malformed(const char* what) { return Fail("malformed_markup", std::string("The markup is not well-formed: ") + what + "."); }
Problem Truncated() { return Fail("truncated", "The playlist ends inside its markup."); }
// `name` is the text between '&' and ';'.
bool Reference(std::string_view name, std::string& out) {
    if (name == "amp") { out += '&'; return true; }
    if (name == "lt") { out += '<'; return true; }
    if (name == "gt") { out += '>'; return true; }
    if (name == "quot") { out += '"'; return true; }
    if (name == "apos") { out += '\''; return true; }
    if (!name.starts_with('#')) return false;
    name.remove_prefix(1);
    const bool hex = name.starts_with('x');
    if (hex) name.remove_prefix(1);
    if (name.empty()) return false;
    std::uint32_t value = 0;
    for (const char c : name) {
        const char l = Lower(c);
        std::uint32_t digit = 0;
        if (l >= '0' && l <= '9') digit = static_cast<std::uint32_t>(l - '0');
        else if (hex && l >= 'a' && l <= 'f') digit = static_cast<std::uint32_t>(l - 'a' + 10);
        else return false;
        value = value * (hex ? 16 : 10) + digit;
        if (value > 0x10FFFF) return false;
    }
    if ((value < 0x20 && value != 9 && value != 10 && value != 13) || (value >= 0xD800 && value < 0xE000) || value == 0xFFFE || value == 0xFFFF)
        return false;
    AppendUtf8(out, value);
    return true;
}
}

const std::string* Token::attribute(std::string_view wanted) const noexcept {
    for (const auto& item : attributes)
        if (item.name == wanted) return &item.value;
    return nullptr;
}

Problem XmlReader::references(std::string_view raw, bool attribute, std::string& out) {
    out.clear();
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '\r') {
            // Line ends are normalised to LF, and to a space inside an attribute value.
            if (i + 1 < raw.size() && raw[i + 1] == '\n') continue;
            out += attribute ? ' ' : '\n';
        } else if (attribute && (c == '\n' || c == '\t')) {
            out += ' ';
        } else if (c != '&') {
            out += c;
        } else {
            // The longest known reference is short, so the search for ';' is bounded.
            const auto name = raw.substr(i + 1, 32);
            const auto end = name.find(';');
            if (end != name.npos && Reference(name.substr(0, end), out)) {
                i += end + 1;
            } else if (mode_ == Mode::strict) {
                return Fail("unknown_entity", "The markup uses an entity that is neither predefined nor a valid character reference.");
            } else {
                out += '&';
                tally_.add("literal_ampersands");
            }
        }
    }
    return std::nullopt;
}
Problem XmlReader::open(const std::string& name) {
    if (mode_ == Mode::tolerant) return std::nullopt;
    if (open_.empty() && rootSeen_) return Malformed("content after the root element");
    if (open_.size() >= maximumDepth) return Fail("nesting_limit", "The markup nests deeper than 64 elements.");
    rootSeen_ = true;
    open_.push_back(name);
    return std::nullopt;
}
Problem XmlReader::close(std::string_view name) {
    if (mode_ == Mode::tolerant) return std::nullopt;
    if (open_.empty() || open_.back() != name) return Malformed("an end tag does not match its start tag");
    open_.pop_back();
    return std::nullopt;
}
Problem XmlReader::endTag(Token& token) {
    at_ += 2;
    const auto end = text_.find('>', at_);
    if (end == text_.npos) return Truncated();
    auto name = text_.substr(at_, end - at_);
    while (!name.empty() && Space(name.back())) name.remove_suffix(1);
    if (mode_ == Mode::tolerant) name = Trim(name);
    if (name.size() > maximumNameBytes) return Malformed("an element name is too long");
    at_ = end + 1;
    token.kind = Token::Kind::end;
    token.name = mode_ == Mode::tolerant ? Lowered(name) : std::string(name);
    return close(name);
}
Problem XmlReader::startTag(Token& token) {
    const bool tolerant = mode_ == Mode::tolerant;
    ++at_;
    const auto name = [&](std::string& out) -> Problem {
        const auto first = at_;
        while (at_ < text_.size() && NameByte(text_[at_])) ++at_;
        if (at_ - first > maximumNameBytes) return Malformed("a name is too long");
        out = tolerant ? Lowered(text_.substr(first, at_ - first)) : std::string(text_.substr(first, at_ - first));
        return std::nullopt;
    };
    if (auto problem = name(token.name)) return problem;
    token.kind = Token::Kind::start;
    for (;;) {
        const auto before = at_;
        while (at_ < text_.size() && Space(text_[at_])) ++at_;
        if (at_ >= text_.size()) return Truncated();
        if (text_[at_] == '>') {
            ++at_;
            return open(token.name);
        }
        if (text_[at_] == '/') {
            if (at_ + 1 >= text_.size()) return Truncated();
            if (text_[at_ + 1] == '>') {
                at_ += 2;
                pendingEnd_ = true;
                pendingName_ = token.name;
                return open(token.name);
            }
            if (!tolerant) return Malformed("a stray '/' in a tag");
            ++at_;
            continue;
        }
        if (!NameStart(text_[at_])) {
            if (!tolerant || text_[at_] == '<') return Malformed("an unexpected character in a tag");
            ++at_; // a stray quote or comma between attributes
            tally_.add("stray_markup_characters");
            continue;
        }
        if (!tolerant && before == at_) return Malformed("attributes are not separated by white space");
        if (token.attributes.size() >= maximumAttributes) return Fail("attribute_limit", "An element holds more than 64 attributes.");
        Attribute item;
        if (auto problem = name(item.name)) return problem;
        while (at_ < text_.size() && Space(text_[at_])) ++at_;
        if (at_ >= text_.size()) return Truncated();
        std::string_view raw;
        if (text_[at_] != '=') {
            if (!tolerant) return Malformed("an attribute without a value");
        } else {
            ++at_;
            while (at_ < text_.size() && Space(text_[at_])) ++at_;
            if (at_ >= text_.size()) return Truncated();
            const char quote = text_[at_];
            if (quote == '"' || quote == '\'') {
                const auto end = text_.find(quote, at_ + 1);
                if (end == text_.npos) return Truncated();
                raw = text_.substr(at_ + 1, end - at_ - 1);
                if (!tolerant && raw.find('<') != raw.npos) return Malformed("'<' in an attribute value");
                at_ = end + 1;
            } else {
                if (!tolerant) return Malformed("an unquoted attribute value");
                const auto first = at_;
                while (at_ < text_.size() && !Space(text_[at_]) && text_[at_] != '>') ++at_;
                if (at_ >= text_.size()) return Truncated();
                // "HREF=http://host/>" ends the element; "HREF=http://host/ >" does not.
                if (text_[at_] == '>' && at_ > first && text_[at_ - 1] == '/') --at_;
                raw = text_.substr(first, at_ - first);
                tally_.add("unquoted_attributes");
            }
        }
        if (token.attribute(item.name)) {
            if (!tolerant) return Malformed("a repeated attribute");
            tally_.add("repeated_attributes_dropped");
            continue;
        }
        if (auto problem = references(raw, true, item.value)) return problem;
        token.attributes.push_back(std::move(item));
    }
}
Problem XmlReader::next(Token& token) {
    const bool tolerant = mode_ == Mode::tolerant;
    token.attributes.clear();
    token.name.clear();
    token.text.clear();
    if (pendingEnd_) {
        pendingEnd_ = false;
        token.kind = Token::Kind::end;
        token.name = pendingName_;
        return close(pendingName_);
    }
    if (at_ == 0 && !tolerant && (text_.find("\xEF\xBF\xBE") != text_.npos || text_.find("\xEF\xBF\xBF") != text_.npos))
        return Malformed("a character that XML does not admit");
    for (;;) {
        if (at_ >= text_.size()) {
            if (!tolerant && (!open_.empty() || !rootSeen_)) return Truncated();
            token.kind = Token::Kind::finish;
            return std::nullopt;
        }
        const auto rest = text_.substr(at_);
        if (rest.starts_with("<!--")) {
            const auto end = rest.find(tolerant ? "-->" : "--", 4);
            if (end == rest.npos) return Truncated();
            if (!tolerant && (end + 2 >= rest.size() || rest[end + 2] != '>'))
                return end + 2 >= rest.size() ? Truncated() : Malformed("'--' inside a comment");
            at_ += end + 3;
            tally_.add("comments_dropped");
            continue;
        }
        if (rest.starts_with("<?")) {
            const auto end = rest.find("?>", 2);
            if (end == rest.npos) return Truncated();
            if (!tolerant && at_ != 0 && Begins(rest.substr(2), "xml") && rest.size() > 5 && (Space(rest[5]) || rest[5] == '?'))
                return Malformed("an XML declaration that is not at the start");
            at_ += end + 2;
            continue;
        }
        if (rest.starts_with("<![CDATA[")) {
            const auto end = rest.find("]]>", 9);
            if (end == rest.npos) return Truncated();
            if (!tolerant && open_.empty()) return Malformed("text outside the root element");
            const auto raw = rest.substr(9, end - 9);
            token.kind = Token::Kind::text;
            token.text.reserve(raw.size());
            for (std::size_t i = 0; i < raw.size(); ++i)
                if (raw[i] != '\r') token.text += raw[i];
                else if (i + 1 >= raw.size() || raw[i + 1] != '\n') token.text += '\n';
            at_ += end + 3;
            return std::nullopt;
        }
        if (rest.starts_with("<!")) {
            if (rest.size() < 9) return Truncated();
            return Begins(rest, "<!doctype") ? Fail("doctype", "Playlists with a document type declaration are not accepted.")
                                             : Malformed("an unknown declaration");
        }
        if (rest.starts_with("</")) return endTag(token);
        if (rest.front() == '<') {
            if (rest.size() == 1) return Truncated();
            if (NameStart(rest[1])) return startTag(token);
            if (!tolerant) return Malformed("a stray '<'");
        }
        const auto end = std::min(rest.find('<', 1), rest.size());
        const auto raw = rest.substr(0, end);
        at_ += end;
        if (!tolerant && open_.empty()) {
            if (Trim(raw).empty()) continue;
            return rootSeen_ ? Malformed("text after the root element") : Fail("wrong_format", "The source is not an XML playlist.");
        }
        if (!tolerant && raw.find("]]>") != raw.npos) return Malformed("']]>' in text");
        token.kind = Token::Kind::text;
        return references(raw, false, token.text);
    }
}
} // namespace arken::fmt::playlist::detail
