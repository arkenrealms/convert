#pragma once
#include "internal.hpp"

// Bounded, namespace-aware XML 1.0 pull reader: no DTD, no external or custom entities,
// strict well-formedness, no recursion.
namespace arken::fmt::l10n::detail {
[[nodiscard]] std::string XmlText(Bytes); // decoded to UTF-8 by BOM or declaration

class XmlReader {
public:
    enum class Event { start, end, text, comment, done };
    struct Attribute {
        std::string_view prefix, name;
        std::string value;
    };
    // `text` must outlive the reader.
    explicit XmlReader(std::string_view text);
    Event next();
    // Current element (start and end) and its attributes (start).
    [[nodiscard]] std::string_view name() const noexcept { return name_; }
    [[nodiscard]] std::string_view space() const { return uris_[space_]; }
    [[nodiscard]] const std::vector<Attribute>& attributes() const noexcept { return attributes_; }
    [[nodiscard]] const std::string* attribute(std::string_view name, std::string_view prefix = {}) const noexcept;
    // An attribute of the current start tag in a namespace whose URI begins with `uri`.
    [[nodiscard]] const std::string* attributeIn(std::string_view name, std::string_view uri) const;
    [[nodiscard]] const std::string& text() const noexcept { return text_; } // text and comment
    [[nodiscard]] std::size_t depth() const noexcept { return stack_.size(); }
    // Like next(), for places that hold only elements: comments and stray text are counted and passed over.
    Event child(Counts&);
    // Comments that content() passed over.
    [[nodiscard]] std::uint64_t innerComments() const noexcept { return innerComments_; }
    [[nodiscard]] std::uint64_t instructions() const noexcept { return instructions_; }
    // After a start event: consume everything up to and including the matching end.
    void skip();
    // After a start event: the element's text without comments; every child element is entered
    // and added to `elements`.
    [[nodiscard]] std::string content(std::uint64_t& elements);

private:
    struct Open {
        std::string_view qualified;
        std::size_t space, bindings;
    };
    struct Binding {
        std::string_view prefix;
        std::size_t uri;
    };
    [[noreturn]] void malformed(const char* what) const;
    std::string_view takeName();
    void spaces();
    void decode(std::string_view raw, bool attribute, std::string& out) const;
    [[nodiscard]] std::size_t resolve(std::string_view prefix) const;
    Event startTag();
    Event endTag();
    Event closeElement();

    std::string_view s_;
    std::size_t at_ = 0;
    std::vector<Open> stack_;
    std::vector<Binding> bindings_;
    std::vector<std::string> uris_;
    std::vector<Attribute> attributes_;
    std::string text_;
    std::string_view name_;
    std::size_t space_ = 0;
    std::uint64_t instructions_ = 0, innerComments_ = 0;
    bool emptyElement_ = false, rootSeen_ = false;
};
void WriteXml(Out&, std::string_view text, bool attribute = false);
// Comment text made safe for <!-- -->; counts changes as "comments_adjusted".
void WriteXmlComment(Out&, std::string_view indent, std::string_view text, Counts&);
[[nodiscard]] std::string XmlRootName(std::string_view text); // for sniffing: local name or ""
} // namespace arken::fmt::l10n::detail
