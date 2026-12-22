#include "detail.hpp"

namespace arken::fmt::markupw::detail {
namespace {
using Kind = doc::BlockKind;
// True when `line` opens a Textile block ("h1. ", "p(class). ", "bq.: ", "###. ").
bool Signature(std::string_view line) {
    const auto dot = line.substr(0, line.find(' ')).find('.');
    if (dot == std::string_view::npos) return false;
    for (const std::string_view name : {std::string_view("notextile"), std::string_view("table"), std::string_view("clear"), std::string_view("pre"),
             std::string_view("bq"), std::string_view("bc"), std::string_view("dl"), std::string_view("fn"), std::string_view("h"),
             std::string_view("p"), std::string_view("###")}) {
        if (!line.starts_with(name)) continue;
        auto at = name.size();
        if (name == "h" || name == "fn") {
            const auto digits = at;
            while (at < line.size() && Digit(static_cast<std::uint8_t>(line[at]))) ++at;
            if (at == digits) continue;
        }
        if (at < line.size() && In(static_cast<std::uint8_t>(line[at]), ".([{<>=-~^_#")) return true;
    }
    return false;
}
class Textile final : public Writer {
public:
    using Writer::Writer;
    void heading(const Inline& content, unsigned level, unsigned) override {
        out.put('h'); out.put(static_cast<char>('0' + level)); out.put(". ");
        flat(content);
        extended_ = false;
    }
    void paragraph(const Inline& content) override {
        if (extended_) out.put("p. "); // ends the extended code block before it
        extended_ = false;
        lines(content, "\n");
    }
    void item(const Inline& content, const ListItem& item) override {
        out.fill(item.level + 1, item.ordered ? '#' : '*');
        out.put(' ');
        lines(content, "<br />");
    }
    void quote(const Inline& content, bool) override {
        out.put("bq. ");
        extended_ = false;
        lines(content, "\n");
    }
    void code(const Code& code) override {
        bool blank = false, adjusted = false;
        for (const auto line : code.lines) blank = blank || empty(line);
        out.put("bc");
        if (code.language.find_first_of("+.#") != std::string::npos) ++counts.codeLanguagesDropped; // not a class name
        else if (!code.language.empty()) { out.put("(language-"); out.put(code.language); out.put(')'); }
        out.put(blank ? ".. " : ". ");
        for (std::size_t i = 0; i < code.lines.size(); ++i) {
            const auto line = code.lines[i];
            if (i) out.put('\n');
            if (empty(line)) { adjusted = adjusted || !line.empty(); continue; }
            // A block signature after a blank line would end the extended block.
            if (i && empty(code.lines[i - 1]) && Signature(line)) zeroWidth();
            const auto start = i ? 0 : line.find_first_not_of(" \t"); // the first line's indentation is not kept
            adjusted = adjusted || start != 0;
            out.put(line.substr(start));
        }
        if (adjusted) ++counts.codeLayoutAdjusted;
        extended_ = blank;
    }
    void table(const Table& table) override {
        inCell = true;
        for (std::size_t r = 0; r < table.rows.size(); ++r) {
            out.put(r ? "\n|" : "|");
            for (const auto& cell : table.rows[r]) {
                if (table.header && r == 0) out.put("_.");
                out.put(' ');
                bracketed_[0] = bracketed_[1] = false;
                lines(cell, "<br />");
                out.put(cell.empty() ? "|" : " |");
            }
        }
        inCell = false;
    }
    void thematicBreak() override { out.put("<hr />"); }
    bool mixesSiblingKinds() const override { return false; } // RedCloth continues the first list
    void between(Kind previous, Kind next, const ListItem* item) override {
        bracketed_[0] = bracketed_[1] = false;
        if (previous == Kind::list_item && next == previous && item && !item->switched) { out.put('\n'); return; }
        out.put("\n\n");
        if (extended_ && (next == Kind::list_item || next == Kind::table || next == Kind::thematic_break)) {
            out.put("p. <!-- -->\n\n"); // ends the extended code block without showing anything
            extended_ = false;
        }
    }
protected:
    void escape(std::string_view t, int previous, int next) override {
        const auto at = [&](std::size_t i) { return i < t.size() ? static_cast<int>(static_cast<std::uint8_t>(t[i])) : next; };
        const bool signature = previous == kEdge && Signature(t);
        for (std::size_t i = 0; i < t.size(); ++i) {
            const int c = at(i), p = i ? at(i - 1) : previous, n = at(i + 1);
            const bool start = !i && previous == kEdge;
            bool encode = (!i && signature) || (start && In(c, "#*-;:|="))
                || (!i && previous == kInner && In(c, "#*-;:.=(")); // list marks and attributes after an opening mark
            switch (c) {
                case '<': out.put("&lt;"); continue;
                case '>': out.put("&gt;"); continue;
                case '&':
                    out.put(ReferenceLike(t.substr(i)) ? "&amp;" : "&");
                    continue;
                case '@': case '"': encode = true; break;
                case '*': case '_': case '+': case '^': case '~': case '-':
                    encode = encode || (!Alnum(p) && !Blank(n)) || p == c || (marked && In(c, "*_"))
                        || (c == '-' && Blank(p)); break; // " - " becomes a dash
                case '!': encode = !Blank(n); break; // a later '!' would close an image
                case '%': encode = !Digit(p) || !Blank(n); break;
                case '?': case '=': case '.': encode = encode || p == c; break;
                case '(':
                    encode = encode || inLink || Digit(p) || (p >= 'A' && p <= 'Z') || symbol(t.substr(i + 1)); break;
                case '[': encode = true; break; // attribute, footnote, link alias or bracketed span
                case ']': encode = inLink || parent != NodeKind::text || p < kEdge || n < kEdge; break; // would end a bracketed span
                case '{': encode = p < 0; break;
                case '|': encode = encode || inCell; break;
                case '/': encode = p == kMarkup; break; // "[_x_]/y" would define a link alias
                case ':': encode = encode || SchemeColon(t, i, n); break;
                case 'x': case 'X': encode = encode || dimension(t, i) || (p == '.' && n == '.'); break;
                default: break;
            }
            if (encode) out.put(Reference(t[i]));
            else out.put(t[i]);
        }
    }
    void element(const Node& node, int previous, int next) override {
        if (node.kind == NodeKind::link) {
            const bool plain = Blank(previous) && Blank(next) && (Alnum(static_cast<std::uint8_t>(node.text.back())) || node.text.back() == '/');
            out.put(plain ? "\"" : "[\"");
            inLink = true;
            children(node);
            inLink = false;
            out.put("\":");
            out.put(node.text);
            if (!plain) out.put(']');
            return;
        }
        const char mark = node.kind == NodeKind::bold ? '*' : '_';
        const bool plain = Open(previous) && (Open(next) || In(next, ".,;:!?"));
        auto& bracketed = bracketed_[node.kind == NodeKind::bold ? 0 : 1];
        // Inside another element "[" could open its language attribute.
        if (bracketed || (!plain && (inLink || parent != NodeKind::text))) { // RedCloth looks for a bracketed span's end as far away as it can, so later ones are HTML
            out.put(node.kind == NodeKind::bold ? "<strong>" : "<em>");
            children(node);
            out.put(node.kind == NodeKind::bold ? "</strong>" : "</em>");
            return;
        }
        if (!plain) bracketed = true;
        if (!plain) out.put('[');
        out.put(mark);
        children(node);
        out.put(mark);
        if (!plain) out.put(']');
    }
private:
    static bool empty(std::string_view line) { return line.find_first_not_of(" \t") == std::string_view::npos; }
    // "(c)", "(r)", "(tm)", "(o)", "(+/-)" and fractions become symbols.
    static bool symbol(std::string_view rest) {
        for (const std::string_view name : {std::string_view("c)"), std::string_view("r)"), std::string_view("tm)"), std::string_view("o)")}) {
            if (rest.size() < name.size()) continue;
            bool same = true;
            for (std::size_t i = 0; i < name.size(); ++i) same = same && (rest[i] | 0x20) == (name[i] | 0x20);
            if (same) return true;
        }
        return rest.starts_with("+/-)") || (rest.size() > 3 && Digit(static_cast<std::uint8_t>(rest[0])) && rest[1] == '/' && rest[3] == ')');
    }
    static bool dimension(std::string_view t, std::size_t at) { // "10 x 20" becomes a multiplication sign
        std::size_t left = at, right = at + 1;
        while (left && at - left < 4 && In(static_cast<std::uint8_t>(t[left - 1]), " '\"")) --left;
        while (right < t.size() && right - at < 4 && In(static_cast<std::uint8_t>(t[right]), " $-.")) ++right;
        return left && right < t.size() && Digit(static_cast<std::uint8_t>(t[left - 1])) && Digit(static_cast<std::uint8_t>(t[right]));
    }
    bool bracketed_[2] = {false, false};
    bool extended_ = false; // the previous block is a "bc.." that only a block signature ends
};
}
WriterPointer MakeTextile(Out& out, Counts& counts, const Settings& settings) { return std::make_unique<Textile>(out, counts, settings); }
} // namespace arken::fmt::markupw::detail
