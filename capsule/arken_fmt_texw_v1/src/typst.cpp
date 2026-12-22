#include "detail.hpp"
#include <algorithm>

namespace arken::fmt::texw::detail {
namespace {
bool Punctuation(char32_t c) { return c > 0x20 && c < 0x7F && !AsciiLetter(c) && !AsciiDigit(c); }

class Typst final : public Writer {
public:
    using Writer::Writer;

protected:
    void begin(const document::Document&) override {
        if (options_.title.empty() && options_.author.empty()) return;
        out_.put("#set document(");
        if (!options_.title.empty()) {
            out_.put("title: ");
            string(options_.title);
        }
        if (!options_.author.empty()) {
            out_.put(options_.title.empty() ? "author: " : ", author: ");
            string(options_.author);
        }
        out_.put(")\n");
        const auto shown = [&](const std::string& text, std::string_view wrap) {
            const auto line = PlainInline(text);
            if (line.empty()) return;
            out_.put("\n#align(center)[#text(");
            out_.put(wrap);
            out_.put(")[");
            inlines(line, {});
            out_.put("]]\n");
        };
        shown(options_.title, "size: 1.6em, weight: \"bold\"");
        shown(options_.author, "size: 1.1em");
    }
    void beforeBlock() override {
        if (!out_.empty()) out_.put('\n');
    }
    void paragraph(const Inline& text) override {
        inlines(text, {});
        out_.put('\n');
    }
    void heading(unsigned level, const Inline& text) override {
        out_.repeat('=', level);
        out_.put(' ');
        inlines(text, {});
        out_.put('\n');
    }
    void openList(bool) override {}
    void closeList(bool) override {}
    void item(bool ordered, std::uint64_t, const Inline& text) override {
        const std::string indent(2 * (lists_.size() - 1), ' ');
        out_.put(indent);
        out_.put(ordered ? "+ " : "- ");
        inlines(text, indent + "  ");
        out_.put('\n');
    }
    void openQuote() override { out_.put("#quote(block: true)[\n"); }
    void quoteParagraph(const Inline& text, bool first) override {
        if (!first) out_.put('\n');
        paragraph(text);
    }
    void closeQuote() override { out_.put("]\n"); }
    void thematicBreak() override { out_.put("#line(length: 100%)\n"); }
    void code(const std::string& text, const std::string& language) override {
        std::size_t longest = 0, run = 0;
        for (const char c : text) {
            run = c == '`' ? run + 1 : 0;
            longest = std::max(longest, run);
        }
        const auto fence = std::max<std::size_t>(3, longest + 1);
        out_.repeat('`', fence);
        out_.put(label(language));
        out_.put('\n');
        out_.put(text);
        out_.put('\n');
        out_.repeat('`', fence);
        out_.put('\n');
    }
    void table(const Table& t) override {
        out_.put("#table(\n  columns: " + std::to_string(t.columns) + ",\n");
        for (std::size_t r = 0; r < t.rows.size(); ++r) {
            const bool header = r == 0 && t.header;
            out_.put(header ? "  table.header(" : "  ");
            for (std::size_t c = 0; c < t.columns; ++c) {
                if (c) out_.put(' ');
                out_.put('[');
                if (c < t.rows[r].size()) inlines(t.rows[r][c], "    ");
                out_.put(header && c + 1 == t.columns ? "]" : "],");
            }
            out_.put(header ? "),\n" : "\n");
        }
        out_.put(")\n");
    }

private:
    void string(std::string_view text) {
        out_.put('"');
        for (const char c : text) {
            if (c == '"' || c == '\\') out_.put('\\');
            out_.put(c);
        }
        out_.put('"');
    }
    // The language tag must be a Typst identifier.
    std::string label(const std::string& language) {
        if (language.empty()) return {};
        if (language == "c++" || language == "C++") return "cpp";
        if (language == "c#" || language == "C#") return "cs";
        bool plain = language.size() <= 32 && AsciiLetter(static_cast<unsigned char>(language[0]));
        for (const char c : language) {
            const auto u = static_cast<unsigned char>(c);
            plain = plain && (AsciiLetter(u) || AsciiDigit(u) || c == '-' || c == '_');
        }
        if (plain) return language;
        ++counts_.codeLanguagesDropped;
        return {};
    }
    // `previous` and `next` are the neighbours in the text, 0 at an edge or line break;
    // digits: everything since the last edge is a digit (a "1." there starts an enumeration).
    void character(char32_t c, char32_t previous, char32_t next, bool digits) {
        if (call_) {
            // After #function[...] these would continue the expression.
            if (c == U'(' || c == U'.' || c == U';') out_.put(';');
            call_ = false;
        }
        const bool word = AsciiLetter(previous) || AsciiDigit(previous) || previous >= 0x80;
        bool escape = false;
        switch (c) {
        case U'\\': case U'*': case U'_': case U'`': case U'#': case U'$': case U'[': case U']':
        case U'<': case U'@': case U'~': case U'"': case U'\'':
            escape = true;
            break;
        case U'-': escape = !word || !AsciiLetter(next); break;             // dashes, minus, lists
        case U'/': escape = !word || next == 0 || next == U'/' || next == U'*'; break; // comments (a closing * may follow), links, terms
        case U'=': case U'+': escape = !word; break;                        // headings, enumerations
        case U'.': escape = previous == U'.' || next == U'.' || digits; break; // ellipsis, enumerations
        case 0xA0: out_.put('~'); return;
        default: break;
        }
        if (escape) out_.put('\\');
        std::string bytes;
        AppendUtf8(bytes, c);
        out_.put(bytes);
    }
    void inlines(const Inline& text, std::string_view indent) {
        struct Handler {
            Typst& self;
            const Inline& source;
            std::string_view indent;
            std::vector<bool> functions{}; // the open emphases written as function calls
            char32_t edge(std::size_t i, bool last) const { // first or last character of a span
                const auto& s = source.spans[i].text;
                std::size_t at = 0;
                if (last)
                    for (at = s.size() - 1; at > 0 && (static_cast<unsigned char>(s[at]) & 0xC0u) == 0x80u;) --at;
                return Next(s, at);
            }
            void open(Markup kind, std::size_t i, std::size_t end) {
                self.call_ = false;
                if (kind == Markup::link) {
                    self.out_.put("#link(\"");
                    self.out_.put(source.links[static_cast<std::size_t>(source.spans[i].style.link)]);
                    self.out_.put("\")[");
                    return;
                }
                // * and _ only mark emphasis next to something that is not a letter or digit.
                const auto free = [&](bool outside, char32_t c) { return outside || c <= 0x20 || Punctuation(c); };
                const bool marks = free(i == 0, i ? edge(i - 1, true) : 0) && free(end == source.spans.size(), end < source.spans.size() ? edge(end, false) : 0);
                functions.push_back(!marks);
                const bool bold = kind == Markup::bold;
                self.out_.put(marks ? (bold ? "*" : "_") : (bold ? "#strong[" : "#emph["));
            }
            void close(Markup kind) {
                self.call_ = true;
                if (kind != Markup::link) {
                    self.call_ = functions.back();
                    functions.pop_back();
                }
                self.out_.put(self.call_ ? "]" : kind == Markup::bold ? "*" : "_");
            }
            void text(std::size_t i) {
                const auto& s = source.spans[i].text;
                char32_t previous = 0;
                bool digits = false;
                for (std::size_t at = 0; at < s.size();) {
                    const auto c = Next(s, at);
                    if (c == U'\n') {
                        self.call_ = false;
                        self.out_.put(self.out_.last() == ' ' || self.out_.last() == '\n' ? "\\\n" : " \\\n");
                        self.out_.put(indent);
                        previous = 0;
                        digits = false;
                        continue;
                    }
                    char32_t next = 0;
                    if (at < s.size()) {
                        auto peek = at;
                        next = Next(s, peek);
                    }
                    self.character(c, previous, next, digits);
                    digits = AsciiDigit(c) && (previous == 0 || digits);
                    previous = c;
                }
            }
        };
        call_ = false;
        Nest(text, Handler{*this, text, indent});
        call_ = false;
    }
    bool call_ = false; // a function call with content was just closed
};
}
std::unique_ptr<Writer> MakeTypst(const Options& options, const Limits& limits) { return std::make_unique<Typst>(options, limits); }
} // namespace arken::fmt::texw::detail
