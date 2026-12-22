#pragma once
#include "detail.hpp"

// Bounded pull parser for the XML playlist formats. No DTD, no external or declared
// entities. Iterative: nesting is an explicit, limited stack.
namespace arken::fmt::playlist::detail {
struct Attribute { std::string name, value; };
struct Token {
    enum class Kind : std::uint32_t { start, end, text, finish } kind = Kind::finish;
    std::string name;                  // start, end; lowercase in tolerant mode
    std::vector<Attribute> attributes; // start
    std::string text;                  // text, entities resolved; whitespace-only text is delivered too
    [[nodiscard]] const std::string* attribute(std::string_view name) const noexcept;
};
class XmlReader {
public:
    enum class Mode : std::uint32_t {
        strict,     // well-formed XML 1.0 or a failure
        ampersands, // strict, but an '&' that starts no known reference is literal text
        tolerant    // ASX: case-insensitive names, unquoted values, no nesting rules, literal '&'
    };
    XmlReader(std::string_view text, Mode mode, Tally& tally) : text_(text), mode_(mode), tally_(tally) {}
    // An empty element is delivered as a start and an end token.
    [[nodiscard]] Problem next(Token&);
    [[nodiscard]] std::string_view rest() const noexcept { return text_.substr(at_); } // not read yet

private:
    [[nodiscard]] Problem references(std::string_view raw, bool attribute, std::string& out);
    [[nodiscard]] Problem startTag(Token&);
    [[nodiscard]] Problem endTag(Token&);
    [[nodiscard]] Problem open(const std::string& name);
    [[nodiscard]] Problem close(std::string_view name);
    std::string_view text_;
    std::size_t at_ = 0;
    Mode mode_;
    Tally& tally_;
    std::vector<std::string> open_;
    bool rootSeen_ = false;
    bool pendingEnd_ = false;
    std::string pendingName_;
};
} // namespace arken::fmt::playlist::detail
