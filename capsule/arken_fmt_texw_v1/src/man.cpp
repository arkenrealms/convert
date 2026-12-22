#include "detail.hpp"
#include <algorithm>

namespace arken::fmt::texw::detail {
namespace {
class Man final : public Writer {
public:
    using Writer::Writer;

protected:
    void begin(const document::Document&) override {
        out_.put(".TH \"");
        plain(options_.name);
        out_.put("\" \"" + options_.section + "\"\n");
    }
    void beforeBlock() override {}
    void paragraph(const Inline& text) override {
        out_.put(".PP\n");
        body(text);
    }
    void heading(unsigned level, const Inline& text) override {
        if (level > 2) ++counts_.headingLevelsMerged;
        out_.put(level == 1 ? ".SH \"" : ".SS \"");
        fragment(text);
        out_.put("\"\n");
    }
    void openList(bool) override {
        if (!lists_.empty()) out_.put(".RS 4\n");
    }
    void closeList(bool) override {
        if (lists_.size() > 1) out_.put(".RE\n");
    }
    void item(bool ordered, std::uint64_t number, const Inline& text) override {
        if (ordered) {
            const auto digits = std::to_string(number);
            out_.put(".IP " + digits + ". " + std::to_string(std::max<std::size_t>(4, digits.size() + 2)) + "\n");
        } else {
            out_.put(".IP \\(bu 4\n");
        }
        body(text);
    }
    void openQuote() override { out_.put(".RS 4\n"); }
    void quoteParagraph(const Inline& text, bool) override { paragraph(text); }
    void closeQuote() override { out_.put(".RE\n"); }
    void thematicBreak() override {
        ++counts_.thematicBreaksApproximated;
        out_.put(".PP\n.ce 1\n* * *\n");
    }
    void code(const std::string& source, const std::string& language) override {
        if (!language.empty()) ++counts_.codeLanguagesDropped;
        const auto text = ExpandTabs(source, limits_.maximumOutputBytes, counts_);
        out_.put(".PP\n.RS 4\n.nf\n");
        for (std::size_t at = 0; at < text.size();) {
            const auto c = Next(text, at);
            if (c == U'\n') out_.put('\n');
            else character(c, false);
        }
        out_.put("\n.fi\n.RE\n");
    }
    void table(const Table& t) override {
        tables_ = true;
        out_.put(".PP\n.TS\n");
        const auto formats = [&](std::string_view format, std::string_view end) {
            for (std::size_t c = 0; c < t.columns; ++c) {
                if (c) out_.put(' ');
                out_.put(format);
            }
            out_.put(end);
        };
        if (t.header) formats("lB", "\n");
        formats("l", ".\n");
        for (std::size_t r = 0; r < t.rows.size(); ++r) {
            for (std::size_t c = 0; c < t.columns; ++c) {
                if (c) out_.put('\t');
                if (c >= t.rows[r].size() || t.rows[r][c].empty()) continue;
                const auto& cell = t.rows[r][c];
                if (cell.breaks || cell.length > 30) {
                    out_.put("T{\n");
                    fragment(cell);
                    out_.put("\nT}");
                } else {
                    // Not a rule (_ and =), a text block or a request, whatever the text is.
                    if (c == 0 || cell.length < 3) out_.put("\\&");
                    fragment(cell);
                }
            }
            out_.put('\n');
            if (r == 0 && t.header) out_.put("_\n");
        }
        out_.put(".TE\n");
    }
    std::string finish() override {
        if (!tables_) return out_.take();
        // Tells man to run the tbl preprocessor.
        Out whole(limits_.maximumOutputBytes);
        whole.put("'\\\" t\n");
        whole.put(out_.text());
        return whole.take();
    }

private:
    void character(char32_t c, bool argument) {
        const bool start = out_.last() == '\n';
        switch (c) {
        case U'\\': out_.put("\\(rs"); return;
        case U'-': out_.put("\\-"); return;
        case U'\'': out_.put("\\(aq"); return;
        case U'`': out_.put("\\(ga"); return;
        case U'^': out_.put("\\(ha"); return;
        case U'~': out_.put("\\(ti"); return;
        case U'"': out_.put(argument ? "\\(dq" : "\""); return;
        case U'.': out_.put(start ? "\\&." : "."); return;
        case U'}': out_.put(out_.last() == 'T' ? "\\&}" : "}"); return; // T} ends a tbl text block
        case 0xA0: out_.put("\\ "); return;
        case 0xAD: out_.put("\\%"); return;
        case 0x200B: out_.put("\\:"); return;
        case 0x2013: out_.put("\\(en"); return;
        case 0x2014: out_.put("\\(em"); return;
        case 0x2018: out_.put("\\(oq"); return;
        case 0x2019: out_.put("\\(cq"); return;
        case 0x201C: out_.put("\\(lq"); return;
        case 0x201D: out_.put("\\(rq"); return;
        case 0x2022: out_.put("\\(bu"); return;
        case 0x226A: out_.put("\\(<<"); return; // groff 1.23 swaps the two under their Unicode names
        case 0x226B: out_.put("\\(>>"); return;
        default: break;
        }
        if (c < 0x80) {
            out_.put(static_cast<char>(c));
            return;
        }
        static constexpr char digits[] = "0123456789ABCDEF";
        std::string name;
        for (int shift = c > 0xFFFFF ? 20 : c > 0xFFFF ? 16 : 12; shift >= 0; shift -= 4) name.push_back(digits[(c >> shift) & 15]);
        out_.put("\\[u" + name + "]");
    }
    void plain(std::string_view text) {
        for (std::size_t at = 0; at < text.size();) character(Next(text, at), true);
    }
    static std::string_view font(const Style& style) {
        return style.bold ? style.italic ? "\\f(BI" : "\\fB" : "\\fI";
    }
    void target(const Inline& text, std::size_t i) {
        const auto& link = text.links[static_cast<std::size_t>(text.spans[i].style.link)];
        auto first = i;
        while (first > 0 && text.spans[first - 1].style.link == text.spans[i].style.link) --first;
        std::string shown;
        for (; first <= i; ++first) shown += text.spans[first].text;
        if (shown == link || "mailto:" + shown == link) return;
        ++counts_.linksAsText;
        out_.put(" \\%("); // never hyphenated
        plain(link);
        out_.put(')');
    }
    static bool lastOfLink(const Inline& text, std::size_t i) {
        const auto link = text.spans[i].style.link;
        return link >= 0 && (i + 1 == text.spans.size() || text.spans[i + 1].style.link != link);
    }
    // Font escapes only: for macro arguments and table cells.
    void fragment(const Inline& text) {
        for (std::size_t i = 0; i < text.spans.size(); ++i) {
            const auto& span = text.spans[i];
            const bool styled = span.style.bold || span.style.italic;
            if (styled) out_.put(font(span.style));
            for (std::size_t at = 0; at < span.text.size();) {
                const auto c = Next(span.text, at);
                if (c == U'\n') out_.put("\n.br\n");
                else character(c, true);
            }
            if (styled) out_.put("\\fP");
            if (lastOfLink(text, i)) target(text, i);
        }
    }
    // Text lines. A bold or italic phrase that stands between spaces gets its macro.
    void body(const Inline& text) {
        for (std::size_t i = 0; i < text.spans.size(); ++i) {
            const auto& span = text.spans[i];
            std::string_view s = span.text;
            const bool styled = span.style.bold || span.style.italic, link = lastOfLink(text, i);
            const bool after = i + 1 == text.spans.size() || text.spans[i + 1].text[0] == ' ' || text.spans[i + 1].text[0] == '\n';
            if (span.style.bold != span.style.italic && !link && after && s.find('\n') == std::string_view::npos
                && (out_.last() == '\n' || out_.last() == ' ')) {
                if (out_.last() == ' ') out_.dropLast(); // the line end is the space
                if (out_.last() != '\n') out_.put('\n');
                out_.put(span.style.bold ? ".B \"" : ".I \"");
                plain(s);
                out_.put("\"\n");
                continue;
            }
            if (styled) out_.put(font(span.style));
            for (std::size_t at = 0; at < s.size();) {
                const auto c = Next(s, at);
                if (c == U'\n') out_.put(out_.last() == '\n' ? ".br\n" : "\n.br\n");
                else if (c != U' ' || out_.last() != '\n') character(c, false);
            }
            if (styled) out_.put("\\fP");
            if (link) target(text, i);
        }
        if (out_.last() != '\n') out_.put('\n');
    }
    bool tables_ = false;
};
}
std::unique_ptr<Writer> MakeMan(const Options& options, const Limits& limits) { return std::make_unique<Man>(options, limits); }
} // namespace arken::fmt::texw::detail
