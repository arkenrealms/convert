#include "detail.hpp"

namespace arken::fmt::ora::detail {
namespace {
constexpr std::size_t maximumAttributes = 256;
[[noreturn]] void Malformed() { Fail("xml_malformed", "The package's XML description is not well-formed."); }
bool Space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
bool NameChar(char c, bool first) {
    const auto u = static_cast<unsigned char>(c);
    if ((u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || u == '_' || u == ':' || u >= 0x80) return true;
    return !first && ((u >= '0' && u <= '9') || u == '-' || u == '.');
}
bool Character(std::uint32_t c) {
    return c == 9 || c == 10 || c == 13 || (c >= 0x20 && c <= 0xd7ff) || (c >= 0xe000 && c <= 0xfffd) || (c >= 0x10000 && c <= 0x10ffff);
}
void AppendUtf8(std::string& out, std::uint32_t c) {
    const auto put = [&](std::uint32_t v) { out.push_back(static_cast<char>(static_cast<unsigned char>(v))); };
    if (c < 0x80) put(c);
    else if (c < 0x800) { put(0xc0 | c >> 6); put(0x80 | (c & 63)); }
    else if (c < 0x10000) { put(0xe0 | c >> 12); put(0x80 | (c >> 6 & 63)); put(0x80 | (c & 63)); }
    else { put(0xf0 | c >> 18); put(0x80 | (c >> 12 & 63)); put(0x80 | (c >> 6 & 63)); put(0x80 | (c & 63)); }
}

class Parser {
public:
    Parser(std::string_view text, std::uint32_t maximumDepth, const XmlHandler& handler)
        : s_(text), maximumDepth_(maximumDepth), handler_(handler) {}
    void run() {
        if (s_.starts_with("\xef\xbb\xbf")) s_.remove_prefix(3);
        if (s_.starts_with("\xff\xfe") || s_.starts_with("\xfe\xff"))
            Fail("xml_unsupported_encoding", "The package's XML description is UTF-16; only UTF-8 is supported.");
        bool rootSeen = false;
        while (p_ < s_.size()) {
            if (s_[p_] != '<') {
                const auto next = std::min(s_.find('<', p_), s_.size());
                for (; p_ < next; ++p_)
                    if (s_[p_] == '\0' || (open_.empty() && !Space(s_[p_]))) Malformed();
            } else if (at("<!--")) skipPast("-->", 4);
            else if (at("<?")) skipPast("?>", 2);
            else if (at("<![CDATA[")) {
                if (open_.empty()) Malformed();
                skipPast("]]>", 9);
            } else if (at("<!")) {
                if (rootSeen) Malformed();
                doctype();
            } else if (at("</")) endTag();
            else {
                if (rootSeen && open_.empty()) Malformed();
                rootSeen = true;
                startTag();
            }
        }
        if (!rootSeen || !open_.empty()) Malformed();
    }

private:
    bool at(std::string_view token) const { return s_.substr(p_).starts_with(token); }
    void skipPast(std::string_view token, std::size_t opening) {
        const auto found = s_.find(token, p_ + opening);
        if (found == s_.npos) Malformed();
        p_ = found + token.size();
    }
    void space() { while (p_ < s_.size() && Space(s_[p_])) ++p_; }
    char peek() const { return p_ < s_.size() ? s_[p_] : '\0'; }
    std::string_view name() {
        const auto start = p_;
        while (p_ < s_.size() && NameChar(s_[p_], p_ == start)) ++p_;
        if (p_ == start) Malformed();
        return s_.substr(start, p_ - start);
    }
    // External identifiers are ignored; an internal subset could declare entities and is refused.
    void doctype() {
        if (!at("<!DOCTYPE")) Malformed();
        char quote = 0;
        for (; p_ < s_.size(); ++p_) {
            const char c = s_[p_];
            if (quote) { if (c == quote) quote = 0; }
            else if (c == '"' || c == '\'') quote = c;
            else if (c == '[') Fail("xml_unsupported_doctype", "The package's XML description declares its own document type, which is not supported.");
            else if (c == '>') { ++p_; return; }
        }
        Malformed();
    }
    void endTag() {
        p_ += 2;
        const auto closing = name();
        space();
        if (open_.empty() || closing != open_.back() || peek() != '>') Malformed();
        ++p_;
        if (handler_.end) handler_.end(static_cast<std::uint32_t>(open_.size()));
        open_.pop_back();
    }
    std::string value() {
        const char quote = peek();
        if (quote != '"' && quote != '\'') Malformed();
        const auto end = s_.find(quote, ++p_);
        if (end == s_.npos) Malformed();
        const auto raw = s_.substr(p_, end - p_);
        p_ = end + 1;
        std::string out;
        out.reserve(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i) {
            const char c = raw[i];
            if (c == '<' || c == '\0') Malformed();
            if (c != '&') { out.push_back(Space(c) ? ' ' : c); continue; }
            const auto stop = raw.substr(i, 12).find(';');
            if (stop == raw.npos) Malformed();
            reference(raw.substr(i + 1, stop - 1), out);
            i += stop;
        }
        return out;
    }
    static void reference(std::string_view entity, std::string& out) {
        if (entity == "amp") out.push_back('&');
        else if (entity == "lt") out.push_back('<');
        else if (entity == "gt") out.push_back('>');
        else if (entity == "quot") out.push_back('"');
        else if (entity == "apos") out.push_back('\'');
        else {
            if (entity.size() < 2 || entity[0] != '#') Malformed();
            const bool hex = entity[1] == 'x';
            entity.remove_prefix(hex ? 2 : 1);
            std::uint32_t code = 0;
            const auto parsed = std::from_chars(entity.data(), entity.data() + entity.size(), code, hex ? 16 : 10);
            if (parsed.ec != std::errc{} || parsed.ptr != entity.data() + entity.size() || !Character(code)) Malformed();
            AppendUtf8(out, code);
        }
    }
    void startTag() {
        ++p_;
        const auto element = name();
        std::vector<XmlAttribute> attributes;
        for (;;) {
            const auto before = p_;
            space();
            if (peek() == '>' || at("/>")) break;
            if (p_ == before) Malformed();
            XmlAttribute attribute;
            attribute.name = name();
            space();
            if (peek() != '=') Malformed();
            ++p_;
            space();
            attribute.value = value();
            for (const auto& other : attributes)
                if (other.name == attribute.name) Malformed();
            if (attributes.size() == maximumAttributes) Fail("limit_exceeded", "The package's XML description has an element with too many attributes.");
            attributes.push_back(std::move(attribute));
        }
        if (open_.size() >= maximumDepth_) Fail("limit_exceeded", "The package's XML description is nested too deeply.");
        open_.push_back(element);
        const auto depth = static_cast<std::uint32_t>(open_.size());
        handler_.start(element, attributes, depth);
        if (peek() == '/') {
            p_ += 2;
            if (handler_.end) handler_.end(depth);
            open_.pop_back();
        } else ++p_;
    }

    std::string_view s_;
    std::size_t p_ = 0;
    std::uint32_t maximumDepth_;
    const XmlHandler& handler_;
    std::vector<std::string_view> open_;
};
}
void ParseXml(std::string_view text, std::uint32_t maximumDepth, const XmlHandler& handler) {
    Parser(text, maximumDepth, handler).run();
}
} // namespace arken::fmt::ora::detail
