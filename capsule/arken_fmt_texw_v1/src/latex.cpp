#include "detail.hpp"
#include <algorithm>
#include <array>
#include <set>

namespace arken::fmt::texw::detail {
namespace {
enum class Use : std::uint8_t { command, amssymb, declare };
struct Symbol { char32_t character; std::string_view latex; Use use; };
constexpr Symbol symbols[] = {
#include "latex_symbols.inc"
};
constexpr bool Sorted() {
    for (std::size_t i = 1; i < std::size(symbols); ++i)
        if (symbols[i - 1].character >= symbols[i].character) return false;
    return true;
}
static_assert(Sorted());
const Symbol* Find(char32_t c) {
    const auto* at = std::lower_bound(std::begin(symbols), std::end(symbols), c, [](const Symbol& s, char32_t v) { return s.character < v; });
    return at != std::end(symbols) && at->character == c ? at : nullptr;
}
std::string_view Ascii(char32_t c) {
    switch (c) {
    case U'\\': return "\\textbackslash{}";
    case U'{': return "\\{";
    case U'}': return "\\}";
    case U'$': return "\\$";
    case U'&': return "\\&";
    case U'#': return "\\#";
    case U'%': return "\\%";
    case U'_': return "\\_";
    case U'^': return "\\textasciicircum{}";
    case U'~': return "\\textasciitilde{}";
    case U'<': return "\\textless{}";
    case U'>': return "\\textgreater{}";
    case U'|': return "\\textbar{}";
    case U'"': return "\\textquotedbl{}";
    case U'\'': return "\\textquotesingle{}";
    case U'`': return "\\textasciigrave{}";
    default: return {};
    }
}
// The Latin Extended-A letters T1 and TS1 lack: H and T with stroke, kra, l with middle dot,
// n preceded by apostrophe, long s.
constexpr char32_t missing[] = {0x0126, 0x0127, 0x0138, 0x013F, 0x0140, 0x0149, 0x0166, 0x0167, 0x017F};
// Beyond Latin-1 and Latin Extended-A: what LaTeX's own utf8 tables for T1, TS1 and OMS define
// (t1enc.dfu, ts1enc.dfu, omsenc.dfu of the 2023 release).
constexpr char32_t known[][2] = {
    {0x0192, 0x0192}, {0x01C4, 0x01D4}, {0x01E2, 0x01E3}, {0x01E6, 0x01EB}, {0x01F0, 0x01F0}, {0x01F4, 0x01F5},
    {0x0218, 0x021B}, {0x0232, 0x0233}, {0x0237, 0x0237}, {0x02C6, 0x02C7}, {0x02D8, 0x02D9}, {0x02DB, 0x02DD},
    {0x0E3F, 0x0E3F}, {0x1E02, 0x1E03}, {0x1E0D, 0x1E0D}, {0x1E1E, 0x1E21}, {0x1E25, 0x1E25}, {0x1E30, 0x1E31},
    {0x1E37, 0x1E37}, {0x1E43, 0x1E43}, {0x1E45, 0x1E45}, {0x1E47, 0x1E47}, {0x1E5B, 0x1E5B}, {0x1E63, 0x1E63},
    {0x1E6D, 0x1E6D}, {0x1E8E, 0x1E91}, {0x1E9E, 0x1E9E}, {0x1EF2, 0x1EF3}, {0x200C, 0x200C}, {0x2010, 0x2016},
    {0x2018, 0x201A}, {0x201C, 0x201E}, {0x2020, 0x2022}, {0x2026, 0x2026}, {0x2030, 0x2031}, {0x2039, 0x203B},
    {0x203D, 0x203D}, {0x2044, 0x2044}, {0x204E, 0x204E}, {0x2052, 0x2052}, {0x20A1, 0x20A1}, {0x20A4, 0x20A4},
    {0x20A6, 0x20A6}, {0x20A9, 0x20A9}, {0x20AB, 0x20AC}, {0x20B1, 0x20B1}, {0x2103, 0x2103}, {0x2116, 0x2117},
    {0x211E, 0x211E}, {0x2120, 0x2120}, {0x2122, 0x2122}, {0x2126, 0x2127}, {0x212E, 0x212E}, {0x2190, 0x2193},
    {0x2329, 0x232A}, {0x2422, 0x2423}, {0x25E6, 0x25E6}, {0x25EF, 0x25EF}, {0x266A, 0x266A}, {0x27E8, 0x27E9},
    {0x3008, 0x3009}, {0xFB00, 0xFB06},
};
bool PdfTexKnows(char32_t c) {
    if (c < 0x180) return !std::binary_search(std::begin(missing), std::end(missing), c);
    const auto* at = std::upper_bound(std::begin(known), std::end(known), c, [](char32_t v, const char32_t (&range)[2]) { return v < range[0]; });
    return at != std::begin(known) && c <= at[-1][1];
}

class Latex final : public Writer {
public:
    using Writer::Writer;

protected:
    void beforeBlock() override {
        if (!out_.empty()) out_.put('\n');
    }
    void paragraph(const Inline& text) override {
        settle(text);
        inlines(text, "\\\\\n");
        out_.put('\n');
    }
    void heading(unsigned level, const Inline& text) override {
        static constexpr std::array<std::string_view, 6> names{"chapter", "section", "subsection", "subsubsection", "paragraph", "subparagraph"};
        const auto index = options_.documentClass == "article" ? level : level - 1;
        if (index > 5) ++counts_.headingLevelsMerged;
        runIn_ = index >= 4;
        out_.put('\\');
        out_.put(names[std::min<unsigned>(index, 5)]);
        if (!text.links.empty()) {
            // The contents entry and running head are written to files, where a link breaks.
            auto plain = text;
            for (auto& span : plain.spans) span.style.link = -1;
            out_.put("[{");
            const auto counted = counts_.unicodeEngineCharacters; // the same characters follow once more
            inlines(plain, " ");
            counts_.unicodeEngineCharacters = counted;
            out_.put("}]");
        }
        out_.put('{');
        inlines(text, " ");
        out_.put("}\n");
    }
    // paragraph and subparagraph run into the text after them, and their contents entry is written
    // where that text starts. Inside \href, \% means a bare percent sign, which would break the
    // entry, so a link must not be what starts the text.
    void settle(const Inline& text) {
        if (runIn_ && text.spans[0].style.link >= 0) out_.put("\\leavevmode{}");
        runIn_ = false;
    }
    // LaTeX nests at most four lists of one kind and six in all.
    bool canOpen(std::size_t depth, bool ordered) const override {
        const auto same = std::count_if(lists_.begin(), lists_.begin() + static_cast<std::ptrdiff_t>(depth), [&](const List& l) { return l.ordered == ordered; });
        return depth < 6 && same < 4;
    }
    void openList(bool ordered) override { out_.put(ordered ? "\\begin{enumerate}\n" : "\\begin{itemize}\n"); }
    void closeList(bool ordered) override { out_.put(ordered ? "\\end{enumerate}\n" : "\\end{itemize}\n"); }
    void item(bool, std::uint64_t, const Inline& text) override {
        out_.put("\\item ");
        settle(text);
        inlines(text, "\\\\\n");
        out_.put('\n');
    }
    void openQuote() override { out_.put("\\begin{quote}\n"); }
    void quoteParagraph(const Inline& text, bool first) override {
        if (!first) out_.put('\n');
        paragraph(text);
    }
    void closeQuote() override { out_.put("\\end{quote}\n"); }
    void thematicBreak() override { out_.put("\\begin{center}\\rule{0.5\\linewidth}{0.5pt}\\end{center}\n"); }
    void code(const std::string& source, const std::string& language) override {
        if (!language.empty()) ++counts_.codeLanguagesDropped;
        const auto text = ExpandTabs(source, limits_.maximumOutputBytes, counts_);
        // The environment ends at the first \end{verbatim}, so code that holds one is typeset
        // as escaped typewriter lines instead; so is code with lines beyond TeX's input buffer.
        std::size_t longest = 0;
        for (std::size_t at = 0; at < text.size();) {
            const auto end = std::min(text.find('\n', at), text.size());
            longest = std::max(longest, end - at);
            at = end + 1;
        }
        if (longest <= 60000 && text.find("\\end{verbatim}") == std::string::npos) {
            verbatim_ = true;
            for (std::size_t at = 0; at < text.size();) {
                const auto c = Next(text, at);
                if (c >= 0x80) raw(c, Find(c));
            }
            out_.put("\\begin{verbatim}\n");
            out_.put(text);
            out_.put("\n\\end{verbatim}\n");
            return;
        }
        out_.put("\\begin{flushleft}\\ttfamily\n");
        previous_ = 0;
        for (std::size_t at = 0; at < text.size();) {
            const auto c = Next(text, at);
            if (c == U'\n') {
                // An empty line still needs something for \\ to end.
                out_.put(out_.last() == '\n' ? "\\mbox{}\\\\\n" : "\\\\\n");
                previous_ = 0;
            } else if (c == U' ') {
                // Single spaces may break the line; indentation and wider gaps stay.
                const bool gap = out_.last() == '\n' || out_.last() == '~' || (at < text.size() && text[at] == ' ');
                out_.put(gap ? '~' : ' ');
                previous_ = 0;
            } else {
                start_ = out_.last() == '\n';
                character(c);
            }
        }
        out_.put("\n\\end{flushleft}\n");
    }
    void table(const Table& t) override {
        if (t.columns > 256) throw Abort{Error::table_limit}; // a fatal error in every TeX engine
        std::vector<std::uint64_t> widths(t.columns, 0);
        std::uint64_t total = 0, characters = 0;
        bool breaks = false;
        for (const auto& row : t.rows)
            for (std::size_t c = 0; c < row.size(); ++c) {
                widths[c] = std::max(widths[c], row[c].length);
                characters += row[c].length;
                breaks = breaks || row[c].breaks;
            }
        for (const auto w : widths) total += w;
        const bool wrap = breaks || total + 2 * t.columns > 80;
        const bool pages = t.rows.size() > 30 || characters > 1500; // tabular cannot break across pages
        longtable_ = longtable_ || pages;
        out_.put(pages ? "\\begin{longtable}{" : "\\begin{center}\n\\begin{tabular}{");
        if (wrap) {
            // Equal shares of the line while they are usable, then fixed narrow columns.
            std::string share = "3em";
            if (t.columns <= 20) {
                const auto thousandths = 1000 / t.columns;
                share = thousandths == 1000 ? "1" : "0." + std::string(thousandths < 100 ? 1 : 0, '0') + std::to_string(thousandths);
                share = "\\dimexpr " + share + "\\linewidth-2\\tabcolsep\\relax";
            }
            for (std::size_t c = 0; c < t.columns; ++c) {
                out_.put("p{");
                out_.put(share);
                out_.put('}');
            }
        } else {
            out_.repeat('l', t.columns);
        }
        out_.put("}\n\\hline\n");
        for (std::size_t r = 0; r < t.rows.size(); ++r) {
            const auto& row = t.rows[r];
            for (std::size_t c = 0; c < t.columns; ++c) {
                if (c) out_.put(" & ");
                if (c < row.size()) inlines(row[c], "\\newline{}\n");
            }
            out_.put(" \\\\\n");
            if (r == 0 && t.header) out_.put(pages ? "\\hline\n\\endhead\n" : "\\hline\n");
        }
        out_.put(pages ? "\\hline\n\\end{longtable}\n" : "\\hline\n\\end{tabular}\n\\end{center}\n");
    }
    std::string finish() override {
        if (options_.fragment) return out_.take();
        Out body(limits_.maximumOutputBytes);
        std::swap(body, out_);
        scanned_ = line_ = 0;
        const bool title = !options_.title.empty() || !options_.author.empty();
        if (title) {
            out_.put("\\title{");
            inlines(PlainInline(options_.title), " ");
            out_.put("}\n\\author{");
            inlines(PlainInline(options_.author), " ");
            out_.put("}\n\\date{}\n");
        }
        const auto front = out_.take();
        out_ = Out(limits_.maximumOutputBytes);
        // A hint that editors understand.
        if (counts_.unicodeEngineCharacters) out_.put("% !TEX program = lualatex\n");
        out_.put("\\documentclass{");
        out_.put(options_.documentClass);
        out_.put("}\n\\usepackage{iftex}\n\\ifPDFTeX\n\\usepackage[T1]{fontenc}\n\\usepackage[utf8]{inputenc}\n\\usepackage{textcomp}\n");
        for (const auto* symbol : declared_) {
            static constexpr char digits[] = "0123456789ABCDEF";
            std::string hex;
            for (int shift = 12; shift >= 0; shift -= 4) hex.push_back(digits[(symbol->character >> shift) & 15]);
            out_.put("\\DeclareUnicodeCharacter{" + hex + "}{");
            out_.put(symbol->latex);
            out_.put("}\n");
        }
        out_.put("\\else\n\\usepackage{fontspec}\n\\fi\n\\IfFileExists{lmodern.sty}{\\usepackage{lmodern}}{}\n");
        if (amssymb_) out_.put("\\usepackage{amssymb}\n");
        if (longtable_) out_.put("\\usepackage{longtable}\n");
        if (verbatim_) out_.put("\\IfFileExists{upquote.sty}{\\usepackage{upquote}}{}\n");
        if (links_) out_.put("\\usepackage[hidelinks]{hyperref}\n");
        out_.put("\\setcounter{secnumdepth}{-\\maxdimen}\n");
        out_.put(front);
        out_.put("\\begin{document}\n");
        if (title) out_.put("\\maketitle\n\n");
        out_.put(body.text());
        out_.put("\n\\end{document}\n");
        return out_.take();
    }

private:
    // A character left as UTF-8.
    void raw(char32_t c, const Symbol* symbol) {
        if (symbol && !PdfTexKnows(c)) {
            if (options_.fragment) ++counts_.unicodeEngineCharacters; // no preamble to define it in
            else declared_.insert(symbol);
            // Symbols of the amssymb fonts are declared under their own names.
            amssymb_ = amssymb_ || symbol->use == Use::amssymb || c == 0x25A0 || c == 0x25A1 || c == 0x25B6 || c == 0x2610;
        } else if (!PdfTexKnows(c)) {
            ++counts_.unicodeEngineCharacters;
        }
    }
    void character(char32_t c) {
        // TeX reads whole lines into a fixed buffer; long ones break where that changes nothing.
        if (c == U' ' && out_.text().size() - lineStart() > 2000) {
            out_.put('\n');
            start_ = false;
            previous_ = c;
            return;
        }
        if (out_.text().size() - lineStart() > 60000) out_.put("%\n");
        // After \\ or \item an opening bracket or star would be read as an argument.
        if (start_ && (c == U'[' || c == U'*')) {
            out_.put(c == U'[' ? "{[}" : "{*}");
            start_ = false;
            return;
        }
        start_ = false;
        // Two of these in a row would become a dash, a quote or an inverted mark; \/ keeps them
        // apart in every engine.
        const auto dash = [](char32_t v) { return v == U'-' || v == 0x2013 || v == 0x2014; };
        if ((c == previous_ && (c == U',' || c == U'<' || c == U'>' || c == U'\'' || c == U'`')) || (dash(c) && dash(previous_))
            || (c == U'`' && (previous_ == U'!' || previous_ == U'?')))
            out_.put("\\/");
        previous_ = c;
        if (c < 0x80) {
            const auto escaped = Ascii(c);
            if (!escaped.empty()) {
                out_.put(escaped);
                return;
            }
            out_.put(static_cast<char>(c));
            return;
        }
        const auto* symbol = Find(c);
        if (symbol && symbol->use != Use::declare) {
            amssymb_ = amssymb_ || symbol->use == Use::amssymb;
            out_.put(symbol->latex);
            return;
        }
        raw(c, symbol);
        std::string bytes;
        AppendUtf8(bytes, c);
        out_.put(bytes);
    }
    // Offset just after the last line feed; amortized because it only scans new output.
    std::size_t lineStart() {
        const auto& text = out_.text();
        for (; scanned_ < text.size(); ++scanned_)
            if (text[scanned_] == '\n') line_ = scanned_ + 1;
        return line_;
    }
    void inlines(const Inline& text, std::string_view lineBreak) {
        struct Handler {
            Latex& self;
            const Inline& source;
            std::string_view lineBreak;
            void open(Markup kind, std::size_t i, std::size_t) {
                if (kind == Markup::link) {
                    self.links_ = true;
                    self.out_.put("\\href{");
                    // Percent-encoded already, so only these three are special.
                    for (const char c : source.links[static_cast<std::size_t>(source.spans[i].style.link)]) {
                        if (c == '%' || c == '#' || c == '&') self.out_.put('\\');
                        self.out_.put(c);
                    }
                    self.out_.put("}{");
                } else {
                    self.out_.put(kind == Markup::bold ? "\\textbf{" : "\\textit{");
                }
                self.start_ = false;
            }
            void close(Markup) { self.out_.put('}'); }
            void body(std::string_view s) {
                for (std::size_t at = 0; at < s.size();) {
                    const auto c = Next(s, at);
                    if (c == U'\n') {
                        self.out_.put(lineBreak);
                        self.start_ = true;
                        self.previous_ = 0;
                    } else {
                        self.character(c);
                    }
                }
            }
            void text(std::size_t i) { body(source.spans[i].text); }
        };
        start_ = true;
        previous_ = 0;
        Nest(text, Handler{*this, text, lineBreak});
    }

    struct ByCharacter {
        bool operator()(const Symbol* a, const Symbol* b) const { return a->character < b->character; }
    };
    std::set<const Symbol*, ByCharacter> declared_;
    std::size_t scanned_ = 0, line_ = 0;
    char32_t previous_ = 0; // the last character of the running text
    bool runIn_ = false;
    bool start_ = true, links_ = false, longtable_ = false, amssymb_ = false, verbatim_ = false;
};
}
std::unique_ptr<Writer> MakeLatex(const Options& options, const Limits& limits) { return std::make_unique<Latex>(options, limits); }
} // namespace arken::fmt::texw::detail
