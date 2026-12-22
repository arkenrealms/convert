#include "detail.hpp"

namespace arken::fmt::markupw::detail {
namespace {
using Kind = doc::BlockKind;
class Rst final : public Writer {
public:
    using Writer::Writer;
    void heading(const Inline& content, unsigned level, unsigned depth) override {
        // The order in which underline styles appear defines the levels, so the open depth is used.
        if (level != depth) ++counts.headingLevelsAdjusted;
        const auto start = out.text().size();
        flat(content);
        const auto width = columns(std::string_view(out.text()).substr(start));
        out.put('\n');
        out.fill(std::max<std::size_t>(width, 4), "=-~^\"'"[depth - 1]);
    }
    void paragraph(const Inline& content) override { body(content, 0); }
    void item(const Inline& content, const ListItem& item) override {
        offsets_.resize(item.level);
        const std::size_t indent = item.level ? offsets_.back() : 0;
        const auto marker = item.ordered ? std::to_string(item.number) + ". " : std::string("- ");
        offsets_.push_back(indent + marker.size());
        level_ = item.level;
        out.fill(indent, ' ');
        out.put(marker);
        body(content, indent + marker.size());
    }
    void quote(const Inline& content, bool) override {
        out.put("   ");
        quote_ = true;
        body(content, 3);
        quote_ = false;
    }
    void code(const Code& code) override {
        // Docutils removes the indentation all lines share unless an option line fixes the margin.
        const bool indented = std::all_of(code.lines.begin(), code.lines.end(),
            [](std::string_view line) { return line.find_first_not_of(" \t") == std::string_view::npos || In(line.front(), " \t"); });
        if (code.language.empty() && !indented) out.put("::\n");
        else {
            out.put(".. code-block::");
            if (!code.language.empty()) { out.put(' '); out.put(code.language); }
            if (indented) out.put("\n   :class: code");
            out.put('\n');
        }
        bool adjusted = false;
        for (const auto line : code.lines) {
            out.put('\n');
            if (line.find_first_not_of(" \t") == std::string_view::npos) { adjusted = adjusted || !line.empty(); continue; }
            out.put("   ");
            std::size_t column = 0;
            for (const char c : line) {
                if (c == '\t') { // readers expand tabs from the page margin, not from the code's
                    const auto width = 8 - column % 8;
                    out.fill(width, ' ');
                    column += width;
                    adjusted = true;
                } else {
                    out.put(c);
                    if ((static_cast<std::uint8_t>(c) & 0xC0) != 0x80) ++column;
                }
            }
        }
        if (adjusted) ++counts.codeLayoutAdjusted;
    }
    void table(const Table& table) override {
        // A list table needs no column arithmetic, so wide and combining characters are safe.
        out.put(".. list-table::");
        if (table.header) out.put("\n   :header-rows: 1");
        out.put('\n');
        for (const auto& row : table.rows)
            for (std::size_t c = 0; c < row.size(); ++c) {
                out.put(c ? "\n     -" : "\n   * -");
                if (row[c].empty()) continue;
                out.put(' ');
                body(row[c], 7);
            }
    }
    void thematicBreak() override { out.put("----"); }
    bool admitsBreakAfter(Kind previous) const override { return previous != Kind::heading; }
    void between(Kind previous, Kind next, const ListItem* item) override {
        if (previous == Kind::list_item && next == previous && item && !item->starts && item->level == level_) { out.put('\n'); return; }
        out.put("\n\n");
        // An empty comment ends a construct that would absorb the quotation's indentation.
        if (next == Kind::block_quote && (previous == Kind::list_item || previous == Kind::code_block || previous == Kind::table))
            out.put("..\n\n");
    }
protected:
    void escape(std::string_view t, int previous, int next) override {
        const auto at = [&](std::size_t i) { return i < t.size() ? static_cast<int>(static_cast<std::uint8_t>(t[i])) : next; };
        // A line of nothing but backslashes is a transition even though each pair is an escape.
        if (previous == kEdge && next == kEdge && t.find_first_not_of('\\') == std::string_view::npos) out.put("\\ ");
        for (std::size_t i = 0; i < t.size(); ++i) {
            const int c = at(i), p = i ? at(i - 1) : previous, n = at(i + 1);
            if (!i && previous == kEdge && blockStart(t, next)) { out.put('\\'); out.put(t[i]); continue; }
            const bool special = In(c, "\\*`|") || (c == '_' && !(Alnum(p) && Alnum(n)))
                || (c == ':' && ((p == ':' && n == kEdge) || SchemeColon(t, i, n))) || (c == '@' && !Blank(p) && !Blank(n));
            if (special) out.put('\\');
            out.put(t[i]);
        }
    }
    void element(const Node& node, int previous, int next) override {
        // Inline markup must stand apart from words; an escaped space separates without showing.
        if (!Blank(previous) && !(previous == kMarkup && out.endsWith("\\ "))) out.put("\\ ");
        if (HasStyle(node.children)) ++counts.stylesDropped; // no nested inline markup
        const auto text = PlainText(node.children);
        if (node.kind == NodeKind::link) {
            out.put('`');
            link(text);
            out.put(" <");
            for (const char c : node.text) {
                if (c == '_') out.put('\\');
                out.put(c);
            }
            out.put(">`__");
        } else {
            const std::string_view mark = node.kind == NodeKind::bold ? "**" : "*";
            out.put(mark);
            escape(text, kInner, kInner);
            out.put(mark);
        }
        if (!Blank(next) && !In(next, "'\")]}>-/:.,;!?")) out.put("\\ ");
    }
private:
    void link(std::string_view text) {
        for (const char c : text) {
            if (In(c, "\\`<>*_|")) out.put('\\');
            out.put(c);
        }
    }
    void body(const Inline& content, std::size_t indent) {
        if (content.size() == 1) { nodes(content.front(), kEdge, kEdge); return; }
        for (std::size_t i = 0; i < content.size(); ++i) {
            if (i) { out.put('\n'); out.fill(indent, ' '); }
            out.put("| ");
            nodes(content[i], kEdge, kEdge);
        }
    }
    bool blockStart(std::string_view t, int next) const {
        if (EnumeratorEnd(t, next) != std::string_view::npos) return true;
        for (const std::string_view bullet : {std::string_view("\xE2\x80\xA2"), std::string_view("\xE2\x80\xA3"), std::string_view("\xE2\x81\x83")})
            if (t.starts_with(bullet) && Blank(t.size() > 3 ? static_cast<std::uint8_t>(t[3]) : next)) return true;
        if (quote_ && t.starts_with("\xE2\x80\x94")) return true; // attribution
        if (In(static_cast<std::uint8_t>(t.front()), "-+:=.>/")) return true;
        return next == kEdge && Punct(static_cast<std::uint8_t>(t.front())) && t.find_first_not_of(t.front()) == std::string_view::npos;
    }
    // Upper bound of the columns a reader assigns: every character that may be wide counts as two.
    static std::size_t columns(std::string_view text) {
        std::size_t width = 0;
        for (const char c : text) {
            const auto u = static_cast<std::uint8_t>(c);
            if (u < 0x80 || (u >= 0xC2 && u < 0xE1)) ++width;
            else if (u >= 0xE1) width += 2;
        }
        return width;
    }
    std::vector<std::size_t> offsets_;
    std::size_t level_ = 0;
    bool quote_ = false;
};
}
WriterPointer MakeRst(Out& out, Counts& counts, const Settings& settings) { return std::make_unique<Rst>(out, counts, settings); }
} // namespace arken::fmt::markupw::detail
