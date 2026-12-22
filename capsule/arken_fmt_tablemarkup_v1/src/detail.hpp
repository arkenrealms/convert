#pragma once
#include "arken_fmt_tablemarkup_v1/tablemarkup.hpp"
#include <algorithm>
#include <cstring>

namespace arken::fmt::tablemarkup::detail {
struct Failure { Error error; };
[[noreturn]] inline void Fail(Error error) { throw Failure{error}; }

inline char Lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
inline bool Alpha(char c) noexcept { c = Lower(c); return c >= 'a' && c <= 'z'; }
inline bool Digit(char c) noexcept { return c >= '0' && c <= '9'; }
inline bool Space(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r'; }
inline bool Punctuation(char c) noexcept {
    return (c >= '!' && c <= '/') || (c >= ':' && c <= '@') || (c >= '[' && c <= '`') || (c >= '{' && c <= '~');
}
bool EqualsNoCase(std::string_view, std::string_view lowercase) noexcept;
std::size_t FindNoCase(std::string_view, std::string_view lowercase, std::size_t from) noexcept;
std::string_view TrimSpace(std::string_view) noexcept;
std::string Lowered(std::string_view);

void AppendUtf8(std::string&, char32_t);
bool ValidUtf8(std::string_view) noexcept;
// Decodes the whole source to UTF-8 with LF line ends and without a byte order mark. `html`
// enables the <meta charset> and XML declaration lookup. Names the encoding used.
std::string DecodeSource(std::span<const std::byte>, Charset, bool html, std::string_view& used);

// A character reference at s[at] == '&'. Appends its text to `out` and returns the number of
// bytes consumed, or 0 when there is none (the caller then keeps the ampersand).
enum class References : std::uint8_t { html, attribute, markdown };
std::size_t DecodeReference(std::string_view s, std::size_t at, References, std::string& out);

bool IsJsonNumber(std::string_view) noexcept;
TableCell MakeCell(std::string text, bool infer);

// Budget of the table under construction.
class Budget {
public:
    explicit Budget(const Limits& limits) : limits_(limits) {}
    // Before one more cell holding `text` bytes joins a row that then has `width` cells.
    void cell(std::uint64_t width, std::uint64_t text) {
        if (width > limits_.maximumColumns) Fail(Error::column_limit);
        if (text > limits_.maximumCellBytes) Fail(Error::cell_size_limit);
        text_ += text;
        columns_ = std::max(columns_, width);
        dense();
    }
    void row() {
        if (++rows_ > limits_.maximumRows) Fail(Error::row_limit);
        dense();
    }
    void width(std::uint64_t columns) {
        if (columns > limits_.maximumColumns) Fail(Error::column_limit);
        columns_ = std::max(columns_, columns);
        dense();
    }
    [[nodiscard]] std::uint64_t columns() const noexcept { return columns_; }

private:
    void dense() const {
        const auto cells = std::max<std::uint64_t>(rows_, 1) * columns_; // both factors are bounded
        if (cells > limits_.maximumCells) Fail(Error::cell_limit);
        if (cells * sizeof(TableCell) + text_ > limits_.maximumModelBytes) Fail(Error::model_limit);
    }
    const Limits& limits_;
    std::uint64_t rows_ = 0, columns_ = 0, text_ = 0;
};

// Start tag attributes this capsule looks at. The first occurrence of a name counts.
struct Attributes {
    bool hidden = false, display = false, preserve = false, selfClosing = false, link = false;
    bool hasColspan = false, hasRowspan = false, hasStyle = false, hasAlt = false, hasType = false;
    std::uint32_t colspan = 1, rowspan = 1; // clamped to 1..1000 and 0..65534 (0: to the end of the row group)
    std::string alt, type;
};
// The tag whose name starts at `at`; returns the position after '>' or npos when it does not end.
std::size_t ParseTag(std::string_view s, std::size_t at, std::string& name, Attributes&);
// The position after a comment starting at s[at] == "<!--", or npos when it does not end.
std::size_t CommentEnd(std::string_view s, std::size_t at) noexcept;

// `text` is UTF-8 with LF line ends. Adds to result.report; the caller finishes it.
void ReadHtmlText(std::string_view text, const ReadOptions&, const Limits&, ReadResult&);
void ReadMarkdownText(std::string_view text, const ReadOptions&, const Limits&, ReadResult&);

inline void Add(Report& report, std::string name, std::uint64_t value) { report.emplace_back(std::move(name), std::to_string(value)); }
inline void AddNonZero(Report& report, std::string name, std::uint64_t value) { if (value) Add(report, std::move(name), value); }
} // namespace arken::fmt::tablemarkup::detail
