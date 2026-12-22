#pragma once
#include "arken_fmt_markupr_v1/markupr.hpp"
#include <initializer_list>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace arken::fmt::markupr::detail {
namespace doc = arken::document::v1;
using Kind = doc::BlockKind;
using sv = std::string_view;
using Runs = std::vector<doc::Run>;
using Lines = std::vector<sv>;
inline constexpr std::size_t npos = sv::npos;
inline constexpr unsigned maximumDepth = 24; // nested blocks and nested inline markup

struct Stop { Error error; };
struct Style { bool bold = false, italic = false; sv link; };

struct Item { unsigned level = 0; bool ordered = false; bool placed = false; std::size_t index = 0; };
// Where a block is placed: inside a list item, a quotation, or neither.
struct Context { Item* item = nullptr; bool quote = false; unsigned level = 0; unsigned depth = 0; };

class Builder {
public:
    Builder(const Limits& limits, std::uint64_t sourceBytes);
    Counts c;
    doc::Document document;
    void work(std::uint64_t steps) {
        if (steps > budget_) throw Stop{Error::complexity_limit};
        budget_ -= steps;
    }
    void items(std::uint64_t count = 1);
    void text(std::uint64_t bytes);
    [[nodiscard]] std::uint64_t textLeft() const noexcept { return text_; }
    void hold(std::size_t lines);
    void release(std::size_t lines) noexcept { lines_ += lines; }

    // Appends text; ' ' is soft white space and '\n' a hard break.
    void put(Runs& out, sv text, const Style& style);
    // White space collapsed and trimmed at the edges and around breaks; equal neighbours merged.
    void tidy(Runs& runs);
    [[nodiscard]] Item item(const Context& context, bool ordered);
    [[nodiscard]] static Context inside(Item& item, const Context& context);
    void place(Item& item); // makes sure the item exists even without text
    void paragraph(Runs runs, const Context& context);
    void heading(std::size_t level, Runs runs);
    void code(std::string text, sv language, const Context& context);
    void table(std::vector<doc::Row> rows, const Context& context);
    void rule(const Context& context);
    [[nodiscard]] bool visible() const noexcept { return visible_; }

private:
    void push(doc::Block block, const Context& context);
    Limits limits_;
    std::uint64_t budget_, items_, text_, lines_;
    bool visible_ = false;
};
// Lines held by a nested block, released with it.
class Region {
public:
    explicit Region(Builder& builder) : builder_(builder) {}
    Region(const Region&) = delete;
    Region& operator=(const Region&) = delete;
    ~Region() { builder_.release(lines.size()); }
    void add(sv line) { builder_.hold(1); lines.push_back(line); builder_.work(1); }
    void trimEnd();
    void dedent(std::size_t from = 0); // removes the common indentation of lines[from...]
    Lines lines;
private:
    Builder& builder_;
};
// Collects blocks apart from the document and turns them into the runs of one table cell.
class Subdocument {
public:
    explicit Subdocument(Builder& builder) : builder_(builder), counts_(builder.c) { document_.blocks.swap(builder_.document.blocks); }
    Subdocument(const Subdocument&) = delete;
    Subdocument& operator=(const Subdocument&) = delete;
    ~Subdocument() { document_.blocks.swap(builder_.document.blocks); }
    [[nodiscard]] doc::Cell flatten(); // paragraphs, items and code on lines of their own
private:
    Builder& builder_;
    Counts counts_;
    doc::Document document_;
};
// Cells of a table with row and column spans filled by empty cells.
class Grid {
public:
    explicit Grid(Builder& builder) : builder_(builder) {}
    void row();
    void cell(doc::Cell cell, std::size_t columns = 1, std::size_t rows = 1);
    [[nodiscard]] std::size_t column() const noexcept { return rows_.empty() ? 0 : rows_.back().size(); }
    [[nodiscard]] std::size_t rowCount() const noexcept { return rows_.size(); }
    [[nodiscard]] std::vector<doc::Row> finish();
    void fill(); // skips positions held by a span from above
    void finishRow(); // a short row is padded up to the last span that covers it
private:
    Builder& builder_;
    std::vector<doc::Row> rows_;
    std::vector<std::size_t> held_; // per column: rows still covered from above
};

