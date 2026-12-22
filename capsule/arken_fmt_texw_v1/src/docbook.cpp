#include "detail.hpp"
#include <algorithm>
#include <array>
#include <numeric>

namespace arken::fmt::texw::detail {
namespace {
class Docbook final : public Writer {
public:
    using Writer::Writer;

protected:
    void begin(const document::Document& source) override {
        for (const auto& block : source.blocks)
            if (block.kind == document::BlockKind::heading) ++headings_[std::clamp<unsigned>(block.level, 1, 6)];
    }
    void beforeBlock() override {}
    void paragraph(const Inline& text) override {
        if (text.breaks) {
            element("literallayout", text);
        } else {
            element("para", text);
        }
        content_ = true;
    }
    void heading(unsigned level, const Inline& text) override {
        if (out_.empty() && options_.title.empty() && std::accumulate(headings_.begin(), headings_.begin() + level + 1, std::uint64_t{0}) == 1) {
            // The document opens with the one heading above all others: that is the article's title.
            element("title", text);
            title_ = out_.take();
            out_ = Out(limits_.maximumOutputBytes);
            base_ = level;
            return;
        }
        closeSections(level);
        // One level deeper than the enclosing section, however far the source jumped.
        const unsigned parent = sections_.empty() ? base_ : sections_.back();
        if (level != parent + 1) ++counts_.headingLevelsMerged;
        out_.put("<section>\n");
        element("title", text);
        sections_.push_back(level);
        content_ = false;
    }
    void openList(bool ordered) override { out_.put(ordered ? "<orderedlist>\n" : "<itemizedlist>\n"); }
    void closeList(bool ordered) override {
        out_.put(ordered ? "</orderedlist>\n" : "</itemizedlist>\n");
        content_ = true;
    }
    void item(bool, std::uint64_t, const Inline& text) override {
        out_.put("<listitem>\n");
        paragraph(text);
    }
    void closeItem() override { out_.put("</listitem>\n"); }
    void openQuote() override { out_.put("<blockquote>\n"); }
    void quoteParagraph(const Inline& text, bool) override { paragraph(text); }
    void closeQuote() override { out_.put("</blockquote>\n"); }
    void thematicBreak() override {
        // DocBook has no separator element.
        ++counts_.thematicBreaksApproximated;
        out_.put("<?thematic-break?>\n");
    }
    void code(const std::string& text, const std::string& language) override {
        out_.put("<programlisting");
        if (!language.empty()) {
            if (label(language)) {
                out_.put(" language=\"");
                out_.put(language);
                out_.put('"');
            } else {
                ++counts_.codeLanguagesDropped;
            }
        }
        out_.put('>');
        escape(text);
        out_.put("</programlisting>\n");
        content_ = true;
    }
    void table(const Table& t) override {
        out_.put("<informaltable>\n<tgroup cols=\"" + std::to_string(t.columns) + "\">\n");
        for (std::size_t c = 0; c < t.columns; ++c) out_.put("<colspec/>");
        out_.put(t.header ? "\n<thead>\n" : "\n<tbody>\n");
        for (std::size_t r = 0; r < t.rows.size(); ++r) {
            out_.put("<row>");
            for (std::size_t c = 0; c < t.columns; ++c) {
                if (c >= t.rows[r].size() || t.rows[r][c].empty()) {
                    out_.put("<entry/>");
                    continue;
                }
                const auto& cell = t.rows[r][c];
                out_.put(cell.breaks ? "<entry><literallayout>" : "<entry>");
                inlines(cell);
                out_.put(cell.breaks ? "</literallayout></entry>" : "</entry>");
            }
            out_.put("</row>\n");
            if (r == 0 && t.header) out_.put("</thead>\n<tbody>\n");
        }
        out_.put("</tbody>\n</tgroup>\n</informaltable>\n");
        content_ = true;
    }
    std::string finish() override {
        closeSections(0);
        Out body(limits_.maximumOutputBytes);
        std::swap(body, out_);
        out_.put("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<article xmlns=\"http://docbook.org/ns/docbook\"");
        if (links_) out_.put(" xmlns:xlink=\"http://www.w3.org/1999/xlink\"");
        out_.put(" version=\"5.0\">\n<info>\n");
        if (title_.empty()) {
            out_.put("<title>");
            escape(options_.title);
            out_.put("</title>\n");
        } else {
            out_.put(title_);
        }
        if (!options_.author.empty()) {
            out_.put("<author><personname>");
            escape(options_.author);
            out_.put("</personname></author>\n");
        }
        out_.put("</info>\n");
        out_.put(body.text());
        out_.put("</article>\n");
        return out_.take();
    }

private:
    static bool label(std::string_view language) {
        if (language.size() > 32) return false;
        for (const char c : language) {
            const auto u = static_cast<unsigned char>(c);
            if (!(AsciiLetter(u) || AsciiDigit(u) || std::string_view("_+.#-").find(c) != std::string_view::npos)) return false;
        }
        return true;
    }
    // Closes the sections a heading of `level` cannot be inside of; 0 closes all of them.
    void closeSections(unsigned level) {
        // A section (and an article) needs content besides its title.
        const auto fill = [&] {
            if (!content_) out_.put("<para/>\n");
            content_ = true;
        };
        while (!sections_.empty() && sections_.back() >= level) {
            fill();
            out_.put("</section>\n");
            sections_.pop_back();
        }
        if (level == 0) fill();
    }
    void escape(std::string_view text) {
        for (const char c : text) switch (c) {
            case '&': out_.put("&amp;"); break;
            case '<': out_.put("&lt;"); break;
            case '>': out_.put("&gt;"); break;
            case '"': out_.put("&quot;"); break;
            default: out_.put(c); break;
            }
    }
    void element(std::string_view name, const Inline& text) {
        out_.put('<');
        out_.put(name);
        out_.put('>');
        inlines(text);
        out_.put("</");
        out_.put(name);
        out_.put(">\n");
    }
    void inlines(const Inline& text) {
        struct Handler {
            Docbook& self;
            const Inline& source;
            void open(Markup kind, std::size_t i, std::size_t) {
                if (kind == Markup::link) {
                    self.links_ = true;
                    self.out_.put("<link xlink:href=\"");
                    self.escape(source.links[static_cast<std::size_t>(source.spans[i].style.link)]);
                    self.out_.put("\">");
                } else {
                    self.out_.put(kind == Markup::bold ? "<emphasis role=\"strong\">" : "<emphasis>");
                }
            }
            void close(Markup kind) { self.out_.put(kind == Markup::link ? "</link>" : "</emphasis>"); }
            void text(std::size_t i) { self.escape(source.spans[i].text); }
        };
        Nest(text, Handler{*this, text});
    }
    std::vector<unsigned> sections_; // heading levels of the open sections, strictly increasing
    std::array<std::uint64_t, 7> headings_{}; // per level
    std::string title_;              // the lifted title element
    unsigned base_ = 0;              // its level
    bool content_ = false;           // the innermost open section has more than a title
    bool links_ = false;
};
}
std::unique_ptr<Writer> MakeDocbook(const Options& options, const Limits& limits) { return std::make_unique<Docbook>(options, limits); }
} // namespace arken::fmt::texw::detail
