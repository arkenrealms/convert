#include "detail.hpp"

namespace arken::fmt::markupw::detail {
namespace {
using Kind = doc::BlockKind;
class Dokuwiki final : public Writer {
public:
    using Writer::Writer;
    void heading(const Inline& content, unsigned level, unsigned) override {
        if (level > 5) { level = 5; ++counts.headingLevelsAdjusted; }
        out.fill(7 - level, '=');
        out.put(' ');
        // DokuWiki reads headline text literally: no formatting, no links and no escapes.
        for (std::size_t i = 0; i < content.size(); ++i) {
            if (i) { out.put(' '); ++counts.lineBreaksFlattened; }
            if (HasStyle(content[i])) ++counts.stylesDropped;
            for (const auto& node : content[i])
                if (node.kind == NodeKind::link) { ++counts.linksDropped; --counts.links; }
            out.put(PlainText(content[i]));
        }
        out.put(' ');
        out.fill(7 - level, '=');
    }
    void paragraph(const Inline& content) override { lines(content, "\\\\ "); }
    void item(const Inline& content, const ListItem& item) override {
        out.fill(2 * (item.level + 1), ' ');
        out.put(item.ordered ? "- " : "* ");
        lines(content, "\\\\ ");
    }
    void quote(const Inline& content, bool) override {
        out.put("> ");
        lines(content, "\\\\ ");
    }
    void between(Kind previous, Kind next, const ListItem*) override {
        out.put(previous == next && (next == Kind::list_item || next == Kind::block_quote) ? "\n" : "\n\n");
    }
    void code(const Code& code) override {
        const bool code_ = code.text.find("</code>") == std::string::npos, file = code.text.find("</file>") == std::string::npos;
        const std::string_view tag = code_ || !file ? "code" : "file";
        out.put('<'); out.put(tag);
        if (!code.language.empty()) { out.put(' '); out.put(code.language); }
        out.put('>');
        for (auto line : code.lines) {
            out.put('\n');
            if (!code_ && !file) // neither element can hold it: break the end tag invisibly
                for (auto at = line.find("</code>"); at != std::string_view::npos; at = line.find("</code>")) {
                    out.put(line.substr(0, at + 2));
                    zeroWidth();
                    line.remove_prefix(at + 2);
                }
            out.put(line);
        }
        out.put("\n</"); out.put(tag); out.put('>');
    }
    void table(const Table& table) override {
        inCell = true;
        for (std::size_t r = 0; r < table.rows.size(); ++r) {
            const char bar = table.header && r == 0 ? '^' : '|';
            if (r) out.put('\n');
            out.put(bar);
            for (const auto& cell : table.rows[r]) {
                out.put(' ');
                lines(cell, "\\\\ ");
                out.put(' ');
                out.put(bar);
            }
        }
        inCell = false;
    }
    void thematicBreak() override { out.put("----"); }
protected:
    // Runs of punctuation that could be syntax are written unformatted: %%...%%.
    void escape(std::string_view t, int previous, int next) override {
        const auto at = [&](std::size_t i) { return i < t.size() ? static_cast<int>(static_cast<std::uint8_t>(t[i])) : next; };
        for (std::size_t i = 0; i < t.size();) {
            const int c = at(i), p = i ? at(i - 1) : previous;
            if (!Punct(c)) {
                if (!Alnum(p) && Alnum(c)) {
                    const auto word = code(t.substr(i), next);
                    if (word) { unformatted(t.substr(i, word)); i += word; continue; }
                }
                if (c == 'x' && Digit(p) && Digit(at(i + 1))) unformatted("x"); // 640x480
                else out.put(t[i]);
                ++i;
                continue;
            }
            auto j = i + 1;
            while (j < t.size() && Punct(at(j))) ++j;
            const auto run = t.substr(i, j - i);
            if (hazard(run, p, at(j), t.substr(0, i), t.substr(j))) unformatted(run);
            else out.put(run);
            i = j;
        }
    }
    void element(const Node& node, int, int) override {
        if (node.kind != NodeKind::link) {
            const std::string_view mark = node.kind == NodeKind::bold ? "**" : "//";
            out.put(mark);
            children(node);
            out.put(mark);
            return;
        }
        // Link titles are literal text, so formatting that covers all of it moves outside.
        const Nodes* inner = &node.children;
        bool bold = false, italic = false;
        while (inner->size() == 1 && inner->front().kind != NodeKind::text) {
            (inner->front().kind == NodeKind::bold ? bold : italic) = true;
            inner = &inner->front().children;
        }
        if (HasStyle(*inner)) ++counts.stylesDropped;
        const auto title = PlainText(*inner);
        const bool mail = node.text.starts_with("mailto:");
        const auto target = std::string_view(node.text).substr(mail ? 7 : 0);
        if (mail && !address(target)) { // no syntax for other mailto targets
            ++counts.linksDropped;
            --counts.links;
            if (bold) out.put("**");
            if (italic) out.put("//");
            escape(title, kMarkup, kMarkup);
            if (italic) out.put("//");
            if (bold) out.put("**");
            return;
        }
        if (bold) out.put("**");
        if (italic) out.put("//");
        out.put("[["); out.put(target); out.put('|');
        if (title.starts_with("{{")) zeroWidth(); // would name an image
        for (std::size_t i = 0; i < title.size(); ++i) {
            out.put(title[i]);
            if (title[i] == ']' && (i + 1 == title.size() || title[i + 1] == ']')) zeroWidth();
        }
        out.put("]]");
        if (italic) out.put("//");
        if (bold) out.put("**");
    }
private:
    void unformatted(std::string_view run) {
        const bool percent = run.find("%%") != std::string_view::npos || run.front() == '%' || run.back() == '%';
        out.put(percent ? "<nowiki>" : "%%");
        out.put(run);
        out.put(percent ? "</nowiki>" : "%%");
    }
    static bool address(std::string_view s) {
        const auto split = s.find('@');
        if (split == std::string_view::npos || !split || split + 1 == s.size()) return false;
        for (std::size_t i = 0; i < s.size(); ++i)
            if (i != split && !Alnum(static_cast<std::uint8_t>(s[i])) && !In(static_cast<std::uint8_t>(s[i]), i < split ? "._+-" : ".-")) return false;
        return true;
    }
    // Words DokuWiki replaces with pictures.
    static std::size_t code(std::string_view t, int next) {
        for (const std::string_view word : {std::string_view("FIXME"), std::string_view("DELETEME"), std::string_view("LOL")})
            if (t.starts_with(word) && !Alnum(t.size() > word.size() ? static_cast<int>(static_cast<std::uint8_t>(t[word.size()])) : next)) return word.size();
        return 0;
    }
    bool hazard(std::string_view run, int previous, int next, std::string_view before, std::string_view after) const {
        for (std::size_t i = 0; i + 1 < run.size(); ++i) {
            if (run[i] == run[i + 1] && In(run[i], "*/_'[]{}(<>\\~-.=%^|")) return true;
            if ((In(run[i], "-=") && run[i + 1] == '>') || (run[i] == '<' && In(run[i + 1], "-=/"))) return true;
            if (run[i] == '~' && run[i + 1] == '~') return true;
        }
        static constexpr std::string_view edges = "*/_'[]{}<>(\\%~^|";
        if (previous < kEdge && In(static_cast<std::uint8_t>(run.front()), edges)) return true;
        if (next < kEdge && In(static_cast<std::uint8_t>(run.back()), edges)) return true;
        if (previous == kEdge && In(static_cast<std::uint8_t>(run.front()), ">|^")) return true;
        if (inCell && (run.find('|') != std::string_view::npos || run.find('^') != std::string_view::npos || run == ":::")) return true;
        if (run.back() == '<' && Alpha(next)) return true;
        if (run.back() == '(' && symbol(after)) return true;
        if (run.find("&#") != std::string_view::npos || (run.back() == '&' && Alpha(next))) return true; // some readers decode references
        if (run == "." && Alnum(next) && (before == "www" || before == "ftp" || word(before, "www") || word(before, "ftp"))) return true;
        for (const std::string_view smiley : {std::string_view(":-"), std::string_view(";-)"), std::string_view("=)"), std::string_view("^_^"),
                 std::string_view(":?:"), std::string_view(":!:")})
            if (run.find(smiley) != std::string_view::npos) return true;
        return previous == '8' && (run.starts_with("-)") || (run == "-" && next == 'O'));
    }
    static bool word(std::string_view text, std::string_view name) {
        return text.size() > name.size() && text.ends_with(name) && !Alnum(static_cast<std::uint8_t>(text[text.size() - name.size() - 1]));
    }
    static bool symbol(std::string_view rest) { // (c), (r), (tm)
        const auto letter = [&](std::size_t i) { return i < rest.size() ? rest[i] | 0x20 : 0; };
        const auto closes = [&](std::size_t i) { return i < rest.size() && rest[i] == ')'; };
        return ((letter(0) == 'c' || letter(0) == 'r') && closes(1)) || (letter(0) == 't' && letter(1) == 'm' && closes(2));
    }
};
}
WriterPointer MakeDokuwiki(Out& out, Counts& counts, const Settings& settings) { return std::make_unique<Dokuwiki>(out, counts, settings); }
} // namespace arken::fmt::markupw::detail
