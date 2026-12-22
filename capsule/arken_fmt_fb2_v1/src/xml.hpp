#pragma once
#include "../fb2.hpp"

// Private: decoding of the source bytes to UTF-8 and a push XML 1.0 reader with an explicit
// element stack. Failures are thrown as Fail and caught at the public boundary.
namespace arken::fmt::fb2::detail {
struct Fail {
    Error error;
};
struct SourceText {
    std::string text; // valid UTF-8, LF line ends, no byte order mark, only characters XML allows
    std::string encoding;
    bool declarationIgnored = false;
};
[[nodiscard]] SourceText DecodeSource(std::span<const std::byte>);

void AppendUtf8(std::string&, char32_t);
// Reads one character at `at` and advances; returns false on malformed UTF-8.
[[nodiscard]] bool NextUtf8(std::string_view, std::size_t& at, char32_t&) noexcept;
[[nodiscard]] constexpr bool XmlCharacter(char32_t c) noexcept {
    return c == 9 || c == 10 || c == 13 || (c >= 0x20 && c < 0xd800) || (c >= 0xe000 && c <= 0xfffd)
        || (c >= 0x10000 && c <= 0x10ffff);
}
[[nodiscard]] constexpr bool Space(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

struct Attribute {
    std::string_view name;  // as written, with any prefix
    std::string_view local; // after the last colon
    std::string value;
};
class Handler {
public:
    virtual ~Handler() = default;
    virtual void Start(std::string_view local, std::span<const Attribute>) = 0;
    virtual void End() = 0;
    virtual void Text(std::string_view) = 0; // any number of pieces
};
// Returns the number of HTML named entities that were resolved.
std::uint64_t ParseXml(std::string_view, const Limits&, Handler&);
}