[[nodiscard]] inline bool digit(char c) noexcept { return c >= '0' && c <= '9'; }
[[nodiscard]] inline bool alpha(char c) noexcept { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
[[nodiscard]] inline bool alnum(char c) noexcept { return digit(c) || alpha(c); }
[[nodiscard]] inline bool high(char c) noexcept { return static_cast<unsigned char>(c) >= 0x80; }
[[nodiscard]] inline bool space(char c) noexcept { return c == ' ' || c == '\t' || c == '\n'; }
[[nodiscard]] inline bool punct(char c) noexcept { return c > ' ' && c < 0x7f && !alnum(c); }
[[nodiscard]] inline char lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }
[[nodiscard]] sv trim(sv) noexcept;
[[nodiscard]] sv trimRight(sv) noexcept;
[[nodiscard]] inline bool blank(sv s) noexcept { return trim(s).empty(); }
[[nodiscard]] std::size_t indent(sv) noexcept;
[[nodiscard]] std::string lowered(sv);
[[nodiscard]] bool same(sv a, sv lowercase) noexcept; // ASCII case-insensitive
[[nodiscard]] bool starts(sv text, sv lowercase) noexcept;
[[nodiscard]] inline bool begins(sv text, sv prefix) noexcept { return text.substr(0, prefix.size()) == prefix; }
[[nodiscard]] std::size_t findCi(sv text, sv lowercase, std::size_t from) noexcept;
[[nodiscard]] Lines split(Builder&, sv text);
[[nodiscard]] std::string join(Builder&, const Lines&, std::size_t from, std::size_t to, char separator = '\n');
[[nodiscard]] bool allOf(sv text, char c) noexcept; // non-empty and only c
[[nodiscard]] bool wordBefore(sv text, std::size_t at) noexcept; // a letter, digit or non-ASCII letter ends at `at`
[[nodiscard]] bool wordAt(sv text, std::size_t at) noexcept;
[[nodiscard]] char32_t decodeAt(sv text, std::size_t at, std::size_t& length) noexcept; // valid UTF-8 only
[[nodiscard]] char32_t decodeBefore(sv text, std::size_t at) noexcept;
void appendUtf8(std::string&, char32_t);
[[nodiscard]] unsigned columns(char32_t) noexcept; // 0, 1 or 2 character cells
[[nodiscard]] std::size_t width(sv) noexcept;
// Length of "http://", "mailto:" ... at a position, 0 when there is none.
[[nodiscard]] std::size_t scheme(sv text, std::size_t at) noexcept;
// End of a bare address starting at `at`; `stops` are extra characters that end it.
[[nodiscard]] std::size_t addressEnd(sv text, std::size_t at, sv stops = {}) noexcept;
[[nodiscard]] bool absolute(sv target) noexcept; // any "scheme:"
// Character reference at '&': appends the character and returns its length, or 0.
[[nodiscard]] std::size_t reference(sv text, std::size_t at, std::string& out);
[[nodiscard]] std::string decoded(sv text); // every character reference resolved
struct Tag { sv name, attributes; bool closing = false, selfClosing = false; std::size_t length = 0; };
[[nodiscard]] Tag tagAt(sv text, std::size_t at) noexcept; // length 0 when there is none
[[nodiscard]] bool oneOf(sv name, std::initializer_list<sv> names); // names in lower case
[[nodiscard]] bool htmlName(sv name); // tags removed from text; any other <word> is text
[[nodiscard]] std::string attribute(sv attributes, sv name); // value of name="value"
[[nodiscard]] bool separates(sv name); // tags whose contents must not run into the text beside them
[[nodiscard]] std::string imageText(const Tag&); // alternative text or address of an HTML image
[[nodiscard]] std::size_t number(sv text, std::size_t fallback, std::size_t maximum) noexcept;
[[nodiscard]] std::vector<std::vector<std::string>> csv(Builder&, sv text, char separator);

void ReadRst(Builder&, sv);
void ReadOrg(Builder&, sv);
void ReadMediawiki(Builder&, sv);
void ReadAsciidoc(Builder&, sv);
void ReadTextile(Builder&, sv);
} // namespace arken::fmt::markupr::detail
