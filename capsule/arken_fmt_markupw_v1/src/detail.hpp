#pragma once
#include "arken_fmt_markupw_v1/markupw.hpp"
#include <algorithm>
#include <memory>

namespace arken::fmt::markupw::detail {
namespace doc = arken::document::v1;
struct Abort { Error error; };

// Neighbours of a piece of text: a source byte 0..255, or one of these.
inline constexpr int kEdge = -1;   // start or end of the line
inline constexpr int kMarkup = -2; // a sibling's delimiter
inline constexpr int kInner = -3;  // the enclosing element's own delimiter
inline constexpr std::string_view kZeroWidth = "\xE2\x80\x8B";

[[nodiscard]] constexpr bool Digit(int c) { return c >= '0' && c <= '9'; }
[[nodiscard]] constexpr bool Alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
[[nodiscard]] constexpr bool Alnum(int c) { return Digit(c) || Alpha(c); }
[[nodiscard]] constexpr bool Punct(int c) { return c > ' ' && c < 0x7f && !Alnum(c); }
[[nodiscard]] constexpr bool Blank(int c) { return c == ' ' || c == kEdge; } // space or line edge
[[nodiscard]] constexpr bool Open(int c) { return Blank(c) || c == kInner; }
[[nodiscard]] constexpr bool In(int c, std::string_view set) {
    return c >= 0 && set.find(static_cast<char>(c)) != std::string_view::npos;
}

// The one output buffer. Every byte passes the budget before it is stored.
class Out {
public:
    explicit Out(std::uint64_t limit) : limit_(limit) {}
    void put(std::string_view s) {
        if (s.size() > limit_ - text_.size()) throw Abort{Error::output_limit};
        text_.append(s);
    }
    void put(char c) { put(std::string_view(&c, 1)); }
    void fill(std::size_t count, char c) {
        if (count > limit_ - text_.size()) throw Abort{Error::output_limit};
        text_.append(count, c);
    }
    void prefix(std::string_view s) {
        if (s.size() > limit_ - text_.size()) throw Abort{Error::output_limit};
        text_.insert(0, s);
    }
    [[nodiscard]] bool endsWith(std::string_view s) const { return std::string_view(text_).ends_with(s); }
    [[nodiscard]] const std::string& text() const { return text_; }
    [[nodiscard]] std::string take() { return std::move(text_); }
private:
    std::uint64_t limit_;
    std::string text_;
};

// Canonical inline tree: links hold bold, bold holds italic, italic holds text. White space
// at the edge of an element is moved outside it and adjacent equal elements are merged.
enum class NodeKind : std::uint8_t { text, bold, italic, link };
struct Node {
    NodeKind kind = NodeKind::text;
    std::string text; // text: literal characters; link: the encoded target
    std::vector<Node> children;
};
using Nodes = std::vector<Node>;
using Inline = std::vector<Nodes>; // one entry per hard-broken line, none of them empty

struct Code {
    Code() = default;
    Code(const Code&) = delete;
    Code& operator=(const Code&) = delete;
    std::vector<std::string_view> lines; // into text
    std::string text;                    // LF line ends, no blank edge lines
    std::string language;                // admitted label or empty
};
struct ListItem {
    std::size_t level = 0;   // 0..8, at most one deeper than the previous item
    bool ordered = false;
    std::uint64_t number = 0; // 1-based position in its ordered list
    bool starts = false;     // first item of its list
    bool switched = false;   // directly follows a sibling list of the other kind
    std::vector<bool> path;  // ordered flags from level 0 to this level
};
struct Table {
    std::vector<std::vector<Inline>> rows; // rectangular
    std::size_t columns = 0;
    bool header = false;
};

[[nodiscard]] Inline BuildInline(const std::vector<doc::Run>&, Counts&);
void BuildCode(const doc::Block&, Counts&, Code&); // Code::lines point into Code::text: never move it
[[nodiscard]] std::string PlainText(const Nodes&);
[[nodiscard]] bool HasStyle(const Nodes&);

// Position of the '.' or ')' of a leading enumerator ("12.", "a)", "(iv)", "#.") that white
// space or the end of the line follows; npos when there is none.
[[nodiscard]] std::size_t EnumeratorEnd(std::string_view text, int next);
// True when text[at] is the ':' of something that could start a URL ("scheme:x").
[[nodiscard]] bool SchemeColon(std::string_view text, std::size_t at, int next);
// True when `text` starts with something a reader decodes as a character reference ("&amp;", "&#42;").
[[nodiscard]] bool ReferenceLike(std::string_view text);
[[nodiscard]] std::string Reference(char c); // "&#42;"

class Writer {
public:
    Writer(Out& out, Counts& counts, const Settings& settings) : out(out), counts(counts), settings(settings) {}
    virtual ~Writer() = default;
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    // `level` is the source level 1..6; `depth` the position in the nesting actually open.
    virtual void heading(const Inline&, unsigned level, unsigned depth) = 0;
    virtual void paragraph(const Inline&) = 0;
    virtual void item(const Inline&, const ListItem&) = 0;
    virtual void quote(const Inline&, bool first) = 0;
    virtual void code(const Code&) = 0;
    virtual void table(const Table&) = 0;
    virtual void thematicBreak() = 0;
    [[nodiscard]] virtual bool admitsBreakAfter(doc::BlockKind) const { return true; }
    [[nodiscard]] virtual bool mixesSiblingKinds() const { return true; } // nested sibling lists of both kinds
    // Between two blocks. `item` is set when the next block is a list item.
    virtual void between(doc::BlockKind previous, doc::BlockKind next, const ListItem* item);
    virtual void leave(doc::BlockKind) {} // the last list item or quoted paragraph of a group was written
    virtual void begin(const doc::Document&) {}
    virtual void end() {}

protected:
    virtual void escape(std::string_view text, int previous, int next) = 0;
    virtual void element(const Node&, int previous, int next) = 0;

    void nodes(const Nodes&, int previous, int next);
    void children(const Node& node) {
        const auto saved = parent;
        parent = node.kind;
        nodes(node.children, kInner, kInner);
        parent = saved;
    }
    void lines(const Inline&, std::string_view separator);
    void flat(const Inline&); // hard breaks become spaces (counted)
    void zeroWidth() { out.put(kZeroWidth); ++counts.zeroWidthSpaces; }

    Out& out;
    Counts& counts;
    const Settings& settings;
    NodeKind parent = NodeKind::text;
    bool marked = false; // the current line holds elements, so a stray mark could pair with one of theirs
    bool inLink = false, inCell = false, inHeading = false;
};
using WriterPointer = std::unique_ptr<Writer>;
WriterPointer MakeRst(Out&, Counts&, const Settings&);
WriterPointer MakeAsciidoc(Out&, Counts&, const Settings&);
WriterPointer MakeOrg(Out&, Counts&, const Settings&);
WriterPointer MakeMediawiki(Out&, Counts&, const Settings&);
WriterPointer MakeTextile(Out&, Counts&, const Settings&);
WriterPointer MakeDokuwiki(Out&, Counts&, const Settings&);
WriterPointer MakeJira(Out&, Counts&, const Settings&);
WriterPointer MakeBbcode(Out&, Counts&, const Settings&);
} // namespace arken::fmt::markupw::detail
