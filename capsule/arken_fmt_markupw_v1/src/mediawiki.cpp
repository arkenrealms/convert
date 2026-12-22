#include "detail.hpp"

namespace arken::fmt::markupw::detail {
namespace {
using Kind = doc::BlockKind;
bool ContainsNoCase(std::string_view text, std::string_view lowered) {
    return std::search(text.begin(), text.end(), lowered.begin(), lowered.end(), [](char a, char b) {
        return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
    }) != text.end();
}
class Mediawiki final : public Writer {
public:
    using Writer::Writer;
    void heading(const Inline& content, unsigned level, unsigned) override {
        out.fill(level, '=');
        out.put(' ');
        inHeading = true;
        flat(content);
        inHeading = false;
        out.put(' ');
        out.fill(level, '=');
    }
    void paragraph(const Inline& content) override { lines(content, "<br />"); }
    void item(const Inline& content, const ListItem& item) override {
        for (const bool ordered : item.path) out.put(ordered ? '#' : '*');
        out.put(' ');
        lines(content, "<br />");
    }
    void quote(const Inline& content, bool first) override {
        if (first) out.put("<blockquote>\n");
        lines(content, "<br />");
    }
    void leave(Kind kind) override { if (kind == Kind::block_quote) out.put("\n</blockquote>"); }
    void code(const Code& code) override {
        const bool highlight = !code.language.empty() && !ContainsNoCase(code.text, "</syntaxhighlight");
        if (!highlight && !code.language.empty()) ++counts.codeLanguagesDropped;
        if (highlight) { out.put("<syntaxhighlight lang=\""); out.put(code.language); out.put("\">"); }
        else out.put("<pre>");
        for (const auto line : code.lines) {
            out.put('\n');
            if (highlight) { out.put(line); continue; }
            // pre shows markup as it is but decodes references and honours its own end tag and nowiki.
            for (std::size_t i = 0; i < line.size(); ++i) {
                const int n = i + 1 < line.size() ? static_cast<int>(static_cast<std::uint8_t>(line[i + 1])) : kEdge;
                const auto rest = line.substr(i, 10);
                if (line[i] == '&' && (Alpha(n) || n == '#')) out.put("&amp;");
                else if (line[i] == '<' && (ContainsNoCase(rest, "</pre") || ContainsNoCase(rest, "<nowiki") || ContainsNoCase(rest, "</nowiki"))) out.put("&lt;");
                else out.put(line[i]);
            }
        }
        out.put(highlight ? "\n</syntaxhighlight>" : "\n</pre>");
    }
    void table(const Table& table) override {
        out.put("{| class=\"wikitable\"");
        inCell = true;
        for (std::size_t r = 0; r < table.rows.size(); ++r) {
            out.put("\n|-");
            for (const auto& cell : table.rows[r]) {
                out.put(table.header && r == 0 ? "\n!" : "\n|");
                out.put(' ');
                lines(cell, "<br />");
            }
        }
        inCell = false;
        out.put("\n|}");
    }
    void thematicBreak() override { out.put("----"); }
protected:
    void escape(std::string_view t, int previous, int next) override {
        const auto at = [&](std::size_t i) { return i < t.size() ? static_cast<int>(static_cast<std::uint8_t>(t[i])) : next; };
        const auto marked = [](int c) { return c == kMarkup || c == kInner; };
        for (std::size_t i = 0; i < t.size(); ++i) {
            const int c = at(i), p = i ? at(i - 1) : previous, n = at(i + 1);
            const bool start = !i && previous == kEdge;
            bool encode = start && In(c, "*#:;=|!-+");
            switch (c) {
                case '<': out.put("&lt;"); continue;
                case '>': out.put("&gt;"); continue;
                case '&':
                    out.put(Alpha(n) || n == '#' ? "&amp;" : "&");
                    continue;
                case '\'': encode = p == c || n == c || marked(p) || marked(n); break;
                case '[': encode = inLink || p == c || n == c || n == '/' || marked(n); break;
                case ']': encode = inLink || p == c || n == c || marked(p); break;
                case '{': encode = p == c || n == c || n == '|' || p == '-' || marked(n); break;
                case '}': encode = p == c || p == '|'; break;
                case '~': case '_': encode = p == c || marked(p); break;
                case '|': case '!': encode = encode || inCell || inLink; break;
                case '=': encode = encode || inHeading; break;
                case ':': encode = encode || SchemeColon(t, i, n); break;
                default:
                    if (Digit(c)) encode = out.endsWith("RFC ") || out.endsWith("PMID ") || out.endsWith("ISBN ");
                    break;
            }
            if (encode) out.put(Reference(t[i]));
            else out.put(t[i]);
        }
    }
    void element(const Node& node, int previous, int) override {
        if (node.kind == NodeKind::link) {
            out.put('['); out.put(node.text); out.put(' ');
            inLink = true;
            children(node);
            inLink = false;
            out.put(']');
            return;
        }
        // Two adjoining runs of apostrophes would be read as one.
        if (previous == kMarkup && out.endsWith("'")) out.put("<nowiki/>");
        const std::string_view mark = node.kind == NodeKind::bold ? "'''" : "''";
        out.put(mark);
        children(node);
        out.put(mark);
    }
};
}
WriterPointer MakeMediawiki(Out& out, Counts& counts, const Settings& settings) { return std::make_unique<Mediawiki>(out, counts, settings); }
} // namespace arken::fmt::markupw::detail
