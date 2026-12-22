#include "detail.hpp"

namespace arken::fmt::docbridge {
using namespace detail;
namespace {
using doc::Block;
using doc::BlockKind;
using doc::Run;

class Writer {
public:
    Writer(const WriteOptions& options, const Limits& limits, WriteReport& report)
        : options_(options), limit_(limits.maximumOutputBytes), report_(report) {}

    std::string Run_(const doc::Document& document) {
        Put("<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n<title>");
        Title(document);
        Put("</title>\n</head>\n<body>\n");
        for (const auto& block : document.blocks) Write(block);
        CloseLists(0);
        Quote(false);
        if (!report_.blocks) Fail(Error::empty_document);
        Put("</body>\n</html>\n");
        return std::move(out_);
    }

private:
    void Put(std::string_view s) {
        if (s.size() > limit_ - out_.size()) Fail(Error::output_limit);
        out_.append(s);
    }
    // Escaped text. Line breaks become <br> (or stay, in preformatted text).
    enum class Lines : std::uint8_t {breaks, keep, spaces};
    void Text(std::string_view text, Lines lines) {
        char32_t c = 0;
        for (std::size_t p = 0; p < text.size();) {
            const auto n = mk::DecodeUtf8(text, p, c);
            if (!n) Fail(Error::invalid_model);
            const auto piece = text.substr(p, n);
            p += n;
            if (c == '\r') {
                if (p < text.size() && text[p] == '\n') continue;
                c = '\n';
            }
            if (c == '\n') Put(lines == Lines::breaks ? "<br>\n" : lines == Lines::keep ? "\n" : " ");
            else if (c == '&') Put("&amp;");
            else if (c == '<') Put("&lt;");
            else if (c == '>') Put("&gt;");
            else if (c == '"') Put("&quot;");
            else if (Forbidden(c)) { Put("\xEF\xBF\xBD"); ++report_.controlsReplaced; }
            else Put(piece);
        }
    }
    void Title(const doc::Document& document) {
        if (HasText(options_.title)) { Text(options_.title, Lines::spaces); return; }
        for (const auto& block : document.blocks) {
            if (block.kind != BlockKind::heading || !HasText(block.runs)) continue;
            const auto controls = report_.controlsReplaced; // The heading itself is counted when it is written.
            for (const auto& run : block.runs) Text(run.text, Lines::spaces);
            report_.controlsReplaced = controls;
            return;
        }
        Put("Document");
    }
    // A percent-encoded target that is safe inside a quoted attribute.
    static std::string Destination(std::string_view url) {
        static constexpr std::string_view safe = "-._~:/?#[]@!$&'()*+,;=";
        static constexpr char hex[] = "0123456789ABCDEF";
        std::string out;
        for (std::size_t i = 0; i < url.size(); ++i) {
            const char c = url[i];
            const bool encoded = c == '%' && i + 2 < url.size() && mk::IsHexDigit(url[i + 1]) && mk::IsHexDigit(url[i + 2]);
            if (encoded || mk::IsAsciiAlnum(c) || (c != '\0' && safe.find(c) != std::string_view::npos)) { out.push_back(c); continue; }
            const auto u = static_cast<std::uint8_t>(c);
            out.push_back('%');
            out.push_back(hex[u >> 4]);
            out.push_back(hex[u & 15]);
        }
        return out;
    }
    void Inline(const std::vector<Run>& runs) {
        for (std::size_t i = 0; i < runs.size();) {
            auto j = i;
            bool text = false;
            while (j < runs.size() && runs[j].link == runs[i].link) text = HasText(runs[j++].text) || text;
            const auto& link = runs[i].link;
            const bool linked = text && !link.empty() && link.size() <= maximumLinkBytes && mk::AbsoluteAllowed(link, true);
            if (linked) {
                ++report_.links;
                Put("<a href=\"");
                Put(EscapeHtml(Destination(link)));
                Put("\">");
            } else if (!link.empty()) {
                ++report_.linksAsText;
            }
            for (; i < j; ++i) {
                const auto& run = runs[i];
                if (run.text.empty()) continue;
                if (run.bold) Put("<strong>");
                if (run.italic) Put("<em>");
                Text(run.text, Lines::breaks);
                if (run.italic) Put("</em>");
                if (run.bold) Put("</strong>");
            }
            if (linked) Put("</a>");
        }
    }
    void Quote(bool wanted) {
        if (quote_ == wanted) return;
        quote_ = wanted;
        Put(wanted ? "<blockquote>\n" : "</blockquote>\n");
    }
    void CloseLists(std::size_t keep) {
        while (lists_.size() > keep) {
            Put(lists_.back() ? "</li>\n</ol>\n" : "</li>\n</ul>\n");
            lists_.pop_back();
        }
    }
    void Item(const Block& block) {
        // An item may only be one level deeper than the item before it.
        std::size_t level = std::min<std::size_t>(block.level, 8);
        if (level > lists_.size()) { level = lists_.size(); ++report_.levelsAdjusted; }
        CloseLists(level + 1);
        if (lists_.size() == level + 1 && lists_.back() != block.ordered) CloseLists(level);
        if (lists_.size() == level + 1) {
            Put("</li>\n<li>");
        } else {
            if (level) Put("\n");
            Put(block.ordered ? "<ol>\n<li>" : "<ul>\n<li>");
            lists_.push_back(block.ordered);
        }
        Inline(block.runs);
    }
    static bool Named(std::string_view language) {
        if (language.empty() || language.size() > 32) return false;
        for (const char c : language)
            if (!mk::IsAsciiAlnum(c) && c != '_' && c != '+' && c != '.' && c != '#' && c != '-') return false;
        return true;
    }
    static bool Empty(const Block& block) {
        if (block.kind == BlockKind::thematic_break) return false;
        if (block.kind != BlockKind::table) return !HasText(block.runs);
        for (const auto& row : block.rows)
            if (!row.empty()) return false;
        return true;
    }
    void Write(const Block& block) {
        if (Empty(block)) { ++report_.emptyBlocks; return; }
        ++report_.blocks;
        if (block.kind != BlockKind::list_item) CloseLists(0);
        Quote(block.kind == BlockKind::block_quote);
        switch (block.kind) {
            case BlockKind::paragraph:
            case BlockKind::block_quote:
                Put("<p>");
                Inline(block.runs);
                Put("</p>\n");
                break;
            case BlockKind::heading: {
                const char level = static_cast<char>('0' + std::clamp<int>(block.level, 1, 6));
                Put("<h"); Put(std::string_view(&level, 1)); Put(">");
                Inline(block.runs);
                Put("</h"); Put(std::string_view(&level, 1)); Put(">\n");
                break;
            }
            case BlockKind::list_item: Item(block); break;
            case BlockKind::thematic_break: Put("<hr>\n"); break;
            case BlockKind::code_block:
                Put("<pre><code");
                if (Named(block.language)) {
                    Put(" class=\"language-"); Put(block.language); Put("\"");
                } else if (!block.language.empty()) {
                    ++report_.languagesDropped;
                }
                Put(">");
                for (const auto& run : block.runs) {
                    Text(run.text, Lines::keep);
                    if (!run.link.empty()) ++report_.linksAsText;
                }
                Put("</code></pre>\n");
                break;
            case BlockKind::table: Table(block); break;
        }
    }
    void Table(const Block& block) {
        Put("<table>\n");
        bool head = options_.headerRow, body = false;
        for (const auto& row : block.rows) {
            if (row.empty()) continue;
            if (head) Put("<thead>\n");
            else if (!body) { Put("<tbody>\n"); body = true; }
            Put("<tr>");
            for (const auto& cell : row) {
                Put(head ? "<th>" : "<td>");
                Inline(cell);
                Put(head ? "</th>" : "</td>");
            }
            Put("</tr>\n");
            if (head) Put("</thead>\n");
            head = false;
        }
        if (body) Put("</tbody>\n");
        Put("</table>\n");
    }

    const WriteOptions& options_;
    std::uint64_t limit_;
    WriteReport& report_;
    std::string out_;
    std::vector<bool> lists_; // Open lists, outermost first; true when ordered. Each has an open item.
    bool quote_ = false;
};
}

WriteResult WriteHtml(const doc::Document& document, const WriteOptions& options, const Limits& limits) noexcept {
    return Guarded<WriteResult>([&](WriteResult& result) {
        if (!Valid(limits) || options.title.size() > 4096) Fail(Error::invalid_options);
        if (document.blocks.size() > limits.maximumItems) Fail(Error::item_limit);
        result.html = Writer(options, limits, result.report).Run_(document);
    });
}
} // namespace arken::fmt::docbridge
