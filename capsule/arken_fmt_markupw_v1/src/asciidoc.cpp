#include "detail.hpp"

namespace arken::fmt::markupw::detail {
namespace {
using Kind = doc::BlockKind;
class Asciidoc final : public Writer {
public:
    using Writer::Writer;
    void begin(const doc::Document& document) override {
        // A single leading level-1 heading is the document title; otherwise sections start at "==".
        std::uint64_t top = 0;
        bool seen = false;
        Counts ignored;
        for (const auto& block : document.blocks) {
            // Blocks without visible text are dropped, so they decide nothing here.
            if (block.kind != Kind::thematic_break && block.kind != Kind::table && (block.kind == Kind::heading ? top < 2 : !seen)
                && BuildInline(block.runs, ignored).empty()) continue;
            if (block.kind != Kind::heading) { seen = seen || block.kind != Kind::thematic_break; continue; }
            const bool one = block.level <= 1;
            if (one) ++top;
            if (!seen) title_ = one;
            seen = true;
        }
        title_ = title_ && top == 1;
    }
    void heading(const Inline& content, unsigned level, unsigned depth) override {
        if (level != depth) ++counts.headingLevelsAdjusted;
        unsigned marks = depth + (title_ ? 0u : 1u);
        if (marks > 6) { marks = 6; ++counts.headingLevelsAdjusted; }
        out.fill(marks, '=');
        out.put(' ');
        inHeading = true;
        flat(content);
        inHeading = false;
    }
    void paragraph(const Inline& content) override { lines(content, " +\n"); }
    void item(const Inline& content, const ListItem& item) override {
        out.fill(item.level + 1, item.ordered ? '.' : '*');
        out.put(' ');
        lines(content, " +\n");
    }
    bool mixesSiblingKinds() const override { return false; }
    void between(Kind previous, Kind next, const ListItem* item) override {
        if (previous == Kind::list_item && next == previous) {
            out.put(item && item->switched ? "\n\n//-\n\n" : "\n"); // the comment ends the first list
            return;
        }
        out.put("\n\n");
    }
    void quote(const Inline& content, bool first) override {
        if (first) out.put("____\n");
        lines(content, " +\n");
    }
    void leave(Kind kind) override { if (kind == Kind::block_quote) out.put("\n____"); }
    void code(const Code& code) override {
        std::size_t dashes = 3;
        bool callouts = false, adjusted = false;
        for (const auto line : code.lines) {
            const auto end = line.find_last_not_of(" \t") + 1;
            adjusted = adjusted || end != line.size();
            if (end && line.substr(0, end).find_first_not_of('-') == std::string_view::npos) dashes = std::max(dashes, end);
            for (std::size_t i = 0; i + 1 < line.size(); ++i)
                callouts = callouts || (line[i] == '<' && (Digit(static_cast<std::uint8_t>(line[i + 1])) || In(line[i + 1], ".!")));
        }
        if (!code.language.empty() || callouts) {
            out.put(code.language.empty() ? "[listing" : "[source,");
            out.put(code.language);
            if (callouts) out.put(",subs=specialchars");
            out.put("]\n");
        }
        out.fill(dashes + 1, '-');
        for (const auto line : code.lines) {
            out.put('\n');
            // The preprocessor acts even here; one backslash stops it and is removed again.
            const auto word = line.substr(line.starts_with("\\") ? 1 : 0);
            for (const std::string_view directive : {std::string_view("include::"), std::string_view("ifdef::"), std::string_view("ifndef::"),
                     std::string_view("ifeval::"), std::string_view("endif::")})
                if (word.starts_with(directive)) {
                    if (word.size() == line.size()) out.put('\\');
                    else adjusted = true; // an already escaped directive loses its backslash when read
                }
            out.put(line.substr(0, line.find_last_not_of(" \t") + 1));
        }
        out.put('\n');
        out.fill(dashes + 1, '-');
        if (adjusted) ++counts.codeLayoutAdjusted;
    }
    void table(const Table& table) override {
        out.put(table.header ? "[%header,cols=\"" : "[cols=\"");
        out.put(std::to_string(table.columns));
        out.put("*\"]\n|===");
        for (const auto& row : table.rows)
            for (const auto& cell : row) {
                out.put("\n|");
                lines(cell, " +\n");
            }
        out.put("\n|===");
    }
    void thematicBreak() override { out.put("'''"); }
protected:
    void escape(std::string_view t, int previous, int next) override {
        const auto at = [&](std::size_t i) { return i < t.size() ? static_cast<int>(static_cast<std::uint8_t>(t[i])) : next; };
        const bool start = previous == kEdge;
        const auto enumerator = start ? EnumeratorEnd(t, next) : std::string_view::npos;
        const bool bullet = start && t.starts_with("\xE2\x80\xA2");
        std::size_t admonition = std::string_view::npos;
        if (start)
            for (const std::string_view label : {std::string_view("NOTE:"), std::string_view("TIP:"), std::string_view("IMPORTANT:"),
                     std::string_view("WARNING:"), std::string_view("CAUTION:")})
                if (t.starts_with(label)) admonition = label.size() - 1;
        if (bullet) out.put("&#8226;");
        for (std::size_t i = bullet ? 3 : 0; i < t.size(); ++i) {
            const int c = at(i), p = i ? at(i - 1) : previous, n = at(i + 1);
            bool encode = i == enumerator || i == admonition || (!i && start && In(c, ".-/:=',%"));
            switch (c) {
                case '*': case '`': case '+': case '^': case '~': case '[': case ']': case '{': case '<': case '>': case '\\': case '|':
                    encode = true; break;
                case '_': encode = encode || !Alnum(p) || !Alnum(n); break;
                case '#': encode = encode || !Alnum(p) || n == '#'; break;
                case '&': encode = ReferenceLike(t.substr(i)); break;
                case '\'':
                    if (!encode && Alnum(p) && Alpha(n)) { out.put("\\'"); continue; } // not a curly apostrophe
                    encode = encode || !(Blank(p) || Blank(n) || Punct(p) || Punct(n)); break;
                case '(': encode = p == '(' || n == '(' || t.substr(i, 3) == "(C)" || t.substr(i, 3) == "(R)" || t.substr(i, 4) == "(TM)"; break;
                case '.': case '-': case '$': encode = encode || p == c; break;
                case ':': encode = encode || p == ':' || SchemeColon(t, i, n); break;
                case ';': encode = out.endsWith(";"); break;
                case '@': encode = !Blank(p) && !Blank(n); break;
                case '=': encode = encode || inHeading || inLink; break;
                case ',': case '"': encode = encode || inLink; break;
                default: break;
            }
            if (encode) out.put(Reference(t[i]));
            else out.put(t[i]);
        }
    }
    void element(const Node& node, int previous, int next) override {
        if (node.kind == NodeKind::link) {
            if (!node.text.starts_with("mailto:")) out.put("link:");
            for (const char c : node.text)
                if (In(c, "*_`+^~#&'=") && !(c == '&' || c == '=')) out.put(Reference(c));
                else out.put(c);
            out.put('[');
            inLink = true;
            children(node);
            inLink = false;
            out.put(']');
            return;
        }
        // Constrained marks need white space (or the enclosing strong's own mark) on both sides.
        const auto apart = [&](int c) { return Blank(c) || (c == kInner && parent == NodeKind::bold); };
        const std::string_view mark = node.kind == NodeKind::bold ? "**" : "__";
        if (previous == kMarkup && out.endsWith("]")) out.put("{empty}"); // a link's brackets would become this mark's role
        const auto used = mark.substr(0, apart(previous) && (apart(next) || In(next, ".,;:!?)")) ? 1 : 2);
        out.put(used);
        children(node);
        out.put(used);
    }
private:
    bool title_ = false;
};
}
WriterPointer MakeAsciidoc(Out& out, Counts& counts, const Settings& settings) { return std::make_unique<Asciidoc>(out, counts, settings); }
} // namespace arken::fmt::markupw::detail
