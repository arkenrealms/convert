#pragma once
#include "arken_fmt_texw_v1/texw.hpp"
#include <optional>

namespace arken::fmt::texw::detail {
namespace document = arken::document::v1;

struct Abort { Error error; };

// Every output byte goes through this bound, so escaping can never outgrow the budget.
class Out {
public:
    explicit Out(std::uint64_t limit) : limit_(limit) {}
    void put(std::string_view s) {
        if (s.size() > limit_ - text_.size()) throw Abort{Error::output_limit};
        text_.append(s);
    }
    void put(char c) { put(std::string_view(&c, 1)); }
    void repeat(char c, std::size_t n) {
        if (n > limit_ - text_.size()) throw Abort{Error::output_limit};
        text_.append(n, c);
    }
    void dropLast() { text_.pop_back(); }
    [[nodiscard]] bool empty() const noexcept { return text_.empty(); }
    [[nodiscard]] char last() const noexcept { return text_.empty() ? '\n' : text_.back(); }
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
    [[nodiscard]] std::string take() noexcept { return std::move(text_); }

private:
    std::uint64_t limit_;
    std::string text_; // size() <= limit_ always
};

struct Style {
    bool bold = false, italic = false;
    int link = -1; // index into Inline::links
    bool operator==(const Style&) const = default;
};
// Text is valid UTF-8; the only ASCII whitespace is single ' ' and '\n' (a hard line break),
// never at the edges of the whole and never next to each other. Whitespace carries a style
// only when that markup stays open from one neighbour to the other.
struct Span {
    Style style;
    std::string text;
};
struct Inline {
    std::vector<Span> spans;
    std::vector<std::string> links; // percent-encoded: only URI characters, no space, quote or brace
    bool breaks = false;
    std::uint64_t length = 0;       // characters
    [[nodiscard]] bool empty() const noexcept { return spans.empty(); }
};
using Row = std::vector<Inline>;
struct Table {
    std::vector<Row> rows;
    std::size_t columns = 0;
    bool header = false;
};

// Decodes the character at `at` of valid UTF-8 and advances.
[[nodiscard]] char32_t Next(std::string_view text, std::size_t& at) noexcept;
void AppendUtf8(std::string& out, char32_t c);
[[nodiscard]] inline bool AsciiLetter(char32_t c) { return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z'); }
[[nodiscard]] inline bool AsciiDigit(char32_t c) { return c >= U'0' && c <= U'9'; }
[[nodiscard]] Inline PlainInline(std::string_view text); // validated option text
// Tabs become spaces up to the next 8-column stop.
[[nodiscard]] std::string ExpandTabs(const std::string& code, std::uint64_t limit, Counts& counts);

// Walks blocks, owns list and quotation nesting; the subclasses only spell constructs.
class Writer {
public:
    Writer(const Options& options, const Limits& limits) : options_(options), limits_(limits), out_(limits.maximumOutputBytes) {}
    virtual ~Writer() = default;
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;
    [[nodiscard]] std::string run(const document::Document& source);
    [[nodiscard]] Counts& counts() noexcept { return counts_; }

protected:
    struct List { bool ordered = false; std::uint64_t number = 0; };
    virtual void begin(const document::Document&) {}
    virtual void beforeBlock() = 0; // separator before a top-level block, quotation or list
    virtual void paragraph(const Inline&) = 0;
    virtual void heading(unsigned level, const Inline&) = 0;
    virtual void openList(bool ordered) = 0;
    virtual void item(bool ordered, std::uint64_t number, const Inline&) = 0; // lists_ includes the item's list
    virtual void closeItem() {}
    virtual void closeList(bool ordered) = 0;
    [[nodiscard]] virtual bool canOpen(std::size_t depth, bool ordered) const { (void)ordered; return depth < 16; }
    virtual void openQuote() = 0;
    virtual void quoteParagraph(const Inline&, bool first) = 0;
    virtual void closeQuote() = 0;
    virtual void thematicBreak() = 0;
    virtual void code(const std::string& text, const std::string& language) = 0;
    virtual void table(const Table&) = 0;
    virtual std::string finish() { return out_.take(); }

    [[nodiscard]] Inline normalize(const std::vector<document::Run>&, bool flatten);

    const Options& options_;
    const Limits& limits_;
    Out out_;
    Counts counts_;
    std::vector<List> lists_;

private:
    void listItem(unsigned level, bool ordered, const Inline&);
    void closeLists(std::size_t keep);
    [[nodiscard]] std::string codeText(const document::Block&);
    std::uint64_t items_ = 0;
    void charge(std::uint64_t n);
};

// Properly nested markup: link outside bold outside italic. The handler gets
// open(kind, span index, end index), close(kind) and text(span index).
enum class Markup { link, bold, italic };
template <class Handler> void Nest(const Inline& inlines, Handler&& h) {
    const auto& s = inlines.spans;
    Style current;
    const auto extent = [&](std::size_t i, Markup kind) {
        auto j = i + 1;
        while (j < s.size() && s[j].style.link == s[i].style.link && (kind == Markup::link || s[j].style.bold == s[i].style.bold)
               && (kind != Markup::italic || s[j].style.italic))
            ++j;
        return j;
    };
    const auto leave = [&](const Style& next) {
        const bool link = current.link != next.link, bold = link || current.bold != next.bold;
        const bool italic = bold || current.italic != next.italic;
        if (italic && current.italic) { h.close(Markup::italic); current.italic = false; }
        if (bold && current.bold) { h.close(Markup::bold); current.bold = false; }
        if (link && current.link >= 0) { h.close(Markup::link); current.link = -1; }
    };
    for (std::size_t i = 0; i < s.size(); ++i) {
        leave(s[i].style);
        if (s[i].style.link >= 0 && current.link < 0) h.open(Markup::link, i, extent(i, Markup::link));
        if (s[i].style.bold && !current.bold) h.open(Markup::bold, i, extent(i, Markup::bold));
        if (s[i].style.italic && !current.italic) h.open(Markup::italic, i, extent(i, Markup::italic));
        current = s[i].style;
        h.text(i);
    }
    leave(Style{});
}

[[nodiscard]] std::unique_ptr<Writer> MakeLatex(const Options&, const Limits&);
[[nodiscard]] std::unique_ptr<Writer> MakeTypst(const Options&, const Limits&);
[[nodiscard]] std::unique_ptr<Writer> MakeDocbook(const Options&, const Limits&);
[[nodiscard]] std::unique_ptr<Writer> MakeMan(const Options&, const Limits&);
} // namespace arken::fmt::texw::detail
