#include "detail.hpp"

namespace arken::fmt::markupw::detail {
namespace {
using Kind = doc::BlockKind;
class Jira final : public Writer {
public:
    using Writer::Writer;
    void heading(const Inline& content, unsigned level, unsigned) override {
        out.put('h'); out.put(static_cast<char>('0' + level)); out.put(". ");
        flat(content);
    }
    void paragraph(const Inline& content) override { lines(content, " \\\\ "); }
    void item(const Inline& content, const ListItem& item) override {
        for (const bool ordered : item.path) out.put(ordered ? '#' : '*');
        out.put(' ');
        lines(content, " \\\\ ");
    }
    void between(Kind previous, Kind next, const ListItem* item) override {
        out.put(previous == Kind::list_item && next == previous && !(item && item->switched && item->level == 0) ? "\n" : "\n\n");
    }
    void quote(const Inline& content, bool first) override {
        if (first) out.put("{quote}\n");
        lines(content, " \\\\ ");
    }
    void leave(Kind kind) override { if (kind == Kind::block_quote) out.put("\n{quote}"); }
    void code(const Code& code) override {
        const bool inCode = code.text.find("{code") == std::string::npos, inPlain = code.text.find("{noformat") == std::string::npos;
        const bool plain = (code.language.empty() || !inCode) && inPlain;
        const std::string_view tag = plain ? "{noformat" : "{code";
        out.put(tag);
        if (!code.language.empty()) {
            if (plain) ++counts.codeLanguagesDropped;
            else { out.put(':'); out.put(code.language); }
        }
        out.put('}');
        for (auto line : code.lines) {
            out.put('\n');
            if (!plain && !inCode) // neither macro can hold it: break the end mark invisibly
                for (auto at = line.find("{code"); at != std::string_view::npos; at = line.find("{code")) {
                    out.put(line.substr(0, at + 1));
                    zeroWidth();
                    line.remove_prefix(at + 1);
                }
            out.put(line);
        }
        out.put('\n'); out.put(tag); out.put('}');
    }
    void table(const Table& table) override {
        inCell = true;
        for (std::size_t r = 0; r < table.rows.size(); ++r) {
            const std::string_view bar = table.header && r == 0 ? "||" : "|";
            if (r) out.put('\n');
            out.put(bar);
            for (const auto& cell : table.rows[r]) {
                out.put(' ');
                lines(cell, " \\\\ ");
                if (!cell.empty()) out.put(' ');
                out.put(bar);
            }
        }
        inCell = false;
    }
    void thematicBreak() override { out.put("----"); }
protected:
    void escape(std::string_view t, int previous, int next) override {
        const auto at = [&](std::size_t i) { return i < t.size() ? static_cast<int>(static_cast<std::uint8_t>(t[i])) : next; };
        std::size_t signature = std::string_view::npos; // "h1. ", "bq. "
        if (previous == kEdge && t.size() > 2 && t[2] == '.' && (t.starts_with("bq") || (t[0] == 'h' && Digit(static_cast<std::uint8_t>(t[1])))) && Blank(at(3)))
            signature = 2;
        for (std::size_t i = 0; i < t.size(); ++i) {
            const int c = at(i), p = i ? at(i - 1) : previous, n = at(i + 1);
            bool encode = i == signature || (!i && previous == kEdge && In(c, "*-#|"))
                || (!i && previous == kInner && In(c, "*-#")); // "*# x*" at a line start would be a list item
            switch (c) {
                case '\\': out.put("&#92;"); continue;
                case '&':
                    out.put(ReferenceLike(t.substr(i)) ? "&amp;" : "&");
                    continue;
                case '{': case '[': encode = true; break;
                case '}': case ']': encode = inLink || n < kEdge || p < kEdge; break;
                case '*': case '_': case '+': case '^': case '~': case '-':
                    encode = encode || (c == '^' && inLink) || (!Alnum(p) && !Blank(n)) || p == c || (c == '-' && n == c) || (marked && In(c, "*_")); break;
                case '!': encode = !Blank(n); break; // a later '!' would close an image
                case '?': encode = p == c || n == c; break;
                case '|': encode = encode || inCell || inLink; break;
                case '(': encode = smiley(t.substr(i + 1)); break;
                case ';': encode = n == ')'; break;
                case ':':
                    if (SchemeColon(t, i, n) && !In(n, ")(")) { out.put("&#58;"); continue; }
                    encode = In(n, ")(PDp"); break;
                default: break;
            }
            if (encode && In(c, "+^~|(")) { out.put(Reference(t[i])); continue; } // not every reader takes a backslash here
            if (encode) out.put('\\');
            out.put(t[i]);
        }
    }
    void element(const Node& node, int previous, int next) override {
        if (node.kind == NodeKind::link) {
            out.put('[');
            inLink = true;
            children(node);
            inLink = false;
            out.put('|'); out.put(node.text); out.put(']');
            return;
        }
        const char mark = node.kind == NodeKind::bold ? '*' : '_';
        const bool plain = Open(previous) && (Open(next) || In(next, ".,;:!?"));
        const auto put = [&] {
            if (!plain) out.put('{');
            out.put(mark);
            if (!plain) out.put('}');
        };
        put();
        children(node);
        put();
    }
private:
    static bool smiley(std::string_view rest) {
        const auto close = rest.substr(0, 9).find(')');
        if (close == std::string_view::npos) return false;
        const auto name = rest.substr(0, close);
        for (const std::string_view known : {std::string_view("y"), std::string_view("n"), std::string_view("i"), std::string_view("/"),
                 std::string_view("x"), std::string_view("!"), std::string_view("+"), std::string_view("-"), std::string_view("?"),
                 std::string_view("on"), std::string_view("off"), std::string_view("*"), std::string_view("*r"), std::string_view("*g"),
                 std::string_view("*b"), std::string_view("*y"), std::string_view("flag"), std::string_view("flagoff")})
            if (name == known) return true;
        return false;
    }
};
}
WriterPointer MakeJira(Out& out, Counts& counts, const Settings& settings) { return std::make_unique<Jira>(out, counts, settings); }
} // namespace arken::fmt::markupw::detail
