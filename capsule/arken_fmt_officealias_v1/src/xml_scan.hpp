#pragma once
#include <cstdint>
#include <string_view>
#include <vector>

// Bounded XML tokenizer over one buffer, used to find elements and attribute values by
// position so they can be replaced in place. It checks tag syntax, balance and depth,
// refuses declarations (DOCTYPE, ENTITY) and never expands anything; the extractors parse
// the result again with full well-formedness checks.
namespace arken::fmt::officealias::detail {
enum class Token : std::uint8_t { start, empty, close, text, end, malformed, declaration, too_deep };
struct Attribute {
    std::string_view name, value; // value is the raw text between the quotes
};
[[nodiscard]] inline bool XmlSpace(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
[[nodiscard]] inline std::string_view Prefix(std::string_view qname) noexcept {
    const auto colon = qname.find(':');
    return colon == std::string_view::npos ? std::string_view{} : qname.substr(0, colon);
}
[[nodiscard]] inline std::string_view Local(std::string_view qname) noexcept {
    const auto colon = qname.find(':');
    return colon == std::string_view::npos ? qname : qname.substr(colon + 1);
}

class XmlScanner {
public:
    static constexpr std::size_t maximumDepth = 256;
    static constexpr std::size_t maximumAttributes = 256;
    explicit XmlScanner(std::string_view source) : s_(source), at_(source.starts_with("\xEF\xBB\xBF") ? 3 : 0) {}
    // Position and qualified name of the current start, empty or close tag; [begin, end) of any token.
    std::size_t begin = 0, end = 0;
    std::string_view name;
    std::vector<Attribute> attributes;
    // Depth of the current element: 0 for the root's own tags.
    std::size_t depth = 0;

    [[nodiscard]] Token next() {
        for (;;) {
            begin = at_;
            if (at_ >= s_.size()) return open_.empty() && rootSeen_ ? Token::end : Token::malformed;
            if (s_[at_] != '<') {
                auto stop = s_.find('<', at_);
                if (stop == std::string_view::npos) stop = s_.size();
                const bool outside = open_.empty();
                for (auto i = at_; outside && i < stop; ++i)
                    if (!XmlSpace(s_[i])) return Token::malformed;
                end = at_ = stop;
                if (outside) continue;
                return Token::text;
            }
            const auto rest = s_.substr(at_);
            if (rest.starts_with("<!--")) {
                if (!skipTo("-->", 4)) return Token::malformed;
                continue;
            }
            if (rest.starts_with("<?")) {
                if (!skipTo("?>", 2)) return Token::malformed;
                continue;
            }
            if (rest.starts_with("<![CDATA[")) {
                if (open_.empty() || !skipTo("]]>", 9)) return Token::malformed;
                end = at_;
                return Token::text;
            }
            if (rest.starts_with("<!")) return Token::declaration;
            return rest.starts_with("</") ? closeTag() : startTag();
        }
    }

private:
    bool skipTo(std::string_view mark, std::size_t skip) {
        const auto found = s_.find(mark, at_ + skip);
        if (found == std::string_view::npos) return false;
        at_ = found + mark.size();
        return true;
    }
    std::string_view word() {
        const auto start = at_;
        while (at_ < s_.size() && !XmlSpace(s_[at_]) && s_[at_] != '>' && s_[at_] != '/' && s_[at_] != '=' && s_[at_] != '<'
               && s_[at_] != '"' && s_[at_] != '\'')
            ++at_;
        return s_.substr(start, at_ - start);
    }
    void space() {
        while (at_ < s_.size() && XmlSpace(s_[at_])) ++at_;
    }
    Token closeTag() {
        at_ += 2;
        name = word();
        space();
        if (at_ >= s_.size() || s_[at_] != '>' || open_.empty() || open_.back() != name) return Token::malformed;
        end = ++at_;
        open_.pop_back();
        depth = open_.size();
        return Token::close;
    }
    Token startTag() {
        if (open_.empty() && rootSeen_) return Token::malformed;
        rootSeen_ = true;
        ++at_;
        name = word();
        if (name.empty()) return Token::malformed;
        attributes.clear();
        depth = open_.size();
        for (;;) {
            const auto before = at_;
            space();
            if (at_ >= s_.size()) return Token::malformed;
            if (s_[at_] == '>') {
                end = ++at_;
                if (open_.size() >= maximumDepth) return Token::too_deep;
                open_.push_back(name);
                return Token::start;
            }
            if (s_.substr(at_, 2) == "/>") {
                end = at_ += 2;
                return Token::empty;
            }
            if (before == at_ || attributes.size() >= maximumAttributes) return Token::malformed;
            Attribute attribute;
            attribute.name = word();
            space();
            if (attribute.name.empty() || at_ >= s_.size() || s_[at_] != '=') return Token::malformed;
            ++at_;
            space();
            if (at_ >= s_.size() || (s_[at_] != '"' && s_[at_] != '\'')) return Token::malformed;
            const auto quote = s_[at_++];
            const auto stop = s_.find(quote, at_);
            if (stop == std::string_view::npos) return Token::malformed;
            attribute.value = s_.substr(at_, stop - at_);
            if (attribute.value.find('<') != std::string_view::npos) return Token::malformed;
            at_ = stop + 1;
            attributes.push_back(attribute);
        }
    }
    std::string_view s_;
    std::size_t at_ = 0;
    std::vector<std::string_view> open_;
    bool rootSeen_ = false;
};
}
