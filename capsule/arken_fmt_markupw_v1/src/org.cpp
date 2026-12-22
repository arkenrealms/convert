#include "detail.hpp"

namespace arken::fmt::markupw::detail {
namespace {
using Kind = doc::BlockKind;
// Org has no general escape character; its manual recommends a zero width space.
class Org final : public Writer {
public:
    using Writer::Writer;
    void heading(const Inline& content, unsigned level, unsigned) override {
        deepest_ = std::max(deepest_, level);
        out.fill(level, '*');
        out.put(' ');
        inHeading = true;
        flat(content);
        inHeading = false;
    }
    void paragraph(const Inline& content) override { lines(content, "\\\\\n"); }
    void item(const Inline& content, const ListItem& item) override {
        offsets_.resize(item.level);
        const std::size_t indent = item.level ? offsets_.back() : 0;
        const auto marker = item.ordered ? std::to_string(item.number) + ". " : std::string("- ");
        offsets_.push_back(indent + marker.size());
        out.fill(indent, ' ');
        out.put(marker);
        lines(content, "\\\\\n" + std::string(indent + marker.size(), ' '));
    }
    bool mixesSiblingKinds() const override { return false; }
    void between(Kind previous, Kind next, const ListItem* item) override {
        if (previous == Kind::list_item && next == previous) out.put(item && item->switched ? "\n\n\n" : "\n");
        else out.put("\n\n");
    }
    void quote(const Inline& content, bool first) override {
        if (first) out.put("#+begin_quote\n");
        lines(content, "\\\\\n");
    }
    void leave(Kind kind) override { if (kind == Kind::block_quote) out.put("\n#+end_quote"); }
    void code(const Code& code) override {
        const bool indented = std::all_of(code.lines.begin(), code.lines.end(),
            [](std::string_view line) { return line.find_first_not_of(" \t") == std::string_view::npos || In(line.front(), " \t"); });
        const std::string_view kind = code.language.empty() ? "example" : "src";
        out.put("#+begin_"); out.put(kind);
        if (!code.language.empty()) { out.put(' '); out.put(code.language); }
        if (indented) out.put(" -i"); // keep the indentation all lines share
        for (const auto line : code.lines) {
            out.put('\n');
            const auto start = std::min(line.find_first_not_of(" \t"), line.size());
            const auto rest = line.substr(start);
            const auto commas = std::min(rest.find_first_not_of(','), rest.size());
            out.put(line.substr(0, start));
            if (rest.substr(commas).starts_with("*") || rest.substr(commas).starts_with("#+")) out.put(',');
            out.put(rest);
        }
        out.put("\n#+end_"); out.put(kind);
    }
    void table(const Table& table) override {
        inCell = true;
        for (std::size_t r = 0; r < table.rows.size(); ++r) {
            if (r) out.put('\n');
            if (r == 1 && table.header) {
                out.put('|');
                for (std::size_t c = 0; c < table.columns; ++c) out.put(c ? "+---" : "---");
                out.put("|\n");
            }
            out.put('|');
            for (const auto& cell : table.rows[r]) {
                out.put(' ');
                const auto start = out.text().size();
                flat(cell);
                // One of these alone in a cell marks a special column.
                if (out.text().size() == start + 1 && In(out.text().back(), "/#!$*_^")) zeroWidth();
                out.put(cell.empty() ? "|" : " |");
            }
        }
        inCell = false;
    }
    void thematicBreak() override { out.put("-----"); }
    void end() override {
        // Export settings that keep a_b, a^b, "--" and "..." literal, and deep headings headings.
        std::string options;
        if (scripts_) options += " ^:{}";
        if (dashes_) options += " -:nil";
        if (deepest_ > 3) options += " H:" + std::to_string(deepest_);
        if (!options.empty()) out.prefix("#+OPTIONS:" + options + "\n\n");
    }
protected:
    void escape(std::string_view t, int previous, int next) override {
        const auto at = [&](std::size_t i) { return i < t.size() ? static_cast<int>(static_cast<std::uint8_t>(t[i])) : next; };
        if (previous == kEdge && !inCell && blockStart(t, next)) zeroWidth();
        // An open a_b or a^b would swallow the backslash of an entity that follows it.
        const auto entity = [&](std::string_view name) {
            if (script_ && !out.endsWith(kZeroWidth)) zeroWidth();
            out.put(name);
        };
        if (previous == kEdge) script_ = false;
        const bool styled = parent == NodeKind::bold || parent == NodeKind::italic;
        for (std::size_t i = 0; i < t.size(); ++i) {
            const int c = at(i), p = i ? at(i - 1) : previous, n = at(i + 1);
            const bool pre = Open(p) || p == kMarkup || In(p, "-({'\"") || p >= 0x80 || out.endsWith(kZeroWidth);
            bool after = false;
            if (c == '_' || c == '^') script_ = true;
            else if (c == ' ') script_ = false;
            switch (c) {
                case '*': case '/':
                    // Inside an element the mark must not close it either: no closer follows white space.
                    if (styled && !Blank(p) && p != kInner && !out.endsWith(kZeroWidth)) zeroWidth();
                    after = (pre || styled) && !Blank(n); break;
                case '=': case '~': case '+': after = pre && !Blank(n); break;
                case '_':
                    if (out.endsWith("src") || out.endsWith("call")) { zeroWidth(); after = true; } // src_x{...}, call_x()
                    after = after || (pre && !Blank(n)) || n == '{' || n == '(';
                    scripts_ = scripts_ || (!Blank(p) && !Blank(n)); break;
                case '^': after = n == '{' || n == '('; scripts_ = scripts_ || (!Blank(p) && !Blank(n)); break;
                case '-': dashes_ = dashes_ || p == '-'; break;
                case '.': dashes_ = dashes_ || p == '.'; break;
                case '\\': after = n != ' '; break;
                case '[': after = Digit(n) || In(n, "[/%@#fc") || (i == 0 && previous == kEdge && In(n, " X-")) || (!inLink && n == kMarkup); break;
                case ']': after = inLink && (n == ']' || n == kInner); break;
                case '<': after = Alnum(n) || n == '<' || n == '%'; break;
                case '{': after = n == '{'; break;
                case '@': after = n == '@'; break;
                case '$': if (!Blank(n)) { entity("\\dollar{}"); continue; } break;
                case ':':
                    if (SchemeColon(t, i, n)) zeroWidth();
                    after = n == ':' || (inHeading && Blank(n) && i + 1 == t.size()); break;
                case '|': if (inCell) { entity("\\vert{}"); continue; } break;
                default: break;
            }
            out.put(t[i]);
            if (after && !(styled && n == kInner)) zeroWidth(); // white space before a closing mark would disable it
        }
    }
    void element(const Node& node, int previous, int next) override {
        if (node.kind == NodeKind::link) {
            out.put("[["); out.put(node.text); out.put("][");
            inLink = true;
            children(node);
            inLink = false;
            out.put("]]");
            return;
        }
        if (!Open(previous) && !In(previous, "-({'\"") && !out.endsWith(kZeroWidth)) zeroWidth();
        const char mark = node.kind == NodeKind::bold ? '*' : '/';
        // Bold text "* x" at a line start would read as the headline "** x".
        if (previous == kEdge && mark == '*' && node.children.front().kind == NodeKind::text && node.children.front().text.starts_with("* ")
            && !out.endsWith(kZeroWidth)) zeroWidth();
        script_ = false; // a zero width space after the opening mark would disable it
        out.put(mark);
        children(node);
        out.put(mark);
        if (!Open(next) && !In(next, "-.,:!?;'\")}[")) zeroWidth();
    }
private:
    bool blockStart(std::string_view t, int next) const {
        const int n = t.size() > 1 ? static_cast<int>(static_cast<std::uint8_t>(t[1])) : next;
        if (inHeading) {
            for (const std::string_view word : {std::string_view("TODO"), std::string_view("DONE"), std::string_view("COMMENT")})
                if (t.starts_with(word) && !Alnum(t.size() > word.size() ? static_cast<int>(static_cast<std::uint8_t>(t[word.size()])) : next)) return true;
            return next == kEdge && t == "Footnotes"; // Org drops its own footnote section on export
        }
        for (const std::string_view word : {std::string_view("CLOCK:"), std::string_view("DEADLINE:"), std::string_view("SCHEDULED:"), std::string_view("CLOSED:")})
            if (t.starts_with(word)) return true;
        if (EnumeratorEnd(t, next) != std::string_view::npos && t.front() != '(') return true;
        switch (t.front()) {
            case ':': case '|': return true;
            case '#': return Blank(n) || n == '+';
            case '-': case '+': return Blank(n) || n == '-';
            case '*': return Blank(n) || n == '*';
            case '%': return n == '%';
            default: return false;
        }
    }
    std::vector<std::size_t> offsets_;
    unsigned deepest_ = 0;
    bool scripts_ = false, dashes_ = false; // what the #+OPTIONS line must switch off
    bool script_ = false;                   // the current word holds '_' or '^'
};
}
WriterPointer MakeOrg(Out& out, Counts& counts, const Settings& settings) { return std::make_unique<Org>(out, counts, settings); }
} // namespace arken::fmt::markupw::detail
