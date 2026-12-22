#pragma once
#include "arken_fmt_pptxw_v1/pptxw.hpp"
#include <optional>

// Text preparation: runs flattened to one string with format spans, estimated line
// breaking, and link target validation. Integer arithmetic only.
namespace arken::fmt::pptxw::detail {
struct Span {
    std::size_t end = 0; // Byte offset past the span; it starts where the previous one ends.
    bool bold = false, italic = false;
    std::string link;    // Validated and percent-encoded; empty for none.
};
struct Rich {
    std::string text; // LF line breaks only.
    std::vector<Span> spans;
    [[nodiscard]] bool blank() const noexcept { return text.find_first_not_of(" \t\n") == std::string::npos; }
    void add(std::string_view part, bool bold, bool italic, const std::string& link);
};
struct Line { std::size_t begin = 0, end = 0; }; // The LF that ended a line is in no line.

enum class Shape : std::uint8_t { rich, code }; // code: formatting and links are ignored.
[[nodiscard]] Rich Flatten(const std::vector<arken::document::v1::Run>& runs, Shape shape, Report& report);

// http, https and mailto targets that form a usable URI; nullopt otherwise.
[[nodiscard]] std::optional<std::string> EncodeLink(std::string_view target);

struct Measure {
    std::int64_t widthEmu = 0;
    std::int64_t size = 1800; // Hundredths of a point.
    bool monospace = false, bold = false;
};
// Greedy estimated line breaking; at least one line, lines cover the text in order.
// Stops with more than `maximumLines` lines once the text needs more.
[[nodiscard]] std::vector<Line> Wrap(const Rich& text, const Measure& measure, std::size_t maximumLines);
// Estimated width of the longest unwrapped line, at most `cap`.
[[nodiscard]] std::int64_t NaturalWidth(const Rich& text, const Measure& measure, std::int64_t cap);
[[nodiscard]] constexpr std::int64_t LineHeight(std::int64_t size) noexcept { return size * 155; } // 1.22 em in EMU

[[nodiscard]] std::size_t CodePoints(std::string_view text) noexcept; // Invalid bytes count one each.
[[nodiscard]] std::size_t PrefixOf(std::string_view text, std::size_t codePoints) noexcept;
[[nodiscard]] bool RightToLeft(std::string_view text) noexcept; // By the first strong character.
} // namespace arken::fmt::pptxw::detail
