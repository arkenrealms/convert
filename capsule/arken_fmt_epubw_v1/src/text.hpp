#pragma once
#include "arken_fmt_epubw_v1/epubw.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Text, link and option policy of the EPUB writer, independent of the package layout.
namespace arken::fmt::epubw::detail {
using Runs = std::vector<arken::document::v1::Run>;
struct Stop { Error error; };

[[nodiscard]] constexpr bool IsSpace(char c) noexcept { return c == ' ' || c == '\t' || c == '\r'; }
// Same rule as the extractors: blocks holding only spaces, tabs and breaks have no text.
[[nodiscard]] bool HasText(const Runs& runs) noexcept;

// Appends to one content document while keeping the package under its expanded budget.
class Sink {
public:
    explicit Sink(std::uint64_t maximum) : maximum_(maximum) {}
    void markup(std::string_view text) { reserve(text.size()); body_ += text; }
    // Escaped character data; returns the number of characters replaced by U+FFFD.
    std::uint64_t text(std::string_view value);
    void attribute(std::string_view value);
    [[nodiscard]] std::uint64_t size() const noexcept { return body_.size(); }
    // Moves the body out and charges `extra` more bytes plus the body to the budget.
    [[nodiscard]] std::string take(std::uint64_t extra);
private:
    void reserve(std::uint64_t bytes) const {
        if (bytes > maximum_ - used_ || body_.size() > maximum_ - used_ - bytes) throw Stop{Error::content_limit};
    }
    std::string body_;
    std::uint64_t maximum_, used_ = 0;
};

struct Link {
    std::string target;
    bool normalized = false;
};
// The absolute http, https, ftp, mailto or tel URL to write, or nothing when the target must
// become plain text: relative references (they would name parts of the book that do not
// exist), other schemes, a missing or malformed host, control characters or invalid UTF-8.
[[nodiscard]] std::optional<Link> AdmitLink(std::string_view raw);

// Table-of-contents label: one line, single spaces, at most 256 characters. Empty when
// nothing visible remains.
struct Label {
    std::string text; // Valid UTF-8 that XML can carry.
    bool shortened = false;
};
[[nodiscard]] Label MakeLabel(const Runs& runs);

[[nodiscard]] std::string Escaped(std::string_view text);
// Collapses white space and validates; nothing when empty, too long, or not XML text.
[[nodiscard]] std::optional<std::string> MetadataText(std::string_view raw);
[[nodiscard]] bool ValidLanguage(std::string_view tag) noexcept;
[[nodiscard]] bool RightToLeft(std::string_view tag);
[[nodiscard]] bool ValidTimestamp(std::string_view text) noexcept;
// A code language usable as a class token.
[[nodiscard]] bool ValidCodeLanguage(std::string_view language) noexcept;
}
