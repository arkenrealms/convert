#pragma once
#include "arken_fmt_xml_v1/xml.hpp"

// Private: the flat parsed document shared by the parser, the mapping and the writer.
namespace arken::fmt::xml::detail {
struct Fail {
    Error error;
    std::uint64_t line = 0;
};
struct Slice {
    std::uint32_t at = 0, size = 0; // into Document::pool
};
enum class EventKind : std::uint8_t { start, end, text, cdata, comment, instruction, doctype };
// Event flags. text: explicitText. start: the rest.
inline constexpr std::uint8_t explicitText = 1; // whitespace that a reference or CDATA wrote on purpose
inline constexpr std::uint8_t keepText = 2;     // the element's character data is content, not formatting
inline constexpr std::uint8_t indentable = 4;   // whitespace may be added between the element's children
inline constexpr std::uint8_t hasElements = 8;
struct Event {
    EventKind kind = EventKind::text;
    std::uint8_t flags = 0;
    std::uint16_t attributeCount = 0;
    std::uint32_t firstAttribute = 0;
    Slice name;    // start/end: name; instruction: target; doctype: name
    Slice content; // text/cdata/comment/instruction data; doctype: external identifier as written
};
struct Attribute {
    Slice name, value;
};
struct Document {
    std::string pool;
    std::vector<Event> events;
    std::vector<Attribute> attributes;
    std::string standalone; // "", "yes" or "no"
    [[nodiscard]] std::string_view view(Slice s) const noexcept { return std::string_view(pool).substr(s.at, s.size); }
};
// Upper bound of what one parsed item costs in memory (vector growth included).
inline constexpr std::uint64_t eventCost = 2 * sizeof(Event), attributeCost = 2 * sizeof(Attribute);

[[nodiscard]] constexpr bool IsSpace(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
[[nodiscard]] bool IsWhitespace(std::string_view) noexcept;
[[nodiscard]] bool IsChar(char32_t) noexcept;
[[nodiscard]] bool IsNameStart(char32_t) noexcept;
[[nodiscard]] bool IsNameChar(char32_t) noexcept;
// Decodes one scalar at `at` and advances; false on malformed UTF-8.
[[nodiscard]] bool NextScalar(std::string_view, std::size_t& at, char32_t&) noexcept;
void PutScalar(std::string&, char32_t);
[[nodiscard]] bool IsName(std::string_view) noexcept; // production Name, valid UTF-8

// Throws Fail. `used` receives the model bytes the document accounts for.
[[nodiscard]] Document Parse(Bytes, const Limits&, bool preserveWhitespace, Statistics&, std::uint64_t& used);
// Sets the start-event flags from the content of each element (iterative).
void Classify(Document&, bool preserveWhitespace);
void CountUndeclaredPrefixes(const Document&, Statistics&);
struct Layout {
    std::uint32_t indent = 2;
    bool declaration = true, dropComments = false;
};
[[nodiscard]] std::vector<std::byte> Serialize(const Document&, const Layout&, const Limits&, Statistics&);
} // namespace arken::fmt::xml::detail
